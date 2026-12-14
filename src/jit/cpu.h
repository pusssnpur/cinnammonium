#pragma once

#include "common/types.h"
#include "mem/soft_mmu.h"

#include <atomic>
#include <cstdint>
#include <functional>

namespace cinna::jit {

struct CpuContext {
    GuestArch arch = GuestArch::ARM64e;

    // AArch64 state (used for arm64, arm64e, arm64_32)
    uint64_t x[31] = {};   // x0..x30 (x29=fp, x30=lr)
    uint64_t sp = 0;
    uint64_t pc = 0;
    uint32_t nzcv = 0;     // bits 31:28 = N,Z,C,V
    uint64_t tpidrro_el0 = 0;
    uint64_t tpidr_el0 = 0;

    // AArch32 state (used for armv7, armv7k)
    uint32_t r[16] = {};   // r0..r12, r13=sp, r14=lr, r15=pc
    uint32_t cpsr = 0x10;
    uint32_t tls32 = 0;
};

class Cpu {
public:
    virtual ~Cpu() = default;

    virtual GuestArch arch() const = 0;
    virtual void run() = 0;
    virtual void halt() = 0;
    virtual void resume() = 0;

    virtual void save(CpuContext& ctx) const = 0;
    virtual void load(const CpuContext& ctx) = 0;

    // Register accessors (64-bit: 0..30 = x0..x30, 31 = sp, 32 = pc)
    virtual uint64_t get_reg(int idx) const = 0;
    virtual void set_reg(int idx, uint64_t val) = 0;
    virtual void set_carry(bool c) = 0;
    virtual uint64_t get_tls() const = 0;
    virtual void set_tls(uint64_t val) = 0;

    // Invalidate JIT-translated blocks covering [va, va+len)
    virtual void invalidate(uint64_t va, uint64_t len) = 0;
    virtual void clear_cache() = 0;

    // Callbacks wired by the usermode XNU Kernel
    std::function<void(uint32_t imm)> on_svc;
    std::function<void(uint64_t pc, uint64_t fault_addr, const char* reason)> on_fault;

    uint64_t insn_count = 0;
    uint64_t svc_count = 0;
};

} // namespace cinna::jit
