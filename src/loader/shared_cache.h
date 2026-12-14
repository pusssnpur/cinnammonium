#pragma once

#include "mem/soft_mmu.h"

#include <cstdint>
#include <string>
#include <vector>

namespace cinna::loader {

struct SharedCacheMapping {
    uint64_t address = 0;
    uint64_t size = 0;
    uint64_t file_offset = 0;
    uint32_t max_prot = 0;
    uint32_t init_prot = 0;
};

struct SharedCacheInfo {
    std::string magic; // e.g. "dyld_v1  arm64e"
    uint64_t base_address = 0;
    std::vector<SharedCacheMapping> mappings;
    uint32_t images_count = 0;
};

// Parses Apple's dyld_shared_cache header (watchOS, iOS, iPadOS, macOS) and maps its
// segments into a template SoftMMU so every guest task can COW-share the cache at zero RAM cost.
class SharedCacheLoader {
public:
    static bool inspect(const std::string& cache_path, SharedCacheInfo& out, std::string* err = nullptr);
    static bool map_into_mmu(const std::string& cache_path, mem::SoftMMU& mmu, SharedCacheInfo& out, std::string* err = nullptr);
};

} // namespace cinna::loader
