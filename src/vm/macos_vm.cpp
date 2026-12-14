#include "vm/macos_vm.h"
#include "common/log.h"

#include <filesystem>

namespace cinna::vm {

MacOsVm::MacOsVm(const profile::DeviceProfile& prof) : profile_(prof) {}

MacOsVm::~MacOsVm() {
    jit::JitWxManager::release(jit_region_);
}

bool MacOsVm::configure(const MacOsVmConfig& cfg, std::string* err) {
    if (cfg.ram_mb < 1024) {
        if (err) *err = "macOS full-system VM requires at least 1024 MB RAM";
        return false;
    }
    if (!cfg.boot_rom_path.empty() && !std::filesystem::exists(cfg.boot_rom_path)) {
        if (err) *err = "Boot ROM not found: " + cfg.boot_rom_path;
        return false;
    }
    if (!cfg.disk_image_path.empty() && !std::filesystem::exists(cfg.disk_image_path)) {
        if (err) *err = "Disk image not found: " + cfg.disk_image_path;
        return false;
    }
    cfg_ = cfg;
    configured_ = true;
    CINNA_LOGI("macos_vm", "Configured vmapple VM (%u MB RAM, %u vCPUs, %ux%u)",
               cfg_.ram_mb, cfg_.ncpu, cfg_.screen_w, cfg_.screen_h);
    return true;
}

int MacOsVm::boot_blocking() {
    if (!configured_) {
        CINNA_LOGE("macos_vm", "Cannot boot: VM not configured");
        return -1;
    }
    jit_region_ = jit::JitWxManager::allocate(64ULL * 1024 * 1024);
    if (!jit_region_.valid()) {
        CINNA_LOGE("macos_vm", "Failed to allocate JIT region for vmapple VM");
        return -1;
    }
    CINNA_LOGI("macos_vm", "HengeVM vmapple backend ready (boot_rom='%s', disk='%s')",
               cfg_.boot_rom_path.c_str(), cfg_.disk_image_path.c_str());
    return 0;
}

} // namespace cinna::vm
