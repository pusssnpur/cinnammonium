#pragma once

#include "common/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace cinna::profile {

struct DeviceProfile {
    std::string id;              // e.g. "watch7,1", "d27ap", "ipad14,1", "j313ap", "vmapple"
    OsFamily os_family;
    GuestArch arch;
    ExecutionMode default_mode;
    std::string hw_machine;      // sysctl hw.machine (e.g. "Watch7,1", "iPhone14,7", "iPad14,1", "MacBookAir10,1")
    std::string hw_model;        // sysctl hw.model (e.g. "N207AP", "D27AP", "J310AP", "J313AP")
    std::string target_type;     // hw.targettype
    std::string hostname;
    std::string os_version;      // e.g. "27.2", "27.2.1", "15.0"
    std::string os_build;        // e.g. "24S118", "24B156"
    std::string os_release;      // kern.osrelease (Darwin version)
    std::string kern_version;    // kern.version
    uint32_t screen_w = 0;
    uint32_t screen_h = 0;
    uint32_t display_scale = 2;
    uint32_t ppi = 326;
    uint32_t physmem_mb = 2048;
    uint32_t ncpu = 2;
    uint32_t page_size = 0x4000;          // 16 KB for modern arm64/arm64_32, 4 KB for legacy armv7
    uint64_t guest_va_limit = 0x1800000000ULL; // 96 GiB (iOS/iPadOS/watchOS) or 192 GiB (macOS)
    uint64_t shared_cache_base = 0x180000000ULL;
    uint64_t commpage_ro = 0x0000000FFFFF4000ULL;
    uint64_t commpage_rw = 0x0000000FFFFFC000ULL;
    bool has_digital_crown = false;       // watchOS
    bool has_personas = true;             // iOS/iPadOS launchd personas (false on watchOS)
    bool has_cryptex = true;              // modern iOS/iPadOS/macOS (false on watchOS / legacy iOS)
    bool supports_metal = true;           // false on legacy pre-Metal iOS (1-7)
};

// Returns all built-in profiles across watchOS, iOS, iPadOS, and macOS.
const std::vector<DeviceProfile>& all_profiles();

// Lookup by profile id (case-insensitive) or OS family default.
const DeviceProfile* find_profile(const std::string& id);
const DeviceProfile& default_profile_for(OsFamily family);

// Auto-detect profile from an extracted firmware rootfs (SystemVersion.plist / identity file).
DeviceProfile detect_from_rootfs(const std::string& rootfs_path, const std::string& override_id = "");

} // namespace cinna::profile
