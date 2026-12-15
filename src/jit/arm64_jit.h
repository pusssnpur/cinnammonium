#pragma once

#include "jit/cpu.h"
#include "jit/jit_wx.h"

#include <atomic>
#include <unordered_map>
#include <vector>

namespace cinna::jit {

// Decoded basic-block IR / native arm64-to-arm64 DBT cache entry.
struct Arm64Block {
    uint64_t va = 0;
    uint32_t insn_count = 0;
    std::vector<uint32_t> insns;
    void* native_rx = nullptr; // Compiled arm64 native entry when running on Apple Silicon / iOS
};

// Arm64-to-Arm64 JIT backend (adapted from Henge's same-arch DBT model) with a
// portable AArch64 executor on non-arm64 hosts for Linux/x86_64 testing.
// Supports arm64, arm64e (PAC stripped/emulated), and arm64_32 (ILP32 watchOS).
class Arm64Jit final : public Cpu {
public:
    Arm64Jit(mem::SoftMMU& mmu, GuestArch arch = GuestArch::ARM64e, JitRegion* shared_jit = nullptr);
    ~Arm64Jit() override = default;

    GuestArch arch() const override { return ctx_.arch; }
    void run() override;
    void halt() override { halted_.store(true, std::memory_order_release); }
    void resume() override { halted_.store(false, std::memory_order_release); }

    void save(CpuContext& ctx) const override { ctx = ctx_; }
    void load(const CpuContext& ctx) override { ctx_ = ctx; }

    uint64_t get_reg(int idx) const override;
    void set_reg(int idx, uint64_t val) override;
    void set_carry(bool c) override;
    uint64_t get_tls() const override { return ctx_.tpidrro_el0; }
    void set_tls(uint64_t val) override { ctx_.tpidrro_el0 = val; }

    void invalidate(uint64_t va, uint64_t len) override;
    void clear_cache() override { blocks_.clear(); }

    size_t cached_block_count() const { return blocks_.size(); }

    bool step_insn_public(uint32_t insn) { return step_insn(insn); }
    void handle_svc_public(uint32_t imm) {
        ++svc_count;
        if (on_svc) on_svc(imm);
    }

private:
    const Arm64Block* lookup_or_compile(uint64_t pc);
    bool step_insn(uint32_t insn);
    uint64_t read_gpr(uint32_t rn, bool sp_allowed = false) const;
    void write_gpr(uint32_t rd, uint64_t val, bool sp_allowed = false);
    bool eval_cond(uint32_t cond) const;
    void update_nzcv_add(uint64_t a, uint64_t b, uint64_t res, bool is64);
    void update_nzcv_sub(uint64_t a, uint64_t b, uint64_t res, bool is64);

    mem::SoftMMU& mmu_;
    JitRegion* jit_region_ = nullptr;
    CpuContext ctx_;
    std::atomic<bool> halted_{false};
    std::unordered_map<uint64_t, Arm64Block> blocks_;
};

} // namespace cinna::jit
