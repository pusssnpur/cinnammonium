#pragma once

#include "jit/jit_wx.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cinna::loader {

// Mach-O platform IDs (mach-o/loader.h)
constexpr uint32_t kPlatformMacOS            = 1;
constexpr uint32_t kPlatformIOS              = 2;
constexpr uint32_t kPlatformTvOS             = 3;
constexpr uint32_t kPlatformWatchOS          = 4;
constexpr uint32_t kPlatformWatchOSSimulator = 9;

constexpr uint32_t kLcVersionMinWatchOS      = 0x30;
constexpr uint32_t kLcBuildVersion           = 0x32;
constexpr uint32_t kLcDyldChainedFixups      = 0x80000034u;

struct WatchOsPatchStats {
    bool     rewrote_platform = false;
    uint32_t original_platform = 0;
    bool     stripped_arm64e_subtype = false;
    uint32_t pac_insns_stripped = 0;
    uint32_t retaa_converted = 0;
    uint32_t braa_converted = 0;
};

struct MappedWatchImage {
    uint8_t* text_rw = nullptr;
    uint8_t* text_rx = nullptr;
    size_t   text_size = 0;
    uint64_t entry_offset = 0;
    WatchOsPatchStats stats;

    void* entry_rx() const {
        return text_rx ? (text_rx + entry_offset) : nullptr;
    }
};

// Rewrites an in-memory watchOS arm64/arm64e Mach-O binary for native execution inside an iOS host:
//   1. Rewrites LC_BUILD_VERSION PLATFORM_WATCHOS (4) -> PLATFORM_IOS (2)
//   2. Normalizes CPU_SUBTYPE_ARM64E -> CPU_SUBTYPE_ARM64_ALL
//   3. Strips arm64e PAC instructions (PACIASP/AUTIASP/RETAA/RETAB/BRAAZ/BLRAAZ/PAC*/AUT*) in __TEXT
bool patch_watchos_macho_in_place(std::vector<uint8_t>& macho,
                                  WatchOsPatchStats& stats,
                                  std::string* err = nullptr);

// Strip arm64e PAC instructions in a raw AArch64 instruction buffer.
uint32_t strip_pac_instructions(uint32_t* insns, size_t count, WatchOsPatchStats* stats = nullptr);

// Map a patched watchOS Mach-O __TEXT directly into a StikJIT split-W^X region (lightweight;
// no 4-8 GB guest RAM reservation, no heavy software MMU).
bool map_watchos_image_into_jit(const std::vector<uint8_t>& patched_macho,
                                jit::JitRegion& jit_region,
                                MappedWatchImage& out,
                                std::string* err = nullptr);

} // namespace cinna::loader
