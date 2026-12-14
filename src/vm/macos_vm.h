#pragma once

#include "jit/jit_wx.h"
#include "profile/profile.h"

#include <cstdint>
#include <string>

namespace cinna::vm {

struct MacOsVmConfig {
    std::string boot_rom_path;   // AVPBooter.vmapple2.bin
    std::string disk_image_path; // macOS APFS disk image
    std::string aux_image_path;  // NVRAM / aux storage
    uint32_t ram_mb = 4096;
    uint32_t ncpu = 4;
    uint32_t screen_w = 1920;
    uint32_t screen_h = 1080;
};

// Full-system macOS VM coordinator (integrates Henge's arm64-to-arm64 JIT + vmapple + PVG).
// Used when booting full macOS kernels (macOS 13–27), while watchOS/iOS/iPadOS/lightweight macOS
// run via the Purplish-style usermode XNU Kernel.
class MacOsVm {
public:
    explicit MacOsVm(const profile::DeviceProfile& prof);
    ~MacOsVm();

    bool configure(const MacOsVmConfig& cfg, std::string* err = nullptr);
    bool is_configured() const { return configured_; }
    const MacOsVmConfig& config() const { return cfg_; }

    // Boots AVPBooter -> iBoot -> XNU using Henge's vmapple + PVG Metal replay.
    int boot_blocking();

private:
    profile::DeviceProfile profile_;
    MacOsVmConfig cfg_;
    jit::JitRegion jit_region_;
    bool configured_ = false;
};

} // namespace cinna::vm
