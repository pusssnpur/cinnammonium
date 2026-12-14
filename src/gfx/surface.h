#pragma once

#include "mem/soft_mmu.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace cinna::gfx {

struct Surface {
    uint32_t id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytes_per_row = 0;
    uint32_t pixel_format = 0x42475241; // 'BGRA'
    std::vector<uint8_t> pixels;
};

using FrameCallback = std::function<void(const Surface&)>;

// Shared IOSurface + IOMobileFramebuffer compositor (supports watchOS, iOS, iPadOS, macOS).
class SurfaceManager {
public:
    std::shared_ptr<Surface> create_surface(uint32_t width, uint32_t height, uint32_t pixel_format = 0x42475241);
    std::shared_ptr<Surface> lookup(uint32_t surface_id) const;
    bool destroy(uint32_t surface_id);

    // Map a surface's backing store into a guest task's SoftMMU (zero-copy shared memory).
    uint64_t map_into_guest(uint32_t surface_id, mem::SoftMMU& mmu, uint64_t hint = 0x140000000ULL);

    // Swap a surface to the active host display (iOS CAMetalLayer / macOS / test callback).
    bool swap(uint32_t surface_id);
    void set_frame_callback(FrameCallback cb);

private:
    mutable std::mutex mu_;
    uint32_t next_id_ = 1;
    std::unordered_map<uint32_t, std::shared_ptr<Surface>> surfaces_;
    FrameCallback on_frame_;
};

} // namespace cinna::gfx
