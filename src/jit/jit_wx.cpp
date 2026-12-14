#include "jit/jit_wx.h"
#include "common/log.h"

#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/vm_map.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ucontext.h>
#endif

namespace cinna::jit {

#if defined(__APPLE__) && TARGET_OS_IPHONE && defined(__aarch64__)
extern "C" void* cinna_ios_break_get_jit_mapping(void* addr, size_t size);

static void ios_jit_sigtrap_handler(int /*sig*/, siginfo_t* /*info*/, void* uap) {
    ucontext_t* uc = static_cast<ucontext_t*>(uap);
    if (!uc || !uc->uc_mcontext) return;
    uint64_t pc = uc->uc_mcontext->__ss.__pc;
    uint32_t insn = 0;
    if (pc) {
        std::memcpy(&insn, reinterpret_cast<const void*>(pc), sizeof(insn));
    }
    // `brk #0xf00d` = 0xD43E01A0
    if (insn == 0xD43E01A0u) {
        uc->uc_mcontext->__ss.__x[0] = 0;
        uc->uc_mcontext->__ss.__pc = pc + 4;
    }
}
#endif

uint8_t* JitRegion::alloc_rw(size_t bytes, size_t align) {
    if (!valid()) return nullptr;
    size_t aligned = (cursor + align - 1) & ~(align - 1);
    if (aligned + bytes > size) return nullptr;
    uint8_t* ptr = rw_base + aligned;
    cursor = aligned + bytes;
    return ptr;
}

void JitWxManager::install_ios_trap_handler() {
#if defined(__APPLE__) && TARGET_OS_IPHONE && defined(__aarch64__)
    static bool installed = false;
    if (installed) return;
    installed = true;
    struct sigaction sa {};
    sa.sa_sigaction = ios_jit_sigtrap_handler;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTRAP, &sa, nullptr);
    CINNA_LOGI("jit_wx", "iOS BreakpointJIT SIGTRAP handler armed");
#endif
}

JitRegion JitWxManager::allocate(size_t bytes, WxMode preferred) {
    JitRegion r;
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const size_t aligned_bytes = (bytes + page - 1) & ~(page - 1);

#if defined(__APPLE__) && TARGET_OS_IPHONE && defined(__aarch64__)
    if (preferred == WxMode::DualMap) {
        // iOS 26+ TXM BreakpointJIT: debugger allocates RX region, we vm_remap an RW alias.
        void* rx = cinna_ios_break_get_jit_mapping(nullptr, aligned_bytes);
        if (rx) {
            vm_address_t rw = 0;
            vm_prot_t cur_prot = VM_PROT_READ | VM_PROT_WRITE;
            vm_prot_t max_prot = VM_PROT_READ | VM_PROT_WRITE;
            kern_return_t kr = vm_remap(
                mach_task_self(), &rw, aligned_bytes, 0,
                VM_FLAGS_ANYWHERE, mach_task_self(),
                reinterpret_cast<vm_address_t>(rx), FALSE,
                &cur_prot, &max_prot, VM_INHERIT_NONE);
            if (kr == KERN_SUCCESS) {
                vm_protect(mach_task_self(), rw, aligned_bytes, FALSE, VM_PROT_READ | VM_PROT_WRITE);
                r.rx_base = static_cast<uint8_t*>(rx);
                r.rw_base = reinterpret_cast<uint8_t*>(rw);
                r.size = aligned_bytes;
                r.mode = WxMode::DualMap;
                CINNA_LOGI("jit_wx", "Allocated iOS DualMap JIT region: %zu MB (rx=%p rw=%p)",
                           aligned_bytes >> 20, r.rx_base, r.rw_base);
                return r;
            }
        }
    }
    // Fallback to MAP_JIT (TrollStore / jailbreak / older iOS)
    void* mem = mmap(nullptr, aligned_bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    if (mem != MAP_FAILED) {
        r.rw_base = static_cast<uint8_t*>(mem);
        r.rx_base = static_cast<uint8_t*>(mem);
        r.size = aligned_bytes;
        r.mode = WxMode::MapJit;
        return r;
    }
#elif defined(__APPLE__)
    (void)preferred;
    void* mem = mmap(nullptr, aligned_bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
    if (mem != MAP_FAILED) {
        r.rw_base = static_cast<uint8_t*>(mem);
        r.rx_base = static_cast<uint8_t*>(mem);
        r.size = aligned_bytes;
        r.mode = WxMode::MapJit;
        return r;
    }
#else
    (void)preferred;
    void* mem = mmap(nullptr, aligned_bytes, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem != MAP_FAILED) {
        r.rw_base = static_cast<uint8_t*>(mem);
        r.rx_base = static_cast<uint8_t*>(mem);
        r.size = aligned_bytes;
        r.mode = WxMode::Rwx;
        return r;
    }
#endif
    CINNA_LOGE("jit_wx", "Failed to allocate %zu-byte JIT region", aligned_bytes);
    return r;
}

void JitWxManager::release(JitRegion& region) {
    if (!region.valid()) return;
    if (region.mode == WxMode::DualMap && region.rw_base != region.rx_base) {
        munmap(region.rw_base, region.size);
        munmap(region.rx_base, region.size);
    } else {
        munmap(region.rx_base, region.size);
    }
    region = JitRegion{};
}

void JitWxManager::write_begin(JitRegion& region, void* addr, size_t len) {
    if (region.mode == WxMode::MapJit) {
#if defined(__APPLE__) && !TARGET_OS_IPHONE && defined(__aarch64__)
        pthread_jit_write_protect_np(0);
#endif
    } else if (region.mode == WxMode::Flip) {
        mprotect(addr, len, PROT_READ | PROT_WRITE);
    }
}

void JitWxManager::write_end(JitRegion& region, void* addr, size_t len) {
    if (region.mode == WxMode::MapJit) {
#if defined(__APPLE__) && !TARGET_OS_IPHONE && defined(__aarch64__)
        pthread_jit_write_protect_np(1);
#endif
    } else if (region.mode == WxMode::Flip) {
        mprotect(addr, len, PROT_READ | PROT_EXEC);
    }
    flush_icache(region.to_rx(static_cast<uint8_t*>(addr)), len);
}

void JitWxManager::flush_icache(void* rx_addr, size_t len) {
#if defined(__APPLE__)
    sys_icache_invalidate(rx_addr, len);
#else
    __builtin___clear_cache(static_cast<char*>(rx_addr), static_cast<char*>(rx_addr) + len);
#endif
}

} // namespace cinna::jit
