#include "gfx/surface.h"
#include "common/log.h"

namespace cinna::gfx {

std::shared_ptr<Surface> SurfaceManager::create_surface(uint32_t width, uint32_t height, uint32_t pixel_format) {
    auto s = std::make_shared<Surface>();
    s->width = width;
    s->height = height;
    s->bytes_per_row = width * 4;
    s->pixel_format = pixel_format;
    s->pixels.resize(static_cast<size_t>(s->bytes_per_row) * height, 0);

    std::lock_guard<std::mutex> lk(mu_);
    s->id = next_id_++;
    surfaces_[s->id] = s;
    return s;
}

std::shared_ptr<Surface> SurfaceManager::lookup(uint32_t surface_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = surfaces_.find(surface_id);
    return it == surfaces_.end() ? nullptr : it->second;
}

bool SurfaceManager::destroy(uint32_t surface_id) {
    std::lock_guard<std::mutex> lk(mu_);
    return surfaces_.erase(surface_id) > 0;
}

uint64_t SurfaceManager::map_into_guest(uint32_t surface_id, mem::SoftMMU& mmu, uint64_t hint) {
    auto s = lookup(surface_id);
    if (!s || s->pixels.empty()) return 0;

    uint64_t aligned_len = mmu.align_up(s->pixels.size());
    if (s->pixels.size() < aligned_len) {
        s->pixels.resize(static_cast<size_t>(aligned_len), 0);
    }
    uint64_t va = mmu.find_free(aligned_len, hint);
    if (!va) return 0;
    if (!mmu.map_shared_host(va, s->pixels.data(), aligned_len, mem::PROT_R | mem::PROT_W)) {
        return 0;
    }
    return va;
}

bool SurfaceManager::swap(uint32_t surface_id) {
    std::shared_ptr<Surface> s;
    FrameCallback cb;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = surfaces_.find(surface_id);
        if (it == surfaces_.end()) return false;
        s = it->second;
        cb = on_frame_;
    }
    if (cb) cb(*s);
    return true;
}

void SurfaceManager::set_frame_callback(FrameCallback cb) {
    std::lock_guard<std::mutex> lk(mu_);
    on_frame_ = std::move(cb);
}

} // namespace cinna::gfx
