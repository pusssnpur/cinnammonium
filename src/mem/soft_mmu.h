#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cinna::mem {

enum Prot : uint8_t {
    PROT_NONE_G = 0,
    PROT_R      = 1 << 0,
    PROT_W      = 1 << 1,
    PROT_X      = 1 << 2,
    PROT_SHARED = 1 << 3,
};

struct PageFrame {
    uint8_t* data = nullptr;
    size_t size = 0;
    bool owned = true; // false when aliasing external host memory (e.g. IOSurface)

    PageFrame(size_t sz, uint8_t* external = nullptr)
        : size(sz), owned(external == nullptr) {
        if (owned) {
            data = new uint8_t[sz]();
        } else {
            data = external;
        }
    }
    ~PageFrame() {
        if (owned) delete[] data;
    }
    PageFrame(const PageFrame&) = delete;
    PageFrame& operator=(const PageFrame&) = delete;
};

struct PageEntry {
    std::shared_ptr<PageFrame> frame;
    uint8_t prot = PROT_NONE_G;
    bool cow = false;       // copy-on-write: break sharing on write
    bool is_code = false;   // translated by JIT; write triggers invalidation
};

// 64-bit Sparse Software MMU designed for iOS Jetsam limits.
// Avoids flat 4 GB+ virtual reservations while supporting full 64-bit Apple VA spaces
// (up to 96 GiB for iOS/iPadOS/watchOS and 192 GiB for macOS, plus 4 GiB for armv7/arm64_32).
class SoftMMU {
public:
    explicit SoftMMU(uint32_t page_size = 0x4000, uint64_t va_limit = 0x1800000000ULL);
    ~SoftMMU() = default;

    uint32_t page_size() const { return page_size_; }
    uint32_t page_shift() const { return page_shift_; }
    uint64_t page_mask() const { return static_cast<uint64_t>(page_size_) - 1; }
    uint64_t va_limit() const { return va_limit_; }

    uint64_t align_down(uint64_t va) const { return va & ~page_mask(); }
    uint64_t align_up(uint64_t va) const { return (va + page_mask()) & ~page_mask(); }

    // Map zero-filled anonymous pages.
    bool map(uint64_t va, uint64_t len, uint8_t prot);
    // Unmap [va, va+len). Returns true if any unmapped page contained JIT-translated code.
    bool unmap(uint64_t va, uint64_t len);
    // Update protection bits on mapped pages in [va, va+len).
    bool protect(uint64_t va, uint64_t len, uint8_t prot);

    // Map external host memory (e.g. IOSurface, framebuffer) shared with guest.
    bool map_shared_host(uint64_t va, void* host_ptr, uint64_t len, uint8_t prot);

    // Copy-on-write clone of entire address space (for fork()).
    // PROT_SHARED pages stay shared; private pages become COW in both parent and child.
    void fork_from(SoftMMU& parent);

    // Copy-on-write overlay of a specific range (e.g., dyld_shared_cache template).
    void cow_map_from(SoftMMU& src, uint64_t va, uint64_t len);

    // Drop all mappings (for exec()).
    void clear();

    // Find a free page-aligned range of `len` bytes starting at or above `hint`.
    uint64_t find_free(uint64_t len, uint64_t hint = 0x100000000ULL) const;
    bool is_mapped(uint64_t va) const;
    uint8_t get_prot(uint64_t va) const;

    // Checked guest memory reads/writes (handles cross-page & COW faults).
    bool read(uint64_t va, void* dst, size_t n) const;
    bool write(uint64_t va, const void* src, size_t n);

    uint8_t  r8(uint64_t va, bool* ok = nullptr) const;
    uint16_t r16(uint64_t va, bool* ok = nullptr) const;
    uint32_t r32(uint64_t va, bool* ok = nullptr) const;
    uint64_t r64(uint64_t va, bool* ok = nullptr) const;
    bool w8(uint64_t va, uint8_t v);
    bool w16(uint64_t va, uint16_t v);
    bool w32(uint64_t va, uint32_t v);
    bool w64(uint64_t va, uint64_t v);

    std::string read_cstr(uint64_t va, size_t max_len = 4096) const;

    // JIT code-page tracking (avoids halting JIT threads on data unmaps).
    void mark_code_page(uint64_t va);
    bool has_code_in_range(uint64_t va, uint64_t len) const;

    // Stats
    size_t mapped_page_count() const;

    mutable std::recursive_mutex mu;

private:
    uint64_t page_key(uint64_t va) const { return va >> page_shift_; }
    bool break_cow_locked(PageEntry& entry);

    uint32_t page_size_;
    uint32_t page_shift_;
    uint64_t va_limit_;
    std::unordered_map<uint64_t, PageEntry> pages_;
};

} // namespace cinna::mem
