#include "profile/profile.h"
#include "common/log.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace cinna::profile {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

const std::vector<DeviceProfile> kProfiles = {
    // --- watchOS (Purplish/iDroid usermode XNU replacement) ---
    {
        .id = "watchos-s9",
        .os_family = OsFamily::watchOS,
        .arch = GuestArch::ARM64e,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "Watch7,1",
        .hw_model = "N207AP",
        .target_type = "N207",
        .hostname = "Apple-Watch",
        .os_version = "27.2",
        .os_build = "24S118",
        .os_release = "27.2.0",
        .kern_version = "Darwin Kernel Version 27.2.0: root:xnu-13432.42.3~28/RELEASE_ARM64_T8310",
        .screen_w = 396,
        .screen_h = 484,
        .display_scale = 2,
        .ppi = 326,
        .physmem_mb = 2048,
        .ncpu = 2,
        .page_size = 0x4000,
        .guest_va_limit = 0x1800000000ULL,
        .shared_cache_base = 0x180000000ULL,
        .commpage_ro = 0x0000000FFFFF4000ULL,
        .commpage_rw = 0x0000000FFFFFC000ULL,
        .has_digital_crown = true,
        .has_personas = false,
        .has_cryptex = false,
        .supports_metal = true,
    },
    {
        .id = "watchos-s4",
        .os_family = OsFamily::watchOS,
        .arch = GuestArch::ARM64_32,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "Watch4,1",
        .hw_model = "N131sAP",
        .target_type = "N131s",
        .hostname = "Apple-Watch",
        .os_version = "10.6.1",
        .os_build = "21U580",
        .os_release = "23.6.0",
        .kern_version = "Darwin Kernel Version 23.6.0: root:xnu-10063.141.1~2/RELEASE_ARM64_T8006",
        .screen_w = 324,
        .screen_h = 394,
        .display_scale = 2,
        .ppi = 326,
        .physmem_mb = 1024,
        .ncpu = 2,
        .page_size = 0x4000,
        .guest_va_limit = 0x100000000ULL, // ILP32 4 GiB address space
        .shared_cache_base = 0x18000000ULL,
        .commpage_ro = 0xFFFF4000ULL,
        .commpage_rw = 0xFFFFC000ULL,
        .has_digital_crown = true,
        .has_personas = false,
        .has_cryptex = false,
        .supports_metal = true,
    },
    {
        .id = "watchos-s3",
        .os_family = OsFamily::watchOS,
        .arch = GuestArch::ARMv7k,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "Watch3,3",
        .hw_model = "N121sAP",
        .target_type = "N121s",
        .hostname = "Apple-Watch",
        .os_version = "8.8.1",
        .os_build = "19U512",
        .os_release = "21.6.0",
        .kern_version = "Darwin Kernel Version 21.6.0: root:xnu-8020.140.41~1/RELEASE_ARM_T8004",
        .screen_w = 272,
        .screen_h = 340,
        .display_scale = 2,
        .ppi = 290,
        .physmem_mb = 768,
        .ncpu = 2,
        .page_size = 0x1000,
        .guest_va_limit = 0x100000000ULL,
        .shared_cache_base = 0x18000000ULL,
        .commpage_ro = 0xFFFF4000ULL,
        .commpage_rw = 0xFFFFC000ULL,
        .has_digital_crown = true,
        .has_personas = false,
        .has_cryptex = false,
        .supports_metal = true,
    },

    // --- iOS (Modern arm64e + Legacy armv7/arm64) ---
    {
        .id = "ios-modern",
        .os_family = OsFamily::iOS,
        .arch = GuestArch::ARM64e,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "iPhone14,7",
        .hw_model = "D27AP",
        .target_type = "D27",
        .hostname = "iPhone",
        .os_version = "27.2.1",
        .os_build = "24B156",
        .os_release = "27.2.0",
        .kern_version = "Darwin Kernel Version 27.2.0: root:xnu-13432.42.3~28/RELEASE_ARM64_T8110",
        .screen_w = 1170,
        .screen_h = 2532,
        .display_scale = 3,
        .ppi = 460,
        .physmem_mb = 6144,
        .ncpu = 6,
        .page_size = 0x4000,
        .guest_va_limit = 0x1800000000ULL,
        .shared_cache_base = 0x180000000ULL,
        .commpage_ro = 0x0000000FFFFF4000ULL,
        .commpage_rw = 0x0000000FFFFFC000ULL,
        .has_digital_crown = false,
        .has_personas = true,
        .has_cryptex = true,
        .supports_metal = true,
    },
    {
        .id = "ios6-n90ap",
        .os_family = OsFamily::iOS,
        .arch = GuestArch::ARMv7,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "iPhone3,1",
        .hw_model = "N90AP",
        .target_type = "N90",
        .hostname = "iPhone",
        .os_version = "6.1.3",
        .os_build = "10B329",
        .os_release = "13.0.0",
        .kern_version = "Darwin Kernel Version 13.0.0: root:xnu-2107.7.55~12/RELEASE_ARM_S5L8930X",
        .screen_w = 640,
        .screen_h = 960,
        .display_scale = 2,
        .ppi = 326,
        .physmem_mb = 512,
        .ncpu = 1,
        .page_size = 0x1000,
        .guest_va_limit = 0x100000000ULL,
        .shared_cache_base = 0x2C000000ULL,
        .commpage_ro = 0xFFFF1000ULL,
        .commpage_rw = 0xFFFF1000ULL,
        .has_digital_crown = false,
        .has_personas = false,
        .has_cryptex = false,
        .supports_metal = false,
    },

    // --- iPadOS ---
    {
        .id = "ipados-modern",
        .os_family = OsFamily::iPadOS,
        .arch = GuestArch::ARM64e,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "iPad14,1",
        .hw_model = "J310AP",
        .target_type = "J310",
        .hostname = "iPad",
        .os_version = "27.2.1",
        .os_build = "24B156",
        .os_release = "27.2.0",
        .kern_version = "Darwin Kernel Version 27.2.0: root:xnu-13432.42.3~28/RELEASE_ARM64_T8110",
        .screen_w = 1488,
        .screen_h = 2266,
        .display_scale = 2,
        .ppi = 326,
        .physmem_mb = 4096,
        .ncpu = 6,
        .page_size = 0x4000,
        .guest_va_limit = 0x1800000000ULL,
        .shared_cache_base = 0x180000000ULL,
        .commpage_ro = 0x0000000FFFFF4000ULL,
        .commpage_rw = 0x0000000FFFFFC000ULL,
        .has_digital_crown = false,
        .has_personas = true,
        .has_cryptex = true,
        .supports_metal = true,
    },

    // --- macOS (Usermode XNU & Full-System HengeVM vmapple) ---
    {
        .id = "macos-usermode",
        .os_family = OsFamily::macOS,
        .arch = GuestArch::ARM64e,
        .default_mode = ExecutionMode::UsermodeXNU,
        .hw_machine = "MacBookAir10,1",
        .hw_model = "J313AP",
        .target_type = "J313",
        .hostname = "MacBook-Air",
        .os_version = "15.4",
        .os_build = "24E248",
        .os_release = "24.4.0",
        .kern_version = "Darwin Kernel Version 24.4.0: root:xnu-11417.101.15~1/RELEASE_ARM64_T8103",
        .screen_w = 1440,
        .screen_h = 900,
        .display_scale = 2,
        .ppi = 227,
        .physmem_mb = 8192,
        .ncpu = 4,
        .page_size = 0x4000,
        .guest_va_limit = 0x3000000000ULL, // 192 GiB
        .shared_cache_base = 0x180000000ULL,
        .commpage_ro = 0x0000000FFFFF4000ULL,
        .commpage_rw = 0x0000000FFFFFC000ULL,
        .has_digital_crown = false,
        .has_personas = false,
        .has_cryptex = true,
        .supports_metal = true,
    },
    {
        .id = "macos-vmapple",
        .os_family = OsFamily::macOS,
        .arch = GuestArch::ARM64,
        .default_mode = ExecutionMode::FullSystemVM,
        .hw_machine = "VirtualMac2,1",
        .hw_model = "VMA2MACOSAP",
        .target_type = "VMA2",
        .hostname = "HengeMac",
        .os_version = "15.4",
        .os_build = "24E248",
        .os_release = "24.4.0",
        .kern_version = "Darwin Kernel Version 24.4.0: root:xnu-11417.101.15~1/RELEASE_ARM64_VMAPPLE",
        .screen_w = 1920,
        .screen_h = 1080,
        .display_scale = 2,
        .ppi = 220,
        .physmem_mb = 4096,
        .ncpu = 4,
        .page_size = 0x4000,
        .guest_va_limit = 0x3000000000ULL,
        .shared_cache_base = 0x180000000ULL,
        .commpage_ro = 0x0000000FFFFF4000ULL,
        .commpage_rw = 0x0000000FFFFFC000ULL,
        .has_digital_crown = false,
        .has_personas = false,
        .has_cryptex = true,
        .supports_metal = true,
    },
};

} // namespace

const std::vector<DeviceProfile>& all_profiles() {
    return kProfiles;
}

const DeviceProfile* find_profile(const std::string& id) {
    const std::string key = to_lower(id);
    for (const auto& p : kProfiles) {
        if (to_lower(p.id) == key || to_lower(p.hw_machine) == key || to_lower(p.hw_model) == key) {
            return &p;
        }
    }
    return nullptr;
}

const DeviceProfile& default_profile_for(OsFamily family) {
    for (const auto& p : kProfiles) {
        if (p.os_family == family) {
            return p;
        }
    }
    return kProfiles.front();
}

DeviceProfile detect_from_rootfs(const std::string& rootfs_path, const std::string& override_id) {
    if (!override_id.empty()) {
        if (const auto* p = find_profile(override_id)) {
            return *p;
        }
        CINNA_LOGW("profile", "Unknown profile override '%s', falling back to auto-detect", override_id.c_str());
    }

    // Check iDroid/fwprep-compatible identity file: <rootfs>/System/Library/Caches/cinnammonium/identity
    // or <rootfs>/System/Library/Caches/idroid/identity
    const std::string candidates[] = {
        rootfs_path + "/System/Library/Caches/cinnammonium/identity",
        rootfs_path + "/System/Library/Caches/idroid/identity",
    };
    for (const auto& path : candidates) {
        std::ifstream f(path);
        if (!f.is_open()) continue;

        DeviceProfile prof = default_profile_for(OsFamily::iOS);
        std::string line;
        while (std::getline(f, line)) {
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if (k == "machine") {
                prof.hw_machine = v;
                if (v.rfind("Watch", 0) == 0) {
                    prof = default_profile_for(OsFamily::watchOS);
                    prof.hw_machine = v;
                } else if (v.rfind("iPad", 0) == 0) {
                    prof = default_profile_for(OsFamily::iPadOS);
                    prof.hw_machine = v;
                } else if (v.rfind("Mac", 0) == 0 || v.rfind("VirtualMac", 0) == 0) {
                    prof = default_profile_for(OsFamily::macOS);
                    prof.hw_machine = v;
                }
            } else if (k == "board") {
                prof.hw_model = v;
            } else if (k == "target_type") {
                prof.target_type = v;
            } else if (k == "os_version") {
                prof.os_version = v;
            } else if (k == "os_build") {
                prof.os_build = v;
            } else if (k == "panel_width") {
                prof.screen_w = static_cast<uint32_t>(std::stoul(v));
            } else if (k == "panel_height") {
                prof.screen_h = static_cast<uint32_t>(std::stoul(v));
            }
        }
        CINNA_LOGI("profile", "Detected %s (%s / %s) from %s",
                   os_family_name(prof.os_family), prof.hw_machine.c_str(),
                   prof.os_version.c_str(), path.c_str());
        return prof;
    }

    return default_profile_for(OsFamily::watchOS);
}

} // namespace cinna::profile
