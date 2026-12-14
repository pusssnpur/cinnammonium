#pragma once

#include "gfx/surface.h"
#include <cstdint>

namespace cinna::gfx {

// Direct Host Metal bridge for iOS/macOS hosts.
// Presents guest IOSurfaces and replays serialized Metal command buffers (combining
// Henge's pvg_metal.m for macOS PVG and iDroid's IOAcceleratorES for iOS/iPadOS/watchOS).
class MetalBridge {
public:
    MetalBridge();
    ~MetalBridge();

    // Attach a CAMetalLayer* (passed as void* so C++ headers stay pure C++).
    bool attach_layer(void* ca_metal_layer);
    void present_surface(const Surface& surface);

    // Replay serialized Metal command stream (PVG / IOAcceleratorES).
    bool submit_metal_command_stream(const uint8_t* data, size_t len);

private:
    void* impl_ = nullptr;
};

} // namespace cinna::gfx
