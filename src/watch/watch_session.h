#pragma once

#include "gfx/surface.h"
#include "ipsw/ipsw_extractor.h"
#include "kern/kernel.h"
#include "loader/watchos_patcher.h"
#include "watch/nano_registry.h"
#include "watch/watch_hid.h"

#include <memory>
#include <string>
#include <vector>

namespace cinna::watch {

// End-to-end watchOS-on-iOS user-space runtime orchestrator.
// Connects:
//   1. Real IPSW extraction & rootfs preparation (ipsw::IpswExtractor)
//   2. PLATFORM_WATCHOS Mach-O patching & arm64e PAC stripping (loader::watchos_patcher)
//   3. Usermode XNU kernel & Mach/BSD syscall translation (kern::Kernel)
//   4. NanoRegistry + pairedsyncd stubs to boot past pairing into Carousel (watch::NanoRegistryStub)
//   5. Digital Crown, Side/Action buttons, Force Touch, Wrist Detection & Taptic (watch::WatchHidHub)
//   6. Carousel IOSurface framebuffer -> host CAMetalLayer presenter (gfx::SurfaceManager)
class WatchSession {
public:
    WatchSession() = default;
    ~WatchSession() = default;

    // Boot from a real .ipsw file (extracts streaming-style to work_dir, then initializes session).
    bool boot_from_ipsw(const std::string& ipsw_path,
                        const std::string& work_dir,
                        std::function<void(const std::string&, float)> on_progress = nullptr,
                        std::string* err = nullptr);

    // Boot from an already-extracted watchOS rootfs directory.
    bool boot_from_rootfs(const std::string& rootfs_dir,
                          const std::string& profile_override = "watchos-s9",
                          std::string* err = nullptr);

    // Patch (PLATFORM_WATCHOS -> PLATFORM_IOS + strip PAC) and spawn a watchOS binary (e.g. Carousel).
    std::shared_ptr<kern::Task> launch_watchos_binary_bytes(const std::string& name,
                                                            std::vector<uint8_t> macho_bytes,
                                                            loader::WatchOsPatchStats* patch_stats = nullptr,
                                                            std::string* err = nullptr);

    kern::Kernel* kernel() { return kernel_.get(); }
    WatchHidHub& hid() { return hid_; }
    gfx::SurfaceManager& surfaces() { return surfaces_; }
    std::shared_ptr<NanoRegistryStub> nano_registry() const { return nano_registry_; }
    const ipsw::BootLayout& layout() const { return layout_; }
    uint32_t primary_surface_id() const { return primary_surface_id_; }

private:
    bool initialize_runtime(const std::string& profile_override, std::string* err);

    ipsw::BootLayout layout_;
    std::unique_ptr<kern::Kernel> kernel_;
    std::shared_ptr<NanoRegistryStub> nano_registry_;
    WatchHidHub hid_;
    gfx::SurfaceManager surfaces_;
    uint32_t primary_surface_id_ = 0;
};

} // namespace cinna::watch
