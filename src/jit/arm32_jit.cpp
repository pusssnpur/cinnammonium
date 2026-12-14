#include "jit/arm32_jit.h"
#include "common/log.h"

namespace cinna::jit {

Arm32Jit::Arm32Jit(mem::SoftMMU& mmu, GuestArch arch, JitRegion* shared_jit)
    : mmu_(mmu), jit_region_(shared_jit) {
    ctx_.arch = arch;
    ctx_.cpsr = 0x10;
}

uint64_t Arm32Jit::get_reg(int idx) const {
    if (idx >= 0 && idx < 16) return ctx_.r[idx];
    return 0;
}

void Arm32Jit::set_reg(int idx, uint64_t val) {
    if (idx >= 0 && idx < 16) ctx_.r[idx] = static_cast<uint32_t>(val);
}

void Arm32Jit::set_carry(bool c) {
    if (c) ctx_.cpsr |= (1u << 29);
    else   ctx_.cpsr &= ~(1u << 29);
}

void Arm32Jit::invalidate(uint64_t va, uint64_t len) {
    if (len == 0) return;
    uint32_t start = static_cast<uint32_t>(va);
    uint32_t end = static_cast<uint32_t>(va + len);
    for (auto it = blocks_.begin(); it != blocks_.end(); ) {
        if (it->first >= start && it->first < end) it = blocks_.erase(it);
        else ++it;
    }
}

bool Arm32Jit::step_arm32(uint32_t insn) {
    uint32_t pc = ctx_.r[15];
    uint32_t next_pc = pc + 4;

    // SVC #imm24 (0xEFxxxxxx)
    if ((insn & 0x0F000000) == 0x0F000000) {
        uint32_t imm = insn & 0x00FFFFFF;
        ctx_.r[15] = next_pc;
        ++svc_count;
        if (on_svc) on_svc(imm);
        return true;
    }

    // MRC p15, 0, Rt, c13, c0, 3 (TPIDRURO / TLS read)
    if ((insn & 0x0FFF0FFF) == 0x0E1D0F70) {
        uint32_t rt = (insn >> 12) & 0xF;
        ctx_.r[rt] = ctx_.tls32;
        ctx_.r[15] = next_pc;
        return true;
    }

    // MOV Rd, #imm8 (rotated)
    if ((insn & 0x0FE00000) == 0x03A00000) {
        uint32_t rd = (insn >> 12) & 0xF;
        uint32_t rot = ((insn >> 8) & 0xF) * 2;
        uint32_t imm = insn & 0xFF;
        if (rot) imm = (imm >> rot) | (imm << (32 - rot));
        ctx_.r[rd] = imm;
        ctx_.r[15] = next_pc;
        return true;
    }

    // ADD / SUB immediate
    if ((insn & 0x0FC00000) == 0x02800000 || (insn & 0x0FC00000) == 0x02400000) {
        bool is_sub = ((insn & 0x0FC00000) == 0x02400000);
        uint32_t rn = (insn >> 16) & 0xF;
        uint32_t rd = (insn >> 12) & 0xF;
        uint32_t rot = ((insn >> 8) & 0xF) * 2;
        uint32_t imm = insn & 0xFF;
        if (rot) imm = (imm >> rot) | (imm << (32 - rot));
        uint32_t lhs = (rn == 15) ? (pc + 8) : ctx_.r[rn];
        ctx_.r[rd] = is_sub ? (lhs - imm) : (lhs + imm);
        ctx_.r[15] = next_pc;
        return true;
    }

    // BX Rm
    if ((insn & 0x0FFFFFF0) == 0x012FFF10) {
        uint32_t rm = insn & 0xF;
        ctx_.r[15] = ctx_.r[rm] & ~1u;
        return true;
    }

    // B / BL
    if ((insn & 0x0E000000) == 0x0A000000) {
        bool link = (insn >> 24) & 1;
        int32_t off = static_cast<int32_t>((insn & 0x00FFFFFF) << 8) >> 6;
        if (link) ctx_.r[14] = next_pc;
        ctx_.r[15] = pc + 8 + static_cast<uint32_t>(off);
        return true;
    }

    // NOP
    if (insn == 0xE320F000 || insn == 0xE1A00000) {
        ctx_.r[15] = next_pc;
        return true;
    }

    CINNA_LOGE("arm32_jit", "Unhandled ARM32 instruction 0x%08x at pc=0x%08x", insn, pc);
    if (on_fault) on_fault(pc, pc, "undef_arm32");
    halt();
    return false;
}

void Arm32Jit::run() {
    halted_.store(false, std::memory_order_release);
    while (!halted_.load(std::memory_order_acquire)) {
        bool ok = false;
        uint32_t insn = mmu_.r32(ctx_.r[15], &ok);
        if (!ok) {
            if (on_fault) on_fault(ctx_.r[15], ctx_.r[15], "prefetch_abort");
            break;
        }
        mmu_.mark_code_page(ctx_.r[15]);
        ++insn_count;
        if (!step_arm32(insn)) break;
    }
}

} // namespace cinna::jit
