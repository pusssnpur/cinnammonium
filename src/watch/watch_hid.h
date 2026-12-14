#pragma once

#include "kern/iokit.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>

namespace cinna::watch {

enum class HidEventType : uint32_t {
    Touch         = 1,
    ForceTouch    = 2,
    DigitalCrown  = 3, // Rotary scroll delta
    CrownButton   = 4,
    SideButton    = 5,
    ActionButton  = 6, // Apple Watch Ultra
    WristDetect   = 7,
};

enum class TouchPhase : uint8_t {
    Began = 0,
    Moved = 1,
    Ended = 2,
    Cancelled = 3,
};

struct WatchHidEvent {
    HidEventType type = HidEventType::Touch;
    uint64_t timestamp_ns = 0;
    float x = 0.0f;            // Normalized [0..1] for touch
    float y = 0.0f;
    float pressure = 0.0f;     // Force Touch pressure [0..1]
    float crown_delta = 0.0f;  // Degrees / detents for Digital Crown scroll
    bool pressed = false;      // Button / wrist state
    TouchPhase phase = TouchPhase::Began;
};

using HapticCallback = std::function<void(uint32_t haptic_pattern, float intensity)>;

// Virtualized Apple Watch HID & sensor hub (from iDroid HID architecture).
// Translates iPhone touch/gesture/UI controls into watchOS IOHIDEventService & WristDetect events
// and routes Taptic Engine pulses back to the iPhone's CoreHaptics / UIImpactFeedbackGenerator.
class WatchHidHub {
public:
    WatchHidHub();

    void push_touch(float norm_x, float norm_y, float pressure, TouchPhase phase);
    void push_crown_scroll(float delta_detents);
    void push_crown_button(bool pressed);
    void push_side_button(bool pressed);
    void push_action_button(bool pressed);

    // Wrist detection spoof: defaults to ON-WRIST so watchOS does not lock Carousel.
    void set_on_wrist(bool on_wrist);
    bool is_on_wrist() const { return on_wrist_.load(std::memory_order_acquire); }

    // Taptic Engine feedback hook (guest -> host iPhone haptics)
    void set_haptic_callback(HapticCallback cb);
    void trigger_taptic(uint32_t pattern, float intensity = 1.0f);

    // Dequeue next HID event for guest IOHIDEventService / Carousel
    bool poll_event(WatchHidEvent& out);
    size_t pending_count() const;

    // Register IOKit UserClient factories for Digital Crown & Taptic Engine
    void bind_to_iokit(kern::iokit::IOKitRegistry& registry);

private:
    void enqueue(WatchHidEvent ev);

    mutable std::mutex mu_;
    std::deque<WatchHidEvent> queue_;
    std::atomic<bool> on_wrist_{true};
    HapticCallback on_haptic_;
};

} // namespace cinna::watch
