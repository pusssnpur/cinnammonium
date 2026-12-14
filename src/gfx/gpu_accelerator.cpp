#include "gfx/gpu_accelerator.h"
#include "common/log.h"

namespace cinna::gfx {

namespace {

class GpuUserClient final : public kern::iokit::UserClient {
public:
    explicit GpuUserClient(GpuAccelerator& gpu) : gpu_(gpu) {}
    const char* service_class() const override { return "IOAcceleratorES"; }
    int32_t external_method(kern::iokit::ExternalMethodArgs& args) override {
        return gpu_.handle_gpu_method(args);
    }
private:
    GpuAccelerator& gpu_;
};

class DisplayUserClient final : public kern::iokit::UserClient {
public:
    explicit DisplayUserClient(GpuAccelerator& gpu) : gpu_(gpu) {}
    const char* service_class() const override { return "IOMobileFramebuffer"; }
    int32_t external_method(kern::iokit::ExternalMethodArgs& args) override {
        return gpu_.handle_display_method(args);
    }
private:
    GpuAccelerator& gpu_;
};

} // namespace

GpuAccelerator::GpuAccelerator(SurfaceManager& surfaces,
                               uint32_t primary_surface_id,
                               const profile::DeviceProfile& prof)
    : surfaces_(surfaces), primary_surface_id_(primary_surface_id), profile_(prof) {}

void GpuAccelerator::set_metal_submit_callback(MetalSubmitCallback cb) {
    on_metal_submit_ = std::move(cb);
}

int32_t GpuAccelerator::handle_gpu_method(kern::iokit::ExternalMethodArgs& args) {
    switch (args.selector) {
        case 0: // Create GPU context / query device info
            args.scalar_out.push_back(next_context_id());
            args.scalar_out.push_back(1); // Metal family Apple8+
            return 0;
        case 1: // Submit Metal command buffer
            ++batches_;
            if (on_metal_submit_ && !args.struct_in.empty()) {
                on_metal_submit_(args.struct_in.data(), args.struct_in.size());
            }
            return 0;
        case 10: // RGSE shared event create
            args.scalar_out.push_back(next_event_id());
            return 0;
        case 11: // RGSE shared event signal/wait
            return 0;
        default:
            return 0;
    }
}

int32_t GpuAccelerator::handle_display_method(kern::iokit::ExternalMethodArgs& args) {
    switch (args.selector) {
        case 0: // Query panel geometry
            args.scalar_out.push_back(profile_.screen_w);
            args.scalar_out.push_back(profile_.screen_h);
            args.scalar_out.push_back(profile_.display_scale);
            return 0;
        case 1: // Swap IOSurface to CAMetalLayer
        case 5: {
            uint32_t sid = args.scalar_in.empty()
                               ? primary_surface_id_
                               : static_cast<uint32_t>(args.scalar_in[0]);
            if (surfaces_.swap(sid)) {
                ++swaps_;
                return 0;
            }
            return -536870212; // kIOReturnError
        }
        default:
            return 0;
    }
}

void GpuAccelerator::bind_to_iokit(kern::iokit::IOKitRegistry& registry) {
    auto gpu_factory = [this](const kern::iokit::IOService&) {
        return std::make_shared<GpuUserClient>(*this);
    };
    registry.register_client_factory("IOAcceleratorES", gpu_factory);
    registry.register_client_factory("AGXAcceleratorG14G", gpu_factory);

    auto disp_factory = [this](const kern::iokit::IOService&) {
        return std::make_shared<DisplayUserClient>(*this);
    };
    registry.register_client_factory("IOMobileFramebuffer", disp_factory);
    registry.register_client_factory("AppleCLCD2", disp_factory);

    CINNA_LOGI("gpu_accel", "Bound IOAcceleratorES + IOMobileFramebuffer (%ux%u) to IOKit",
               profile_.screen_w, profile_.screen_h);
}

} // namespace cinna::gfx
