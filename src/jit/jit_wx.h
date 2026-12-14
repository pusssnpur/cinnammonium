#pragma once

#include <cstddef>
#include <cstdint>

namespace cinna::jit {

// Unified W^X JIT code region mode across iOS 16–27+, macOS, and Linux.
// Combines Henge's split-W^X BreakpointJIT (`dual`) and Purplish's `flip`/`mapjit`.
enum class WxMode : uint8_t {
    DualMap = 0,  // iOS 26+ TXM & pre-A15: RX view + vm_remap RW alias (StikDebug / JITHelper)
    Flip    = 1,  // iOS A15+ pre-26: single mapping flipped RW/RX via mprotect (CS_DEBUGGED)
    MapJit  = 2,  // macOS & older iOS: MAP_JIT + pthread_jit_write_protect_np / APRR
    Rwx     = 3,  // Linux / dev testing: PROT_READ|PROT_WRITE|PROT_EXEC
};

struct JitRegion {
    uint8_t* rw_base = nullptr;  // Writable pointer (emit machine code here)
    uint8_t* rx_base = nullptr;  // Executable pointer (branch/call here)
    size_t   size    = 0;
    size_t   cursor  = 0;
    WxMode   mode    = WxMode::Rwx;

    bool valid() const { return rw_base != nullptr && rx_base != nullptr && size > 0; }
    ptrdiff_t rw_to_rx_diff() const { return rx_base - rw_base; }

    // Bump-allocate aligned space in the JIT buffer.
    uint8_t* alloc_rw(size_t bytes, size_t align = 16);
    uint8_t* to_rx(uint8_t* rw_ptr) const { return rw_ptr + rw_to_rx_diff(); }
    void reset() { cursor = 0; }
};

class JitWxManager {
public:
    // Install SIGTRAP handler on iOS so an unserviced BreakpointJIT (`brk #0xf00d`)
    // degrades cleanly to nullptr instead of crashing the app.
    static void install_ios_trap_handler();

    // Allocate a JIT code buffer using the best supported W^X mode for the current host.
    static JitRegion allocate(size_t bytes, WxMode preferred = WxMode::DualMap);
    static void release(JitRegion& region);

    // Scoped write-enable / icache flush helpers around code emission.
    static void write_begin(JitRegion& region, void* addr, size_t len);
    static void write_end(JitRegion& region, void* addr, size_t len);
    static void flush_icache(void* rx_addr, size_t len);
};

} // namespace cinna::jit
