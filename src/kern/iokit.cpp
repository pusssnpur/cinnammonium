#include "kern/iokit.h"
#include "common/log.h"

namespace cinna::kern::iokit {

bool IOService::conforms_to(const std::string& cls) const {
    if (class_name == cls || name == cls) return true;
    for (const auto& s : super_classes) {
        if (s == cls) return true;
    }
    return false;
}

uint64_t IOKitRegistry::register_service(IOService svc) {
    std::lock_guard<std::mutex> lk(mu_);
    svc.entry_id = next_id_++;
    uint64_t id = svc.entry_id;
    services_.push_back(std::make_shared<IOService>(std::move(svc)));
    return id;
}

std::shared_ptr<IOService> IOKitRegistry::find_matching(const std::string& class_name) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& s : services_) {
        if (s->conforms_to(class_name)) return s;
    }
    return nullptr;
}

std::vector<std::shared_ptr<IOService>> IOKitRegistry::find_all_matching(const std::string& class_name) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::shared_ptr<IOService>> out;
    for (const auto& s : services_) {
        if (s->conforms_to(class_name)) out.push_back(s);
    }
    return out;
}

std::shared_ptr<IOService> IOKitRegistry::find_by_id(uint64_t entry_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& s : services_) {
        if (s->entry_id == entry_id) return s;
    }
    return nullptr;
}

void IOKitRegistry::register_client_factory(const std::string& class_name, ClientFactory factory) {
    std::lock_guard<std::mutex> lk(mu_);
    factories_[class_name] = std::move(factory);
}

std::shared_ptr<UserClient> IOKitRegistry::open_user_client(const std::string& class_name) {
    auto svc = find_matching(class_name);
    if (!svc) return nullptr;
    std::lock_guard<std::mutex> lk(mu_);
    auto it = factories_.find(svc->class_name);
    if (it != factories_.end()) return it->second(*svc);
    auto it2 = factories_.find(class_name);
    if (it2 != factories_.end()) return it2->second(*svc);
    return nullptr;
}

size_t IOKitRegistry::service_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return services_.size();
}

void IOKitRegistry::populate_for_profile(const profile::DeviceProfile& prof) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        services_.clear();
    }

    // 1. Platform Expert Device
    IOService platform;
    platform.name = prof.hw_model;
    platform.class_name = "IOPlatformExpertDevice";
    platform.super_classes = {"IOService", "IORegistryEntry"};
    platform.properties["model"] = prof.hw_machine;
    platform.properties["compatible"] = prof.hw_model;
    platform.properties["platform-name"] = prof.target_type;
    platform.properties["IOPlatformUUID"] = std::string("C1AA0001-0000-4000-8000-C1AA00000001");
    register_service(std::move(platform));

    // 2. IOSurfaceRoot (shared across all Apple OSes)
    IOService surface;
    surface.name = "IOSurfaceRoot";
    surface.class_name = "IOSurfaceRoot";
    surface.super_classes = {"IOService"};
    register_service(std::move(surface));

    // 3. Display Controller (AppleCLCD / IOMobileFramebuffer)
    IOService display;
    display.name = "disp0";
    display.class_name = "AppleCLCD2";
    display.super_classes = {"IOMobileFramebuffer", "AppleCLCD", "IOService"};
    display.properties["width"] = static_cast<uint64_t>(prof.screen_w);
    display.properties["height"] = static_cast<uint64_t>(prof.screen_h);
    display.properties["display-scale"] = static_cast<uint64_t>(prof.display_scale);
    display.properties["dot-pitch"] = static_cast<uint64_t>(prof.ppi);
    register_service(std::move(display));

    // 4. Metal GPU Accelerator (IOAcceleratorES / AGXAccelerator)
    if (prof.supports_metal) {
        IOService gpu;
        gpu.name = "sgx";
        gpu.class_name = "AGXAcceleratorG14G";
        gpu.super_classes = {"IOAcceleratorES", "IOAccelerator", "IOService"};
        gpu.properties["MetalPluginName"] = std::string("CinnammoniumMetalBridge");
        gpu.properties["IOGLBundleName"] = std::string("CinnammoniumMetalBridge");
        register_service(std::move(gpu));
    }

    // 5. HID Event Service (Touch, Buttons, Pointer)
    IOService hid;
    hid.name = "AppleMultitouchDevice";
    hid.class_name = "IOHIDEventService";
    hid.super_classes = {"IOService"};
    hid.properties["PrimaryUsagePage"] = static_cast<uint64_t>(0x0D); // Digitizer
    register_service(std::move(hid));

    // 6. watchOS-specific hardware: Digital Crown & Taptic Engine
    if (prof.has_digital_crown) {
        IOService crown;
        crown.name = "AppleDigitalCrown";
        crown.class_name = "AppleOpticalEncoderHIDService";
        crown.super_classes = {"IOHIDEventService", "IOService"};
        crown.properties["PrimaryUsagePage"] = static_cast<uint64_t>(0x01);
        crown.properties["PrimaryUsage"] = static_cast<uint64_t>(0x38); // Wheel/Crown
        register_service(std::move(crown));

        IOService taptic;
        taptic.name = "AppleTapticEngine";
        taptic.class_name = "AppleHapticsActuator";
        taptic.super_classes = {"IOService"};
        register_service(std::move(taptic));
    }

    // 7. macOS-specific hardware (AppleSMC, IOHIDSystem, IODisplayWrangler, APFS)
    if (prof.os_family == OsFamily::macOS) {
        IOService smc;
        smc.name = "AppleSMC";
        smc.class_name = "AppleSMC";
        smc.super_classes = {"IOService"};
        register_service(std::move(smc));

        IOService hid_sys;
        hid_sys.name = "IOHIDSystem";
        hid_sys.class_name = "IOHIDSystem";
        hid_sys.super_classes = {"IOService"};
        register_service(std::move(hid_sys));

        IOService wrangler;
        wrangler.name = "IODisplayWrangler";
        wrangler.class_name = "IODisplayWrangler";
        wrangler.super_classes = {"IOService"};
        register_service(std::move(wrangler));

        IOService apfs;
        apfs.name = "AppleAPFSContainer";
        apfs.class_name = "AppleAPFSContainer";
        apfs.super_classes = {"IOService"};
        register_service(std::move(apfs));
    }

    // 8. Audio & Power Source
    IOService audio;
    audio.name = "audio-codec";
    audio.class_name = "IOAudio2Device";
    audio.super_classes = {"IOService"};
    audio.properties["DeviceUID"] = std::string("Speaker");
    register_service(std::move(audio));

    IOService battery;
    battery.name = "charger";
    battery.class_name = "IOPMPowerSource";
    battery.super_classes = {"IOService"};
    battery.properties["CurrentCapacity"] = static_cast<uint64_t>(100);
    battery.properties["MaxCapacity"] = static_cast<uint64_t>(100);
    battery.properties["IsCharging"] = true;
    register_service(std::move(battery));

    CINNA_LOGI("iokit", "Populated %zu IOKit services for %s (%s)",
               service_count(), os_family_name(prof.os_family), prof.hw_machine.c_str());
}

} // namespace cinna::kern::iokit
