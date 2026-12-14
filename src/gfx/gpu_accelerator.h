#pragma once

#include "gfx/surface.h"
#include "kern/iokit.h"
#include "profile/profile.h"

#include <atomic>
#include <cstdint>
#include <functional>

namespace cinna::gfx {

// Ported from iDroid kernel/gpu.h:
// Connect types for IOAcceleratorES ('RGFX' bundle client, 'RGSE' shared event client).
constexpr uint32_t kGpuBundleClient = 0x52474658u; // 'RGFX'
constexpr uint32_t kGpuEventClient  = 0x52475345u; // 'RGSE'

using MetalSubmitCallback = std::function<bool(const uint8_t* data, size_t len)>;

// Registers IOAcceleratorES (Metal GPU) and IOMobileFramebuffer (AppleCLCD2 display swap)
// UserClient factories on `registry`, routing guest GPU/display calls to SurfaceManager & MetalBridge.
class GpuAccelerator {
public:
    GpuAccelerator(SurfaceManager& surfaces, uint32_t primary_surface_id, const profile::DeviceProfile& prof);

    void bind_to_iokit(kern::iokit::IOKitRegistry& registry);
    void set_metal_submit_callback(MetalSubmitCallback cb);

    uint64_t next_context_id() { return next_ctx_.fetch_add(1, std::memory_order_relaxed); }
    uint64_t next_event_id()   { return next_evt_.fetch_add(1, std::memory_order_relaxed); }
    uint64_t submitted_batches() const { return batches_.load(std::memory_order_relaxed); }
    uint64_t swap_count() const { return swaps_.load(std::memory_order_relaxed); }

    int32_t handle_gpu_method(kern::iokit::ExternalMethodArgs& args);
    int32_t handle_display_method(kern::iokit::ExternalMethodArgs& args);

private:
    SurfaceManager& surfaces_;
    uint32_t primary_surface_id_;
    profile::DeviceProfile profile_;
    MetalSubmitCallback on_metal_submit_;
    std::atomic<uint64_t> next_ctx_{1};
    std::atomic<uint64_t> next_evt_{1};
    std::atomic<uint64_t> batches_{0};
    std::atomic<uint64_t> swaps_{0};
};

} // namespace cinna::gfx
