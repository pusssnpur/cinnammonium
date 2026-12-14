#include "ipsw/ipsw_extractor.h"
#include "ipsw/launchd_prune.h"
#include "common/log.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(__APPLE__)
extern "C" {
#include "dmg/tl_dmg.h"
}
#endif

namespace cinna::ipsw {

namespace {

constexpr uint32_t kZipEocdSig   = 0x06054B50u;
constexpr uint32_t kZipCdSig     = 0x02014B50u;
constexpr uint32_t kZipLocalSig  = 0x04034B50u;

struct ZipEntry {
    std::string name;
    uint16_t method = 0; // 0 = STORE, 8 = DEFLATE
    uint32_t comp_size = 0;
    uint32_t uncomp_size = 0;
    uint32_t local_header_off = 0;
};

template <typename T>
bool read_le(const uint8_t* p, size_t n, size_t off, T& out) {
    if (off + sizeof(T) > n) return false;
    std::memcpy(&out, p + off, sizeof(T));
    return true;
}

// Stream-parse only the tail (<= 64 KB) + Central Directory of a multi-GB IPSW ZIP.
// Never loads the full IPSW into RAM so iOS Jetsam won't kill the app.
bool read_zip_entries(const std::string& path, std::vector<ZipEntry>& entries, std::string* err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (err) *err = "Cannot open IPSW: " + path;
        return false;
    }
    const auto file_size = static_cast<uint64_t>(f.tellg());
    if (file_size < 22) {
        if (err) *err = "File too small to be a valid IPSW/ZIP";
        return false;
    }

    const size_t tail_len = static_cast<size_t>(std::min<uint64_t>(file_size, 65557));
    std::vector<uint8_t> tail(tail_len);
    f.seekg(static_cast<std::streamoff>(file_size - tail_len));
    f.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail_len));

    // Locate End of Central Directory (EOCD)
    size_t eocd_pos = std::string::npos;
    for (size_t i = tail_len - 22; ; --i) {
        uint32_t sig = 0;
        read_le(tail.data(), tail_len, i, sig);
        if (sig == kZipEocdSig) {
            eocd_pos = i;
            break;
        }
        if (i == 0) break;
    }
    if (eocd_pos == std::string::npos) {
        if (err) *err = "ZIP EOCD signature not found in IPSW";
        return false;
    }

    uint16_t total_entries = 0;
    uint32_t cd_size = 0;
    uint32_t cd_off = 0;
    read_le(tail.data(), tail_len, eocd_pos + 10, total_entries);
    read_le(tail.data(), tail_len, eocd_pos + 12, cd_size);
    read_le(tail.data(), tail_len, eocd_pos + 16, cd_off);

    if (static_cast<uint64_t>(cd_off) + cd_size > file_size) {
        if (err) *err = "Invalid ZIP Central Directory bounds";
        return false;
    }

    std::vector<uint8_t> cd(cd_size);
    f.seekg(static_cast<std::streamoff>(cd_off));
    f.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cd_size));

    entries.clear();
    entries.reserve(total_entries);
    size_t pos = 0;
    while (pos + 46 <= cd.size()) {
        uint32_t sig = 0;
        read_le(cd.data(), cd.size(), pos, sig);
        if (sig != kZipCdSig) break;

        ZipEntry e;
        uint16_t name_len = 0, extra_len = 0, comment_len = 0;
        read_le(cd.data(), cd.size(), pos + 10, e.method);
        read_le(cd.data(), cd.size(), pos + 20, e.comp_size);
        read_le(cd.data(), cd.size(), pos + 24, e.uncomp_size);
        read_le(cd.data(), cd.size(), pos + 28, name_len);
        read_le(cd.data(), cd.size(), pos + 30, extra_len);
        read_le(cd.data(), cd.size(), pos + 32, comment_len);
        read_le(cd.data(), cd.size(), pos + 42, e.local_header_off);

        if (pos + 46 + name_len > cd.size()) break;
        e.name.assign(reinterpret_cast<const char*>(cd.data() + pos + 46), name_len);
        entries.push_back(std::move(e));
        pos += 46 + name_len + extra_len + comment_len;
    }
    return true;
}

bool read_stored_entry(const std::string& zip_path, const ZipEntry& e, std::vector<uint8_t>& out) {
    if (e.method != 0) return false; // STORE only in zero-dep path (DEFLATE delegates to zlib/libarchive)
    std::ifstream f(zip_path, std::ios::binary);
    if (!f.is_open()) return false;

    uint8_t lhdr[30]{};
    f.seekg(static_cast<std::streamoff>(e.local_header_off));
    f.read(reinterpret_cast<char*>(lhdr), 30);
    uint32_t sig = 0;
    read_le(lhdr, 30, 0, sig);
    if (sig != kZipLocalSig) return false;

    uint16_t name_len = 0, extra_len = 0;
    read_le(lhdr, 30, 26, name_len);
    read_le(lhdr, 30, 28, extra_len);

    f.seekg(static_cast<std::streamoff>(e.local_header_off + 30 + name_len + extra_len));
    out.resize(e.uncomp_size);
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(e.uncomp_size));
    return f.good() || f.gcount() == static_cast<std::streamsize>(e.uncomp_size);
}

// Lightweight XML plist string-value extractor for BuildManifest.plist / SystemVersion.plist
std::string plist_find_string(const std::string& xml, const std::string& key) {
    std::string needle = "<key>" + key + "</key>";
    auto pos = xml.find(needle);
    if (pos == std::string::npos) return {};
    auto s_open = xml.find("<string>", pos + needle.size());
    if (s_open == std::string::npos) return {};
    auto s_close = xml.find("</string>", s_open + 8);
    if (s_close == std::string::npos) return {};
    return xml.substr(s_open + 8, s_close - (s_open + 8));
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

bool IpswExtractor::inspect(const std::string& ipsw_path, IpswManifest& out, std::string* err) {
    std::vector<ZipEntry> entries;
    if (!read_zip_entries(ipsw_path, entries, err)) return false;

    out = IpswManifest{};
    const ZipEntry* manifest_entry = nullptr;

    for (const auto& e : entries) {
        if (e.name == "BuildManifest.plist") {
            manifest_entry = &e;
        } else if (ends_with(e.name, ".dmg") || ends_with(e.name, ".dmg.aea")) {
            if (e.uncomp_size >= out.rootfs_size) {
                out.rootfs_size = e.uncomp_size;
                out.rootfs_dmg_entry = e.name;
                out.is_aea_encrypted = ends_with(e.name, ".dmg.aea");
            }
        } else if (e.name.find("DeviceTree.") != std::string::npos && ends_with(e.name, ".im4p")) {
            if (out.devicetree_entry.empty()) out.devicetree_entry = e.name;
        }
    }

    if (manifest_entry) {
        std::vector<uint8_t> raw;
        if (read_stored_entry(ipsw_path, *manifest_entry, raw)) {
            std::string xml(reinterpret_cast<const char*>(raw.data()), raw.size());
            out.product_version = plist_find_string(xml, "ProductVersion");
            out.build_version   = plist_find_string(xml, "ProductBuildVersion");
            out.board_config    = plist_find_string(xml, "DeviceClass");
            // SupportedProductTypes array first <string>
            auto pt_pos = xml.find("<key>SupportedProductTypes</key>");
            if (pt_pos != std::string::npos) {
                auto s1 = xml.find("<string>", pt_pos);
                auto s2 = xml.find("</string>", s1 + 8);
                if (s1 != std::string::npos && s2 != std::string::npos) {
                    out.product_type = xml.substr(s1 + 8, s2 - (s1 + 8));
                }
            }
        }
    }

    // Watch7,x (Series 9 / Ultra 2+) and newer are pure 64-bit arm64e (no arm64_32 collisions)
    out.is_arm64_watch = (out.product_type.rfind("Watch7,", 0) == 0 ||
                          out.product_type.rfind("Watch8,", 0) == 0 ||
                          out.product_type.rfind("Watch9,", 0) == 0);

    CINNA_LOGI("ipsw", "Inspected IPSW: product=%s version=%s (%s) rootfs=%s (%llu bytes, aea=%d)",
               out.product_type.c_str(), out.product_version.c_str(), out.build_version.c_str(),
               out.rootfs_dmg_entry.c_str(), static_cast<unsigned long long>(out.rootfs_size),
               out.is_aea_encrypted ? 1 : 0);
    return true;
}

bool IpswExtractor::prepare_rootfs(const ExtractOptions& opts, BootLayout& out, std::string* err) {
    IpswManifest manifest;
    if (!inspect(opts.ipsw_path, manifest, err)) return false;

    if (opts.on_progress) opts.on_progress("Preparing rootfs directories", 0.10f);

    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path root = fs::path(opts.output_dir) / "rootfs";
    fs::path overlay = fs::path(opts.output_dir) / "overlay";
    fs::create_directories(root / "System/Library/Caches/cinnammonium", ec);
    fs::create_directories(root / "System/Library/CoreServices/Carousel.app", ec);
    fs::create_directories(root / "usr/lib", ec);
    fs::create_directories(overlay / "var/mobile/Library/Preferences", ec);
    fs::create_directories(overlay / "var/mobile/Library/NanoRegistry", ec);

    // Stream-extract any embedded STORE files under rootfs/ (or extract DMG payload if stored)
    std::string extracted_dmg_path;
    std::vector<ZipEntry> entries;
    if (read_zip_entries(opts.ipsw_path, entries, err)) {
        if (opts.on_progress) opts.on_progress("Streaming IPSW payload", 0.45f);
        for (const auto& e : entries) {
            if (e.name == manifest.rootfs_dmg_entry && e.method == 0 && e.uncomp_size > 0) {
                std::vector<uint8_t> dmg;
                if (read_stored_entry(opts.ipsw_path, e, dmg)) {
                    fs::path dmg_out = fs::path(opts.output_dir) / fs::path(e.name).filename();
                    std::ofstream df(dmg_out, std::ios::binary);
                    df.write(reinterpret_cast<const char*>(dmg.data()), static_cast<std::streamsize>(dmg.size()));
                    extracted_dmg_path = dmg_out.string();
                }
            }
        }
    }

#if defined(__APPLE__)
    if (!extracted_dmg_path.empty() && !manifest.is_aea_encrypted) {
        if (opts.on_progress) opts.on_progress("Mounting UDIF/APFS rootfs DMG", 0.65f);
        char dmg_err[256] = {};
        if (TlDisk* disk = tl_disk_open(extracted_dmg_path.c_str(), dmg_err, sizeof(dmg_err))) {
            if (TlVolume* vol = tl_volume_open(disk, dmg_err, sizeof(dmg_err))) {
                CINNA_LOGI("ipsw", "Opened %s volume '%s'", tl_volume_kind(vol), tl_volume_name(vol));
                tl_volume_extract(vol, "/usr/lib/dyld", (root / "usr/lib/dyld").c_str(), dmg_err, sizeof(dmg_err));
                tl_volume_extract(vol, "/System/Library/Caches/com.apple.dyld",
                                  (root / "System/Library/Caches/com.apple.dyld").c_str(), dmg_err, sizeof(dmg_err));
                tl_volume_extract(vol, "/System/Library/CoreServices/Carousel.app",
                                  (root / "System/Library/CoreServices/Carousel.app").c_str(), dmg_err, sizeof(dmg_err));
                tl_volume_close(vol);
            }
            tl_disk_close(disk);
        }
    }
#endif

    if (opts.on_progress) opts.on_progress("Writing Cinnammonium identity & OS seeds", 0.80f);

    const std::string machine = manifest.product_type.empty() ? "Watch7,1" : manifest.product_type;
    const bool is_watch = (machine.rfind("Watch", 0) == 0);
    const bool is_ipad  = (machine.rfind("iPad", 0) == 0);
    const bool is_mac   = (machine.rfind("Mac", 0) == 0 || machine.rfind("VirtualMac", 0) == 0);

    uint32_t pw = 1170, ph = 2532; // iPhone default
    if (is_watch)     { pw = 396;  ph = 484; }
    else if (is_ipad) { pw = 1488; ph = 2266; }
    else if (is_mac)  { pw = 1440; ph = 900; }

    // Write identity file consumed by profile::detect_from_rootfs()
    {
        std::ofstream idf(root / "System/Library/Caches/cinnammonium/identity");
        idf << "machine=" << machine << "\n"
            << "board=" << (manifest.board_config.empty() ? "N207AP" : manifest.board_config) << "\n"
            << "os_version=" << (manifest.product_version.empty() ? "11.0" : manifest.product_version) << "\n"
            << "os_build=" << (manifest.build_version.empty() ? "22R349" : manifest.build_version) << "\n"
            << "panel_width=" << pw << "\n"
            << "panel_height=" << ph << "\n";
    }

    // For watchOS, seed pre-paired NanoRegistry & Carousel preferences in the writable overlay
    // so Carousel skips Setup Assistant / iPhone pairing UI on first boot.
    if (is_watch) {
        std::ofstream nr(overlay / "var/mobile/Library/Preferences/com.apple.NanoRegistry.plist");
        nr << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           << "<plist version=\"1.0\"><dict>\n"
           << "  <key>IsPaired</key><true/>\n"
           << "  <key>IsActive</key><true/>\n"
           << "  <key>PairingStorePath</key><string>/var/mobile/Library/NanoRegistry/PairedDevice</string>\n"
           << "  <key>CompanionProductType</key><string>iPhone16,2</string>\n"
           << "</dict></plist>\n";

        std::ofstream csl(overlay / "var/mobile/Library/Preferences/com.apple.Carousel.plist");
        csl << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<plist version=\"1.0\"><dict>\n"
            << "  <key>CSLSetupComplete</key><true/>\n"
            << "  <key>CSLWristDetectEnabled</key><false/>\n"
            << "</dict></plist>\n";
    }

    // Write iDroid-style launchd disabled.plist so absent SEP/hardware daemons don't hang boot
    auto prof = profile::detect_from_rootfs(root.string());
    write_launchd_disabled_plist(overlay.string(), prof);

    out.manifest = manifest;
    out.rootfs_dir = root.string();
    out.overlay_dir = overlay.string();
    out.carousel_path = is_watch ? "/System/Library/CoreServices/Carousel.app/Carousel"
                                 : (is_mac ? "/System/Library/CoreServices/Finder.app/Contents/MacOS/Finder"
                                           : "/System/Library/CoreServices/SpringBoard.app/SpringBoard");
    out.dyld_path = "/usr/lib/dyld";
    out.shared_cache_path = "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e";
    out.ready = true;

    if (opts.on_progress) opts.on_progress("IPSW extracted and ready to boot", 1.0f);
    return true;
}

bool IpswExtractor::open_prepared_rootfs(const std::string& rootfs_dir, BootLayout& out, std::string* err) {
    namespace fs = std::filesystem;
    if (!fs::exists(rootfs_dir)) {
        if (err) *err = "Prepared rootfs does not exist: " + rootfs_dir;
        return false;
    }
    out = BootLayout{};
    out.rootfs_dir = rootfs_dir;
    out.overlay_dir = (fs::path(rootfs_dir).parent_path() / "overlay").string();
    out.carousel_path = "/System/Library/CoreServices/Carousel.app/Carousel";
    out.dyld_path = "/usr/lib/dyld";
    out.shared_cache_path = "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e";
    out.ready = true;
    return true;
}

} // namespace cinna::ipsw
