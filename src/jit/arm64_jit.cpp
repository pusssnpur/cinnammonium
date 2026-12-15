#include "jit/arm64_jit.h"
#include "common/log.h"

#include <chrono>
#include <cstddef>
#include <cstring>

namespace cinna::jit {

namespace {
inline int64_t sign_extend(uint64_t val, unsigned bits) {
    uint64_t shift = 64 - bits;
    return static_cast<int64_t>(val << shift) >> shift;
}

inline bool is_block_terminator(uint32_t insn) {
    // SVC / HVC / SMC / BRK
    if ((insn & 0xFFE0001F) == 0xD4000001) return true; // SVC
    if ((insn & 0xFFE0001F) == 0xD4200000) return true; // BRK
    // B / BL
    if ((insn & 0x7C000000) == 0x14000000) return true;
    // B.cond
    if ((insn & 0xFF000010) == 0x54000000) return true;
    // CBZ / CBNZ / TBZ / TBNZ
    if ((insn & 0x7E000000) == 0x34000000) return true;
    if ((insn & 0x7E000000) == 0x36000000) return true;
    // BR / BLR / RET / RETAA / RETAB
    if ((insn & 0xFE000000) == 0xD6000000) return true;
    return false;
}
} // namespace

Arm64Jit::Arm64Jit(mem::SoftMMU& mmu, GuestArch arch, JitRegion* shared_jit)
    : mmu_(mmu), jit_region_(shared_jit) {
    ctx_.arch = arch;
}

uint64_t Arm64Jit::get_reg(int idx) const {
    if (idx >= 0 && idx < 31) return ctx_.x[idx];
    if (idx == 31) return ctx_.sp;
    if (idx == 32) return ctx_.pc;
    return 0;
}

void Arm64Jit::set_reg(int idx, uint64_t val) {
    if (idx >= 0 && idx < 31) ctx_.x[idx] = val;
    else if (idx == 31) ctx_.sp = val;
    else if (idx == 32) ctx_.pc = val;
}

void Arm64Jit::set_carry(bool c) {
    if (c) ctx_.nzcv |= (1u << 29);
    else   ctx_.nzcv &= ~(1u << 29);
}

void Arm64Jit::invalidate(uint64_t va, uint64_t len) {
    if (len == 0) return;
    uint64_t end = va + len;
    for (auto it = blocks_.begin(); it != blocks_.end(); ) {
        uint64_t b_start = it->second.va;
        uint64_t b_end = b_start + static_cast<uint64_t>(it->second.insn_count) * 4;
        if (b_start < end && b_end > va) {
            it = blocks_.erase(it);
        } else {
            ++it;
        }
    }
}

uint64_t Arm64Jit::read_gpr(uint32_t rn, bool sp_allowed) const {
    if (rn == 31) return sp_allowed ? ctx_.sp : 0;
    return ctx_.x[rn];
}

void Arm64Jit::write_gpr(uint32_t rd, uint64_t val, bool sp_allowed) {
    if (rd == 31) {
        if (sp_allowed) ctx_.sp = val;
        return;
    }
    ctx_.x[rd] = val;
}

bool Arm64Jit::eval_cond(uint32_t cond) const {
    bool N = (ctx_.nzcv >> 31) & 1;
    bool Z = (ctx_.nzcv >> 30) & 1;
    bool C = (ctx_.nzcv >> 29) & 1;
    bool V = (ctx_.nzcv >> 28) & 1;
    bool res = false;
    switch (cond >> 1) {
        case 0: res = Z; break;                // EQ/NE
        case 1: res = C; break;                // CS/CC
        case 2: res = N; break;                // MI/PL
        case 3: res = V; break;                // VS/VC
        case 4: res = C && !Z; break;          // HI/LS
        case 5: res = (N == V); break;         // GE/LT
        case 6: res = (N == V) && !Z; break;   // GT/LE
        case 7: res = true; break;             // AL/NV
    }
    return (cond & 1) && (cond < 14) ? !res : res;
}

void Arm64Jit::update_nzcv_add(uint64_t a, uint64_t b, uint64_t res, bool is64) {
    uint32_t flags = 0;
    if (is64) {
        if (res >> 63) flags |= (1u << 31);
        if (res == 0)  flags |= (1u << 30);
        if (res < a)   flags |= (1u << 29);
        if (((~(a ^ b)) & (a ^ res)) >> 63) flags |= (1u << 28);
    } else {
        uint32_t a32 = static_cast<uint32_t>(a);
        uint32_t b32 = static_cast<uint32_t>(b);
        uint32_t r32 = static_cast<uint32_t>(res);
        if (r32 >> 31) flags |= (1u << 31);
        if (r32 == 0)  flags |= (1u << 30);
        if (r32 < a32) flags |= (1u << 29);
        if (((~(a32 ^ b32)) & (a32 ^ r32)) >> 31) flags |= (1u << 28);
    }
    ctx_.nzcv = flags;
}

void Arm64Jit::update_nzcv_sub(uint64_t a, uint64_t b, uint64_t res, bool is64) {
    uint32_t flags = 0;
    if (is64) {
        if (res >> 63) flags |= (1u << 31);
        if (res == 0)  flags |= (1u << 30);
        if (a >= b)    flags |= (1u << 29);
        if (((a ^ b) & (a ^ res)) >> 63) flags |= (1u << 28);
    } else {
        uint32_t a32 = static_cast<uint32_t>(a);
        uint32_t b32 = static_cast<uint32_t>(b);
        uint32_t r32 = static_cast<uint32_t>(res);
        if (r32 >> 31) flags |= (1u << 31);
        if (r32 == 0)  flags |= (1u << 30);
        if (a32 >= b32) flags |= (1u << 29);
        if (((a32 ^ b32) & (a32 ^ r32)) >> 31) flags |= (1u << 28);
    }
    ctx_.nzcv = flags;
}

#if defined(__aarch64__)
extern "C" {
static bool cinna_arm64_jit_step_fallback(cinna::jit::Arm64Jit* jit, uint32_t insn) {
    return jit->step_insn_public(insn);
}
static void cinna_arm64_jit_on_svc(cinna::jit::Arm64Jit* jit, uint32_t imm) {
    jit->handle_svc_public(imm);
}
}

namespace {
inline void emit32(std::vector<uint32_t>& out, uint32_t w) { out.push_back(w); }

inline void emit_mov64(std::vector<uint32_t>& out, uint32_t rd, uint64_t val) {
    emit32(out, 0xD2800000u | ((val & 0xFFFFu) << 5) | rd); // MOVZ
    if (val >> 16) emit32(out, 0xF2A00000u | (((val >> 16) & 0xFFFFu) << 5) | rd);
    if (val >> 32) emit32(out, 0xF2C00000u | (((val >> 32) & 0xFFFFu) << 5) | rd);
    if (val >> 48) emit32(out, 0xF2E00000u | (((val >> 48) & 0xFFFFu) << 5) | rd);
}

inline void emit_ldr_ctx(std::vector<uint32_t>& out, uint32_t rt, size_t off) {
    emit32(out, 0xF9400000u | (static_cast<uint32_t>(off / 8) << 10) | (28u << 5) | rt);
}

inline void emit_str_ctx(std::vector<uint32_t>& out, uint32_t rt, size_t off) {
    emit32(out, 0xF9000000u | (static_cast<uint32_t>(off / 8) << 10) | (28u << 5) | rt);
}
} // namespace
#endif

const Arm64Block* Arm64Jit::lookup_or_compile(uint64_t pc) {
    auto it = blocks_.find(pc);
    if (it != blocks_.end()) return &it->second;

    Arm64Block blk;
    blk.va = pc;
    constexpr uint32_t kMaxBlockInsns = 64;
    uint64_t cur = pc;

    for (uint32_t i = 0; i < kMaxBlockInsns; ++i) {
        bool ok = false;
        uint32_t insn = mmu_.r32(cur, &ok);
        if (!ok) {
            if (i == 0) return nullptr;
            break;
        }
        mmu_.mark_code_page(cur);
        blk.insns.push_back(insn);
        ++blk.insn_count;
        cur += 4;
        if (is_block_terminator(insn)) break;
    }

#if defined(__aarch64__)
    if (jit_region_ && jit_region_->valid()) {
        std::vector<uint32_t> code;
        code.reserve(blk.insns.size() * 6 + 16);
        // Prologue: save x29, x30, x27, x28; x28 = CpuContext*, x27 = Arm64Jit*
        emit32(code, 0xA9BE7BFDu); // stp x29, x30, [sp, #-32]!
        emit32(code, 0xA90173FBu); // stp x27, x28, [sp, #16]
        emit32(code, 0xAA0003FCu); // mov x28, x0
        emit32(code, 0xAA0103FBu); // mov x27, x1

        uint64_t gpc = pc;
        bool terminated = false;
        std::vector<size_t> early_exit_jumps;

        for (uint32_t insn : blk.insns) {
            uint64_t next_gpc = gpc + 4;
            if (insn == 0xD503201F || (insn & 0xFFFFF01F) == 0xD503201F) {
                // NOP / PACIASP / AUTIASP -> elided
            } else if ((insn & 0x1F800000) == 0x12800000 && (insn & 0x1F) < 31) {
                // MOVZ / MOVN / MOVK
                bool is64 = (insn >> 31) & 1;
                uint32_t opc = (insn >> 29) & 3;
                uint32_t hw = (insn >> 21) & 3;
                uint32_t imm16 = (insn >> 5) & 0xFFFF;
                uint32_t rd = insn & 0x1F;
                size_t off = offsetof(CpuContext, x) + rd * 8;
                if (opc == 3) emit_ldr_ctx(code, 9, off);
                uint32_t base_op = (opc == 2) ? 0x52800000u : (opc == 0) ? 0x12800000u : 0x72800000u;
                emit32(code, (is64 ? 0x80000000u : 0u) | base_op | (hw << 21) | (imm16 << 5) | 9u);
                emit_str_ctx(code, 9, off);
            } else if ((insn & 0x1F000000) == 0x10000000 && (insn & 0x1F) < 31) {
                // ADR / ADRP
                bool is_adrp = (insn >> 31) & 1;
                uint32_t rd = insn & 0x1F;
                uint64_t immlo = (insn >> 29) & 3;
                uint64_t immhi = (insn >> 5) & 0x7FFFF;
                int64_t imm = sign_extend((immhi << 2) | immlo, 21);
                uint64_t val = is_adrp ? ((gpc & ~0xFFFULL) + (imm << 12)) : (gpc + imm);
                emit_mov64(code, 9, val);
                emit_str_ctx(code, 9, offsetof(CpuContext, x) + rd * 8);
            } else if ((insn & 0xFFE0001F) == 0xD4000001) {
                // SVC #imm16: update pc = next_gpc, call cinna_arm64_jit_on_svc(jit, imm), exit block
                uint32_t imm = (insn >> 5) & 0xFFFF;
                emit_mov64(code, 9, next_gpc);
                emit_str_ctx(code, 9, offsetof(CpuContext, pc));
                emit32(code, 0xAA1B03E0u); // mov x0, x27
                emit32(code, 0x52800001u | (imm << 5)); // movz w1, #imm
                emit_mov64(code, 10, reinterpret_cast<uint64_t>(&cinna_arm64_jit_on_svc));
                emit32(code, 0xD63F0140u); // blr x10
                terminated = true;
                break;
            } else {
                // Fallback for memory/branch/complex instructions: set ctx.pc = gpc, call step_insn_public
                emit_mov64(code, 9, gpc);
                emit_str_ctx(code, 9, offsetof(CpuContext, pc));
                emit32(code, 0xAA1B03E0u); // mov x0, x27
                emit32(code, 0x52800001u | ((insn & 0xFFFFu) << 5)); // movz w1, #lo
                emit32(code, 0x72A00001u | (((insn >> 16) & 0xFFFFu) << 5)); // movk w1, #hi
                emit_mov64(code, 10, reinterpret_cast<uint64_t>(&cinna_arm64_jit_step_fallback));
                emit32(code, 0xD63F0140u); // blr x10
                early_exit_jumps.push_back(code.size());
                emit32(code, 0x34000000u); // cbz w0, epilogue (patched below)
            }
            gpc = next_gpc;
        }

        if (!terminated) {
            // If last instruction wasn't a branch/fallback that updated pc, ensure pc = gpc?
            // Note: all block terminators other than SVC go through fallback which updates ctx.pc,
            // and if block hit kMaxBlockInsns without terminator, update ctx.pc = gpc.
            if (blk.insns.empty() || !is_block_terminator(blk.insns.back())) {
                emit_mov64(code, 9, gpc);
                emit_str_ctx(code, 9, offsetof(CpuContext, pc));
            }
        }

        size_t epilogue_idx = code.size();
        for (size_t jidx : early_exit_jumps) {
            int32_t rel = static_cast<int32_t>(epilogue_idx - jidx);
            code[jidx] = 0x34000000u | (static_cast<uint32_t>(rel & 0x7FFFF) << 5);
        }

        emit32(code, 0xA94173FBu); // ldp x27, x28, [sp, #16]
        emit32(code, 0xA8C27BFDu); // ldp x29, x30, [sp], #32
        emit32(code, 0xD65F03C0u); // ret

        size_t bytes = code.size() * sizeof(uint32_t);
        if (uint8_t* rw = jit_region_->alloc_rw(bytes, 16)) {
            JitWxManager::write_begin(*jit_region_, rw, bytes);
            std::memcpy(rw, code.data(), bytes);
            blk.native_rx = jit_region_->to_rx(rw);
            JitWxManager::write_end(*jit_region_, rw, bytes);
        }
    }
#endif

    auto [inserted, _] = blocks_.emplace(pc, std::move(blk));
    return &inserted->second;
}

bool Arm64Jit::step_insn(uint32_t insn) {
    const uint64_t pc = ctx_.pc;
    uint64_t next_pc = pc + 4;

    // NOP / HINT / PACIASP / AUTIASP (arm64e PAC instructions treated as NOPs when PAuth disabled)
    if (insn == 0xD503201F || (insn & 0xFFFFF01F) == 0xD503201F) {
        ctx_.pc = next_pc;
        return true;
    }

    // SVC #imm16
    if ((insn & 0xFFE0001F) == 0xD4000001) {
        uint32_t imm = (insn >> 5) & 0xFFFF;
        ctx_.pc = next_pc;
        ++svc_count;
        if (on_svc) on_svc(imm);
        return true;
    }

    // BRK #imm16
    if ((insn & 0xFFE0001F) == 0xD4200000) {
        if (on_fault) on_fault(pc, pc, "BRK");
        halt();
        return false;
    }

    // MRS Xt, sysreg (TPIDRRO_EL0 = 0xD53BD060, TPIDR_EL0 = 0xD53BD040, CNTVCT_EL0 = 0xD53BE040)
    if ((insn & 0xFFF00000) == 0xD5300000) {
        uint32_t rt = insn & 0x1F;
        uint32_t sysreg = (insn >> 5) & 0xFFFF;
        if (sysreg == 0xDE83) { // TPIDRRO_EL0
            write_gpr(rt, ctx_.tpidrro_el0);
        } else if (sysreg == 0xDE82) { // TPIDR_EL0
            write_gpr(rt, ctx_.tpidr_el0);
        } else if (sysreg == 0xDF02) { // CNTVCT_EL0 (24 MHz Apple monotonic counter)
            auto ns = std::chrono::steady_clock::now().time_since_epoch().count();
            write_gpr(rt, static_cast<uint64_t>(ns) * 24 / 1000);
        } else {
            write_gpr(rt, 0);
        }
        ctx_.pc = next_pc;
        return true;
    }

    // MSR TPIDR_EL0, Xt
    if ((insn & 0xFFFFFFE0) == 0xD51BD040) {
        uint32_t rt = insn & 0x1F;
        ctx_.tpidr_el0 = read_gpr(rt);
        ctx_.pc = next_pc;
        return true;
    }

    // MOVZ / MOVN / MOVK
    if ((insn & 0x1F800000) == 0x12800000) {
        bool is64 = (insn >> 31) & 1;
        uint32_t opc = (insn >> 29) & 3;
        uint32_t hw = (insn >> 21) & 3;
        uint64_t imm16 = (insn >> 5) & 0xFFFF;
        uint32_t rd = insn & 0x1F;
        uint32_t shift = hw * 16;
        uint64_t res = 0;
        if (opc == 2) { // MOVZ
            res = imm16 << shift;
        } else if (opc == 0) { // MOVN
            res = ~(imm16 << shift);
        } else if (opc == 3) { // MOVK
            uint64_t cur = read_gpr(rd);
            res = (cur & ~(0xFFFFULL << shift)) | (imm16 << shift);
        }
        if (!is64) res = static_cast<uint32_t>(res);
        write_gpr(rd, res);
        ctx_.pc = next_pc;
        return true;
    }

    // ADD / ADDS / SUB / SUBS (immediate)
    if ((insn & 0x1F000000) == 0x11000000) {
        bool is64 = (insn >> 31) & 1;
        bool is_sub = (insn >> 30) & 1;
        bool set_flags = (insn >> 29) & 1;
        uint32_t sh = (insn >> 22) & 1;
        uint64_t imm = (insn >> 10) & 0xFFF;
        if (sh) imm <<= 12;
        uint32_t rn = (insn >> 5) & 0x1F;
        uint32_t rd = insn & 0x1F;
        uint64_t lhs = read_gpr(rn, true);
        if (!is64) lhs = static_cast<uint32_t>(lhs);
        uint64_t res = is_sub ? (lhs - imm) : (lhs + imm);
        if (!is64) res = static_cast<uint32_t>(res);
        if (set_flags) {
            if (is_sub) update_nzcv_sub(lhs, imm, res, is64);
            else        update_nzcv_add(lhs, imm, res, is64);
        }
        write_gpr(rd, res, !set_flags);
        ctx_.pc = next_pc;
        return true;
    }

    // ADD / ADDS / SUB / SUBS (shifted register)
    if ((insn & 0x1F200000) == 0x0B000000) {
        bool is64 = (insn >> 31) & 1;
        bool is_sub = (insn >> 30) & 1;
        bool set_flags = (insn >> 29) & 1;
        uint32_t shift_type = (insn >> 22) & 3;
        uint32_t rm = (insn >> 16) & 0x1F;
        uint32_t imm6 = (insn >> 10) & 0x3F;
        uint32_t rn = (insn >> 5) & 0x1F;
        uint32_t rd = insn & 0x1F;
        uint64_t lhs = read_gpr(rn);
        uint64_t rhs = read_gpr(rm);
        if (!is64) { lhs = static_cast<uint32_t>(lhs); rhs = static_cast<uint32_t>(rhs); }
        if (shift_type == 0) rhs <<= imm6;
        else if (shift_type == 1) rhs >>= imm6;
        else if (shift_type == 2) rhs = static_cast<uint64_t>(static_cast<int64_t>(rhs) >> imm6);
        if (!is64) rhs = static_cast<uint32_t>(rhs);
        uint64_t res = is_sub ? (lhs - rhs) : (lhs + rhs);
        if (!is64) res = static_cast<uint32_t>(res);
        if (set_flags) {
            if (is_sub) update_nzcv_sub(lhs, rhs, res, is64);
            else        update_nzcv_add(lhs, rhs, res, is64);
        }
        write_gpr(rd, res);
        ctx_.pc = next_pc;
        return true;
    }

    // ORR / MOV (shifted register, e.g. MOV Xd, Xm -> ORR Xd, XZR, Xm)
    if ((insn & 0x1F200000) == 0x0A000000) {
        bool is64 = (insn >> 31) & 1;
        uint32_t opc = (insn >> 29) & 3;
        uint32_t rm = (insn >> 16) & 0x1F;
        uint32_t rn = (insn >> 5) & 0x1F;
        uint32_t rd = insn & 0x1F;
        uint64_t lhs = read_gpr(rn);
        uint64_t rhs = read_gpr(rm);
        uint64_t res = 0;
        if (opc == 0) res = lhs & rhs;
        else if (opc == 1) res = lhs | rhs;
        else if (opc == 2) res = lhs ^ rhs;
        else if (opc == 3) {
            res = lhs & rhs;
            update_nzcv_add(0, 0, res, is64);
        }
        if (!is64) res = static_cast<uint32_t>(res);
        write_gpr(rd, res);
        ctx_.pc = next_pc;
        return true;
    }

    // ADR / ADRP
    if ((insn & 0x1F000000) == 0x10000000) {
        bool is_adrp = (insn >> 31) & 1;
        uint64_t immlo = (insn >> 29) & 3;
        uint64_t immhi = (insn >> 5) & 0x7FFFF;
        int64_t imm = sign_extend((immhi << 2) | immlo, 21);
        uint32_t rd = insn & 0x1F;
        uint64_t base = is_adrp ? (pc & ~0xFFFULL) : pc;
        write_gpr(rd, base + (is_adrp ? (imm << 12) : imm));
        ctx_.pc = next_pc;
        return true;
    }

    // TBZ / TBNZ
    if ((insn & 0x7E000000) == 0x36000000) {
        bool nz = (insn >> 24) & 1;
        uint32_t bit = (((insn >> 31) & 1) << 5) | ((insn >> 19) & 0x1F);
        int64_t off = sign_extend((insn >> 5) & 0x3FFF, 14) << 2;
        uint32_t rt = insn & 0x1F;
        bool is_set = ((read_gpr(rt) >> bit) & 1) != 0;
        ctx_.pc = (is_set == nz) ? (pc + off) : next_pc;
        return true;
    }

    // LDR (literal, 32-bit / 64-bit)
    if ((insn & 0x3F000000) == 0x18000000) {
        uint32_t opc = (insn >> 30) & 3;
        int64_t off = sign_extend((insn >> 5) & 0x7FFFF, 19) << 2;
        uint32_t rt = insn & 0x1F;
        uint64_t addr = pc + off;
        bool ok = false;
        uint64_t val = (opc == 0) ? mmu_.r32(addr, &ok) : mmu_.r64(addr, &ok);
        if (!ok) {
            if (on_fault) on_fault(pc, addr, "data_abort_literal");
            halt();
            return false;
        }
        write_gpr(rt, val);
        ctx_.pc = next_pc;
        return true;
    }

    // STP / LDP (32-bit & 64-bit, signed offset / pre-index / post-index)
    if ((insn & 0x3A000000) == 0x28000000) {
        bool is64 = (insn >> 31) & 1;
        bool is_load = (insn >> 22) & 1;
        uint32_t mode = (insn >> 23) & 3; // 1=post, 2=signed-off, 3=pre
        int64_t imm7 = sign_extend((insn >> 15) & 0x7F, 7);
        int64_t off = imm7 * (is64 ? 8 : 4);
        uint32_t rt2 = (insn >> 10) & 0x1F;
        uint32_t rn  = (insn >> 5) & 0x1F;
        uint32_t rt  = insn & 0x1F;

        uint64_t base = read_gpr(rn, true);
        uint64_t addr = (mode == 1) ? base : (base + off);
        bool ok = true;
        if (is_load) {
            uint64_t v1 = 0, v2 = 0;
            if (is64) {
                v1 = mmu_.r64(addr, &ok);
                if (ok) v2 = mmu_.r64(addr + 8, &ok);
            } else {
                v1 = mmu_.r32(addr, &ok);
                if (ok) v2 = mmu_.r32(addr + 4, &ok);
            }
            if (ok) { write_gpr(rt, v1); write_gpr(rt2, v2); }
        } else {
            uint64_t v1 = read_gpr(rt);
            uint64_t v2 = read_gpr(rt2);
            if (is64) {
                ok = mmu_.w64(addr, v1) && mmu_.w64(addr + 8, v2);
            } else {
                ok = mmu_.w32(addr, static_cast<uint32_t>(v1)) &&
                     mmu_.w32(addr + 4, static_cast<uint32_t>(v2));
            }
        }
        if (!ok) {
            if (on_fault) on_fault(pc, addr, is_load ? "ldp_fault" : "stp_fault");
            halt();
            return false;
        }
        if (mode == 1 || mode == 3) {
            write_gpr(rn, base + off, true);
        }
        ctx_.pc = next_pc;
        return true;
    }

    // CSEL / CSINC / CSINV / CSNEG
    if ((insn & 0x1FE00800) == 0x1A800000) {
        bool is64 = (insn >> 31) & 1;
        bool inv  = (insn >> 30) & 1;
        uint32_t rm   = (insn >> 16) & 0x1F;
        uint32_t cond = (insn >> 12) & 0xF;
        bool inc  = (insn >> 10) & 1;
        uint32_t rn   = (insn >> 5) & 0x1F;
        uint32_t rd   = insn & 0x1F;
        uint64_t res = 0;
        if (eval_cond(cond)) {
            res = read_gpr(rn);
        } else {
            res = read_gpr(rm);
            if (inv) res = ~res;
            if (inc) res += 1;
        }
        if (!is64) res = static_cast<uint32_t>(res);
        write_gpr(rd, res);
        ctx_.pc = next_pc;
        return true;
    }

    // LDR / STR (unsigned immediate, 32-bit & 64-bit)
    if ((insn & 0x3B000000) == 0x39000000) {
        uint32_t size = (insn >> 30) & 3; // 0=B, 1=H, 2=W, 3=X
        uint32_t opc = (insn >> 22) & 3;  // 0=STR, 1=LDR
        uint64_t imm12 = (insn >> 10) & 0xFFF;
        uint32_t rn = (insn >> 5) & 0x1F;
        uint32_t rt = insn & 0x1F;
        uint64_t addr = read_gpr(rn, true) + (imm12 << size);
        bool ok = false;
        if (opc == 0) { // STR
            uint64_t v = read_gpr(rt);
            if (size == 0) ok = mmu_.w8(addr, static_cast<uint8_t>(v));
            else if (size == 1) ok = mmu_.w16(addr, static_cast<uint16_t>(v));
            else if (size == 2) ok = mmu_.w32(addr, static_cast<uint32_t>(v));
            else ok = mmu_.w64(addr, v);
        } else if (opc == 1) { // LDR
            uint64_t v = 0;
            if (size == 0) v = mmu_.r8(addr, &ok);
            else if (size == 1) v = mmu_.r16(addr, &ok);
            else if (size == 2) v = mmu_.r32(addr, &ok);
            else v = mmu_.r64(addr, &ok);
            if (ok) write_gpr(rt, v);
        }
        if (!ok) {
            if (on_fault) on_fault(pc, addr, opc == 0 ? "data_abort_write" : "data_abort_read");
            halt();
            return false;
        }
        ctx_.pc = next_pc;
        return true;
    }

    // B / BL
    if ((insn & 0x7C000000) == 0x14000000) {
        bool link = (insn >> 31) & 1;
        int64_t off = sign_extend(insn & 0x03FFFFFF, 26) << 2;
        if (link) ctx_.x[30] = next_pc;
        ctx_.pc = pc + off;
        return true;
    }

    // B.cond
    if ((insn & 0xFF000010) == 0x54000000) {
        uint32_t cond = insn & 0xF;
        int64_t off = sign_extend((insn >> 5) & 0x7FFFF, 19) << 2;
        ctx_.pc = eval_cond(cond) ? (pc + off) : next_pc;
        return true;
    }

    // CBZ / CBNZ
    if ((insn & 0x7E000000) == 0x34000000) {
        bool is64 = (insn >> 31) & 1;
        bool nz = (insn >> 24) & 1;
        int64_t off = sign_extend((insn >> 5) & 0x7FFFF, 19) << 2;
        uint32_t rt = insn & 0x1F;
        uint64_t v = read_gpr(rt);
        if (!is64) v = static_cast<uint32_t>(v);
        bool take = nz ? (v != 0) : (v == 0);
        ctx_.pc = take ? (pc + off) : next_pc;
        return true;
    }

    // BR / BLR / RET / RETAA / RETAB
    if ((insn & 0xFE000000) == 0xD6000000) {
        uint32_t opc = (insn >> 21) & 0xF;
        uint32_t rn = (insn >> 5) & 0x1F;
        if (opc == 0) { // BR
            ctx_.pc = read_gpr(rn);
            return true;
        } else if (opc == 1) { // BLR
            uint64_t target = read_gpr(rn);
            ctx_.x[30] = next_pc;
            ctx_.pc = target;
            return true;
        } else if (opc == 2 || opc == 4 || opc == 5) { // RET / RETAA / RETAB
            ctx_.pc = read_gpr(opc == 2 ? rn : 30);
            return true;
        }
    }

    CINNA_LOGE("arm64_jit", "Unhandled AArch64 instruction 0x%08x at pc=0x%llx",
               insn, static_cast<unsigned long long>(pc));
    if (on_fault) on_fault(pc, pc, "undef_insn");
    halt();
    return false;
}

void Arm64Jit::run() {
    halted_.store(false, std::memory_order_release);
    while (!halted_.load(std::memory_order_acquire)) {
        const Arm64Block* blk = lookup_or_compile(ctx_.pc);
        if (!blk) {
            if (on_fault) on_fault(ctx_.pc, ctx_.pc, "prefetch_abort");
            break;
        }
#if defined(__aarch64__)
        if (blk->native_rx) {
            using BlockFn = void (*)(CpuContext*, Arm64Jit*);
            auto fn = reinterpret_cast<BlockFn>(blk->native_rx);
            fn(&ctx_, this);
            insn_count += blk->insn_count;
            continue;
        }
#endif
        for (uint32_t insn : blk->insns) {
            if (halted_.load(std::memory_order_acquire)) break;
            ++insn_count;
            if (!step_insn(insn)) break;
        }
    }
}

} // namespace cinna::jit
