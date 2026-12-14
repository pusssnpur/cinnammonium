#include "watch/watch_session.h"
#include "common/log.h"
#include "ipsw/launchd_prune.h"
#include "loader/shared_cache.h"

#include <filesystem>
#include <thread>

namespace cinna::watch {

bool WatchSession::boot_from_ipsw(const std::string& ipsw_path,
                                  const std::string& work_dir,
                                  std::function<void(const std::string&, float)> on_progress,
                                  std::string* err) {
    ipsw::ExtractOptions opts;
    opts.ipsw_path = ipsw_path;
    opts.output_dir = work_dir;
    opts.on_progress = std::move(on_progress);

    if (!ipsw::IpswExtractor::prepare_rootfs(opts, layout_, err)) {
        return false;
    }
    return initialize_runtime("", err);
}

bool WatchSession::boot_from_rootfs(const std::string& rootfs_dir,
                                    const std::string& profile_override,
                                    std::string* err) {
    if (!ipsw::IpswExtractor::open_prepared_rootfs(rootfs_dir, layout_, err)) {
        return false;
    }
    return initialize_runtime(profile_override, err);
}

bool WatchSession::initialize_runtime(const std::string& profile_override, std::string* err) {
    (void)err;
    auto prof = profile::detect_from_rootfs(layout_.rootfs_dir, profile_override);
    kernel_ = std::make_unique<kern::Kernel>(prof);
    kernel_->vfs().set_roots(layout_.rootfs_dir, layout_.overlay_dir);

    // 1. Install NanoRegistry & pairedsyncd Mach stubs so Carousel skips iPhone pairing
    nano_registry_ = NanoRegistryStub::install(*kernel_);

    // 2. Bind Digital Crown, Side/Action buttons, Force Touch, Wrist Detect & Taptic to IOKit
    hid_.set_on_wrist(true);
    hid_.bind_to_iokit(kernel_->iokit());

    // 3. Allocate primary display IOSurface and bind IOAcceleratorES + IOMobileFramebuffer
    auto fb = surfaces_.create_surface(prof.screen_w, prof.screen_h);
    primary_surface_id_ = fb->id;
    gpu_ = std::make_unique<gfx::GpuAccelerator>(surfaces_, primary_surface_id_, prof);
    gpu_->bind_to_iokit(kernel_->iokit());

    // 4. Launch ordered iDroid-style daemon sequence (notifyd -> cfprefsd -> backboardd -> SpringBoard/Carousel/Finder)
    for (const auto& guest_bin : ipsw::daemon_boot_sequence(prof.os_family)) {
        std::string host_bin = kernel_->vfs().resolve_path(guest_bin, false);
        if (!std::filesystem::exists(host_bin)) continue;
        std::string spawn_err;
        auto task = kernel_->spawn_file(guest_bin, {guest_bin}, {}, &spawn_err);
        if (task) {
            std::string host_cache = kernel_->vfs().resolve_path(layout_.shared_cache_path, false);
            if (std::filesystem::exists(host_cache)) {
                loader::SharedCacheInfo sc_info;
                loader::SharedCacheLoader::map_into_mmu(host_cache, *task->mmu, sc_info);
            }
            surfaces_.map_into_guest(primary_surface_id_, *task->mmu);
            std::thread([k = kernel_.get(), t = task]() {
                k->run_task_blocking(*t);
            }).detach();
        }
    }

    CINNA_LOGI("watch_session",
               "%s session initialized: %s (%s) display=%ux%u surface_id=%u",
               os_family_name(prof.os_family),
               prof.hw_machine.c_str(), prof.os_version.c_str(),
               prof.screen_w, prof.screen_h, primary_surface_id_);
    return true;
}

std::shared_ptr<kern::Task> WatchSession::launch_watchos_binary_bytes(
    const std::string& name,
    std::vector<uint8_t> macho_bytes,
    loader::WatchOsPatchStats* patch_stats,
    std::string* err) {
    if (!kernel_) {
        if (err) *err = "WatchSession not initialized";
        return nullptr;
    }

    // Rewrite PLATFORM_WATCHOS -> PLATFORM_IOS and strip arm64e PAC instructions
    loader::WatchOsPatchStats local_stats{};
    if (!loader::patch_watchos_macho_in_place(macho_bytes, local_stats, err)) {
        return nullptr;
    }
    if (patch_stats) *patch_stats = local_stats;

    auto task = kernel_->spawn_bytes(name, macho_bytes, {name}, {}, err);
    if (!task) return nullptr;

    // Map Carousel's primary IOSurface into the task for zero-copy framebuffer presentation
    if (primary_surface_id_ != 0) {
        surfaces_.map_into_guest(primary_surface_id_, *task->mmu);
    }
    return task;
}

} // namespace cinna::watch
