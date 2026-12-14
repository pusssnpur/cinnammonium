#include "watch/watch_hid.h"
#include "common/log.h"

#include <chrono>

namespace cinna::watch {

namespace {

uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
}

class TapticUserClient final : public kern::iokit::UserClient {
public:
    explicit TapticUserClient(WatchHidHub& hub) : hub_(hub) {}
    const char* service_class() const override { return "AppleHapticsActuator"; }
    int32_t external_method(kern::iokit::ExternalMethodArgs& args) override {
        uint32_t pattern = args.scalar_in.empty() ? args.selector
                                                  : static_cast<uint32_t>(args.scalar_in[0]);
        hub_.trigger_taptic(pattern, 1.0f);
        return 0;
    }
private:
    WatchHidHub& hub_;
};

class CrownUserClient final : public kern::iokit::UserClient {
public:
    explicit CrownUserClient(WatchHidHub& hub) : hub_(hub) {}
    const char* service_class() const override { return "AppleOpticalEncoderHIDService"; }
    int32_t external_method(kern::iokit::ExternalMethodArgs& args) override {
        // Selector 0: query wrist & pending crown event count
        args.scalar_out.push_back(hub_.is_on_wrist() ? 1ULL : 0ULL);
        args.scalar_out.push_back(static_cast<uint64_t>(hub_.pending_count()));
        return 0;
    }
private:
    WatchHidHub& hub_;
};

} // namespace

WatchHidHub::WatchHidHub() = default;

void WatchHidHub::enqueue(WatchHidEvent ev) {
    ev.timestamp_ns = now_ns();
    std::lock_guard<std::mutex> lk(mu_);
    constexpr size_t kMaxQueue = 256;
    if (queue_.size() >= kMaxQueue) queue_.pop_front();
    queue_.push_back(ev);
}

void WatchHidHub::push_touch(float norm_x, float norm_y, float pressure, TouchPhase phase) {
    WatchHidEvent ev;
    ev.type = (pressure > 0.75f) ? HidEventType::ForceTouch : HidEventType::Touch;
    ev.x = norm_x;
    ev.y = norm_y;
    ev.pressure = pressure;
    ev.phase = phase;
    enqueue(ev);
}

void WatchHidHub::push_crown_scroll(float delta_detents) {
    WatchHidEvent ev;
    ev.type = HidEventType::DigitalCrown;
    ev.crown_delta = delta_detents;
    enqueue(ev);
}

void WatchHidHub::push_crown_button(bool pressed) {
    WatchHidEvent ev;
    ev.type = HidEventType::CrownButton;
    ev.pressed = pressed;
    enqueue(ev);
}

void WatchHidHub::push_side_button(bool pressed) {
    WatchHidEvent ev;
    ev.type = HidEventType::SideButton;
    ev.pressed = pressed;
    enqueue(ev);
}

void WatchHidHub::push_action_button(bool pressed) {
    WatchHidEvent ev;
    ev.type = HidEventType::ActionButton;
    ev.pressed = pressed;
    enqueue(ev);
}

void WatchHidHub::set_on_wrist(bool on_wrist) {
    on_wrist_.store(on_wrist, std::memory_order_release);
    WatchHidEvent ev;
    ev.type = HidEventType::WristDetect;
    ev.pressed = on_wrist;
    enqueue(ev);
}

void WatchHidHub::set_haptic_callback(HapticCallback cb) {
    std::lock_guard<std::mutex> lk(mu_);
    on_haptic_ = std::move(cb);
}

void WatchHidHub::trigger_taptic(uint32_t pattern, float intensity) {
    HapticCallback cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cb = on_haptic_;
    }
    if (cb) cb(pattern, intensity);
}

bool WatchHidHub::poll_event(WatchHidEvent& out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (queue_.empty()) return false;
    out = queue_.front();
    queue_.pop_front();
    return true;
}

size_t WatchHidHub::pending_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return queue_.size();
}

void WatchHidHub::bind_to_iokit(kern::iokit::IOKitRegistry& registry) {
    registry.register_client_factory(
        "AppleHapticsActuator",
        [this](const kern::iokit::IOService&) {
            return std::make_shared<TapticUserClient>(*this);
        });
    registry.register_client_factory(
        "AppleOpticalEncoderHIDService",
        [this](const kern::iokit::IOService&) {
            return std::make_shared<CrownUserClient>(*this);
        });
    CINNA_LOGI("watch_hid", "Bound Digital Crown, Wrist Detection (on_wrist=%d), and Taptic Engine to IOKit",
               is_on_wrist() ? 1 : 0);
}

} // namespace cinna::watch
