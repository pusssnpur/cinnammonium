#include "mem/soft_mmu.h"
#include <algorithm>

namespace cinna::mem {

SoftMMU::SoftMMU(uint32_t page_size, uint64_t va_limit)
    : page_size_(page_size), page_shift_(0), va_limit_(va_limit) {
    uint32_t ps = page_size_;
    while (ps > 1) {
        ps >>= 1;
        ++page_shift_;
    }
}

bool SoftMMU::map(uint64_t va, uint64_t len, uint8_t prot) {
    if (len == 0) return true;
    uint64_t start = align_down(va);
    uint64_t end = align_up(va + len);
    if (end > va_limit_ || end < start) return false;

    std::lock_guard<std::recursive_mutex> lk(mu);
    for (uint64_t a = start; a < end; a += page_size_) {
        PageEntry e;
        e.frame = std::make_shared<PageFrame>(page_size_);
        e.prot = prot;
        e.cow = false;
        e.is_code = false;
        pages_[page_key(a)] = std::move(e);
    }
    return true;
}

bool SoftMMU::unmap(uint64_t va, uint64_t len) {
    if (len == 0) return false;
    uint64_t start = align_down(va);
    uint64_t end = align_up(va + len);
    bool touched_code = false;

    std::lock_guard<std::recursive_mutex> lk(mu);
    for (uint64_t a = start; a < end; a += page_size_) {
        auto it = pages_.find(page_key(a));
        if (it != pages_.end()) {
            if (it->second.is_code) touched_code = true;
            pages_.erase(it);
        }
    }
    return touched_code;
}

bool SoftMMU::protect(uint64_t va, uint64_t len, uint8_t prot) {
    if (len == 0) return true;
    uint64_t start = align_down(va);
    uint64_t end = align_up(va + len);

    std::lock_guard<std::recursive_mutex> lk(mu);
    for (uint64_t a = start; a < end; a += page_size_) {
        auto it = pages_.find(page_key(a));
        if (it != pages_.end()) {
            uint8_t shared_bit = it->second.prot & PROT_SHARED;
            it->second.prot = static_cast<uint8_t>((prot & ~PROT_SHARED) | shared_bit);
        }
    }
    return true;
}

bool SoftMMU::map_shared_host(uint64_t va, void* host_ptr, uint64_t len, uint8_t prot) {
    if (!host_ptr || len == 0) return false;
    uint64_t start = align_down(va);
    uint64_t end = align_up(va + len);
    if (end > va_limit_ || end < start) return false;

    auto* base = static_cast<uint8_t*>(host_ptr);
    std::lock_guard<std::recursive_mutex> lk(mu);
    for (uint64_t off = 0; start + off < end; off += page_size_) {
        PageEntry e;
        e.frame = std::make_shared<PageFrame>(page_size_, base + off);
        e.prot = static_cast<uint8_t>(prot | PROT_SHARED);
        e.cow = false;
        e.is_code = false;
        pages_[page_key(start + off)] = std::move(e);
    }
    return true;
}

void SoftMMU::fork_from(SoftMMU& parent) {
    std::scoped_lock lk(mu, parent.mu);
    pages_.clear();
    page_size_ = parent.page_size_;
    page_shift_ = parent.page_shift_;
    va_limit_ = parent.va_limit_;

    for (auto& [key, pentry] : parent.pages_) {
        PageEntry child = pentry;
        if (!(pentry.prot & PROT_SHARED)) {
            pentry.cow = true;
            child.cow = true;
        }
        pages_[key] = std::move(child);
    }
}

void SoftMMU::cow_map_from(SoftMMU& src, uint64_t va, uint64_t len) {
    if (len == 0) return;
    uint64_t start = align_down(va);
    uint64_t end = align_up(va + len);

    std::scoped_lock lk(mu, src.mu);
    for (uint64_t a = start; a < end; a += page_size_) {
        auto it = src.pages_.find(page_key(a));
        if (it == src.pages_.end()) continue;
        PageEntry copy = it->second;
        if (!(copy.prot & PROT_SHARED)) {
            it->second.cow = true;
            copy.cow = true;
        }
        pages_[page_key(a)] = std::move(copy);
    }
}

void SoftMMU::clear() {
    std::lock_guard<std::recursive_mutex> lk(mu);
    pages_.clear();
}

uint64_t SoftMMU::find_free(uint64_t len, uint64_t hint) const {
    if (len == 0) return 0;
    uint64_t aligned_len = align_up(len);
    uint64_t cur = align_up(std::max<uint64_t>(hint, page_size_));

    std::lock_guard<std::recursive_mutex> lk(mu);
    while (cur + aligned_len <= va_limit_ && cur + aligned_len > cur) {
        bool clash = false;
        for (uint64_t off = 0; off < aligned_len; off += page_size_) {
            if (pages_.find(page_key(cur + off)) != pages_.end()) {
                cur = cur + off + page_size_;
                clash = true;
                break;
            }
        }
        if (!clash) return cur;
    }
    return 0;
}

bool SoftMMU::is_mapped(uint64_t va) const {
    std::lock_guard<std::recursive_mutex> lk(mu);
    return pages_.find(page_key(va)) != pages_.end();
}

uint8_t SoftMMU::get_prot(uint64_t va) const {
    std::lock_guard<std::recursive_mutex> lk(mu);
    auto it = pages_.find(page_key(va));
    return it == pages_.end() ? static_cast<uint8_t>(PROT_NONE_G) : it->second.prot;
}

bool SoftMMU::break_cow_locked(PageEntry& entry) {
    if (!entry.cow) return true;
    if (entry.frame.use_count() > 1) {
        auto fresh = std::make_shared<PageFrame>(page_size_);
        std::memcpy(fresh->data, entry.frame->data, page_size_);
        entry.frame = std::move(fresh);
    }
    entry.cow = false;
    return true;
}

bool SoftMMU::read(uint64_t va, void* dst, size_t n) const {
    if (n == 0) return true;
    auto* out = static_cast<uint8_t*>(dst);
    std::lock_guard<std::recursive_mutex> lk(mu);

    size_t done = 0;
    while (done < n) {
        uint64_t cur = va + done;
        auto it = pages_.find(page_key(cur));
        if (it == pages_.end() || !it->second.frame) return false;
        size_t off = static_cast<size_t>(cur & page_mask());
        size_t chunk = std::min<size_t>(n - done, page_size_ - off);
        std::memcpy(out + done, it->second.frame->data + off, chunk);
        done += chunk;
    }
    return true;
}

bool SoftMMU::write(uint64_t va, const void* src, size_t n) {
    if (n == 0) return true;
    const auto* in = static_cast<const uint8_t*>(src);
    std::lock_guard<std::recursive_mutex> lk(mu);

    size_t done = 0;
    while (done < n) {
        uint64_t cur = va + done;
        auto it = pages_.find(page_key(cur));
        if (it == pages_.end() || !it->second.frame) return false;
        break_cow_locked(it->second);
        size_t off = static_cast<size_t>(cur & page_mask());
        size_t chunk = std::min<size_t>(n - done, page_size_ - off);
        std::memcpy(it->second.frame->data + off, in + done, chunk);
        done += chunk;
    }
    return true;
}

uint8_t SoftMMU::r8(uint64_t va, bool* ok) const {
    uint8_t v = 0;
    bool r = read(va, &v, 1);
    if (ok) *ok = r;
    return v;
}

uint16_t SoftMMU::r16(uint64_t va, bool* ok) const {
    uint16_t v = 0;
    bool r = read(va, &v, 2);
    if (ok) *ok = r;
    return v;
}

uint32_t SoftMMU::r32(uint64_t va, bool* ok) const {
    uint32_t v = 0;
    bool r = read(va, &v, 4);
    if (ok) *ok = r;
    return v;
}

uint64_t SoftMMU::r64(uint64_t va, bool* ok) const {
    uint64_t v = 0;
    bool r = read(va, &v, 8);
    if (ok) *ok = r;
    return v;
}

bool SoftMMU::w8(uint64_t va, uint8_t v)   { return write(va, &v, 1); }
bool SoftMMU::w16(uint64_t va, uint16_t v) { return write(va, &v, 2); }
bool SoftMMU::w32(uint64_t va, uint32_t v) { return write(va, &v, 4); }
bool SoftMMU::w64(uint64_t va, uint64_t v) { return write(va, &v, 8); }

std::string SoftMMU::read_cstr(uint64_t va, size_t max_len) const {
    std::string out;
    out.reserve(64);
    for (size_t i = 0; i < max_len; ++i) {
        bool ok = false;
        char c = static_cast<char>(r8(va + i, &ok));
        if (!ok || c == '\0') break;
        out.push_back(c);
    }
    return out;
}

void SoftMMU::mark_code_page(uint64_t va) {
    std::lock_guard<std::recursive_mutex> lk(mu);
    auto it = pages_.find(page_key(va));
    if (it != pages_.end()) {
        it->second.is_code = true;
    }
}

bool SoftMMU::has_code_in_range(uint64_t va, uint64_t len) const {
    if (len == 0) return false;
    uint64_t start = align_down(va);
    uint64_t end = align_up(va + len);
    std::lock_guard<std::recursive_mutex> lk(mu);
    for (uint64_t a = start; a < end; a += page_size_) {
        auto it = pages_.find(page_key(a));
        if (it != pages_.end() && it->second.is_code) return true;
    }
    return false;
}

size_t SoftMMU::mapped_page_count() const {
    std::lock_guard<std::recursive_mutex> lk(mu);
    return pages_.size();
}

} // namespace cinna::mem
