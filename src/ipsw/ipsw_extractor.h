#pragma once

#include "common/types.h"
#include "profile/profile.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace cinna::ipsw {

struct IpswManifest {
    std::string product_type;      // e.g. "Watch7,1" (Series 9) or "Watch7,5" (Ultra 2)
    std::string product_version;   // e.g. "11.0" / "27.2"
    std::string build_version;     // e.g. "22R349" / "24S118"
    std::string board_config;      // e.g. "N207AP"
    std::string rootfs_dmg_entry;  // Largest .dmg (or .dmg.aea) inside the IPSW zip
    std::string devicetree_entry;  // Firmware/all_flash/DeviceTree.*.im4p
    uint64_t    rootfs_size = 0;
    bool        is_aea_encrypted = false;
    bool        is_arm64_watch = false;
};

struct ExtractOptions {
    std::string ipsw_path;         // Local .ipsw path (or downloaded OTA zip)
    std::string output_dir;        // Destination rootfs directory (e.g. Documents/watchos/<build>/)
    std::string aea_key_b64;       // Optional AEA symmetric key if rootfs is .dmg.aea
    std::function<void(const std::string& stage, float progress)> on_progress;
};

struct BootLayout {
    IpswManifest manifest;
    std::string rootfs_dir;
    std::string overlay_dir;
    std::string carousel_path;     // /System/Library/CoreServices/Carousel.app/Carousel
    std::string dyld_path;         // /usr/lib/dyld
    std::string shared_cache_path; // /System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e
    bool        ready = false;
};

// Pure-C++ ZIP Central Directory reader (zero external dependencies; works identically on iOS & Linux).
// Supports streaming inspection & STORE/DEFLATE extraction of IPSW archives without loading the
// multi-GB IPSW into RAM (critical to avoid iOS Jetsam kills).
class IpswExtractor {
public:
    // Inspect an IPSW archive and parse BuildManifest.plist + locate rootfs DMG & DeviceTree.
    static bool inspect(const std::string& ipsw_path, IpswManifest& out, std::string* err = nullptr);

    // Extract IPSW rootfs, write Cinnammonium identity metadata, seed NanoRegistry plist overrides,
    // and prepare the Carousel boot layout.
    static bool prepare_rootfs(const ExtractOptions& opts, BootLayout& out, std::string* err = nullptr);

    // Inspect an already-extracted rootfs directory (e.g. on subsequent launches).
    static bool open_prepared_rootfs(const std::string& rootfs_dir, BootLayout& out, std::string* err = nullptr);
};

} // namespace cinna::ipsw
