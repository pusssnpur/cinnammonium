#pragma once

#include "jit/cpu.h"
#include "jit/jit_wx.h"

#include <atomic>
#include <unordered_map>
#include <vector>

namespace cinna::jit {

// AArch32 JIT backend (armv7 / armv7s for legacy iOS, armv7k for 32-bit watchOS).
// Bridges to Dynarmic::A32::Jit when CINNAMONIUM_ENABLE_DYNARMIC is enabled,
// and provides a portable ARM32 block executor for testing and bootstrap.
class Arm32Jit final : public Cpu {
public:
    Arm32Jit(mem::SoftMMU& mmu, GuestArch arch = GuestArch::ARMv7k, JitRegion* shared_jit = nullptr);
    ~Arm32Jit() override = default;

    GuestArch arch() const override { return ctx_.arch; }
    void run() override;
    void halt() override { halted_.store(true, std::memory_order_release); }
    void resume() override { halted_.store(false, std::memory_order_release); }

    void save(CpuContext& ctx) const override { ctx = ctx_; }
    void load(const CpuContext& ctx) override { ctx_ = ctx; }

    uint64_t get_reg(int idx) const override;
    void set_reg(int idx, uint64_t val) override;
    void set_carry(bool c) override;
    uint64_t get_tls() const override { return ctx_.tls32; }
    void set_tls(uint64_t val) override { ctx_.tls32 = static_cast<uint32_t>(val); }

    void invalidate(uint64_t va, uint64_t len) override;
    void clear_cache() override { blocks_.clear(); }

private:
    bool step_arm32(uint32_t insn);

    mem::SoftMMU& mmu_;
    JitRegion* jit_region_ = nullptr;
    CpuContext ctx_;
    std::atomic<bool> halted_{false};
    std::unordered_map<uint32_t, std::vector<uint32_t>> blocks_;
};

} // namespace cinna::jit
