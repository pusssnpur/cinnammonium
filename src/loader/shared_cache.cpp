#include "loader/shared_cache.h"
#include "common/log.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace cinna::loader {

namespace {

struct DyldCacheHeaderPrefix {
    char     magic[16];
    uint32_t mappingOffset;
    uint32_t mappingCount;
    uint32_t imagesOffsetOld;
    uint32_t imagesCountOld;
    uint64_t dyldBaseAddress;
};

struct DyldCacheMappingInfo {
    uint64_t address;
    uint64_t size;
    uint64_t fileOffset;
    uint32_t maxProt;
    uint32_t initProt;
};

uint8_t prot_from_mach(uint32_t p) {
    uint8_t out = 0;
    if (p & 1) out |= mem::PROT_R;
    if (p & 2) out |= mem::PROT_W;
    if (p & 4) out |= mem::PROT_X;
    return out;
}

} // namespace

bool SharedCacheLoader::inspect(const std::string& cache_path, SharedCacheInfo& out, std::string* err) {
    std::ifstream f(cache_path, std::ios::binary);
    if (!f.is_open()) {
        if (err) *err = "Cannot open dyld_shared_cache: " + cache_path;
        return false;
    }

    DyldCacheHeaderPrefix hdr{};
    f.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!f.good() || std::strncmp(hdr.magic, "dyld_v1", 7) != 0) {
        if (err) *err = "Invalid dyld_shared_cache magic";
        return false;
    }
    if (hdr.mappingCount == 0 || hdr.mappingCount > 64) {
        if (err) *err = "Invalid dyld_shared_cache mappingCount";
        return false;
    }

    out = SharedCacheInfo{};
    out.magic = std::string(hdr.magic, strnlen(hdr.magic, sizeof(hdr.magic)));
    out.images_count = hdr.imagesCountOld;

    f.seekg(static_cast<std::streamoff>(hdr.mappingOffset));
    for (uint32_t i = 0; i < hdr.mappingCount; ++i) {
        DyldCacheMappingInfo mi{};
        f.read(reinterpret_cast<char*>(&mi), sizeof(mi));
        if (!f.good()) break;
        SharedCacheMapping m;
        m.address = mi.address;
        m.size = mi.size;
        m.file_offset = mi.fileOffset;
        m.max_prot = mi.maxProt;
        m.init_prot = mi.initProt;
        if (i == 0) out.base_address = mi.address;
        out.mappings.push_back(m);
    }

    CINNA_LOGI("shared_cache", "Inspected '%s' base=0x%llx mappings=%zu",
               out.magic.c_str(),
               static_cast<unsigned long long>(out.base_address),
               out.mappings.size());
    return !out.mappings.empty();
}

bool SharedCacheLoader::map_into_mmu(const std::string& cache_path,
                                     mem::SoftMMU& mmu,
                                     SharedCacheInfo& out,
                                     std::string* err) {
    if (!inspect(cache_path, out, err)) return false;

    std::ifstream f(cache_path, std::ios::binary);
    if (!f.is_open()) {
        if (err) *err = "Cannot reopen dyld_shared_cache";
        return false;
    }

    // Stream each mapping in 1 MB chunks to stay lightweight under iOS Jetsam limits.
    constexpr size_t kChunk = 1024 * 1024;
    std::vector<uint8_t> buf(kChunk);

    for (const auto& m : out.mappings) {
        if (m.address + m.size > mmu.va_limit()) {
            CINNA_LOGW("shared_cache", "Skipping mapping 0x%llx (exceeds va_limit 0x%llx)",
                       static_cast<unsigned long long>(m.address),
                       static_cast<unsigned long long>(mmu.va_limit()));
            continue;
        }
        if (!mmu.map(m.address, m.size, prot_from_mach(m.init_prot))) {
            if (err) *err = "Failed to map shared cache segment";
            return false;
        }
        f.seekg(static_cast<std::streamoff>(m.file_offset));
        uint64_t remaining = m.size;
        uint64_t va = m.address;
        while (remaining > 0) {
            size_t to_read = static_cast<size_t>(std::min<uint64_t>(remaining, kChunk));
            f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(to_read));
            size_t got = static_cast<size_t>(f.gcount());
            if (got == 0) break;
            mmu.write(va, buf.data(), got);
            va += got;
            remaining -= got;
        }
    }

    // Also map numbered subcaches (.01, .02, ...) if present on disk (iOS 15+ / watchOS / macOS).
    if (cache_path.find(".0") == std::string::npos) {
        for (int idx = 1; idx <= 32; ++idx) {
            std::ostringstream ss;
            ss << cache_path << "." << std::setw(2) << std::setfill('0') << idx;
            std::string sub_path = ss.str();
            if (!std::filesystem::exists(sub_path)) break;
            SharedCacheInfo sub_info;
            map_into_mmu(sub_path, mmu, sub_info, nullptr);
        }
    }
    return true;
}

} // namespace cinna::loader
