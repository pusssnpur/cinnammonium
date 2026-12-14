#include "loader/watchos_patcher.h"
#include "common/log.h"
#include "loader/macho.h"

#include <cstring>

namespace cinna::loader {

namespace {

constexpr uint32_t kArm64Nop = 0xD503201Fu;
constexpr uint32_t kArm64Ret = 0xD65F03C0u;

struct MachHeader64Raw {
    uint32_t magic;
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
    uint32_t flags;
    uint32_t reserved;
};

struct LoadCmdRaw {
    uint32_t cmd;
    uint32_t cmdsize;
};

struct BuildVersionCmdRaw {
    uint32_t cmd;
    uint32_t cmdsize;
    uint32_t platform;
    uint32_t minos;
    uint32_t sdk;
    uint32_t ntools;
};

struct Seg64Raw {
    uint32_t cmd;
    uint32_t cmdsize;
    char segname[16];
    uint64_t vmaddr;
    uint64_t vmsize;
    uint64_t fileoff;
    uint64_t filesize;
    uint32_t maxprot;
    uint32_t initprot;
    uint32_t nsects;
    uint32_t flags;
};

struct EntryPointRaw {
    uint32_t cmd;
    uint32_t cmdsize;
    uint64_t entryoff;
    uint64_t stacksize;
};

} // namespace

uint32_t strip_pac_instructions(uint32_t* insns, size_t count, WatchOsPatchStats* stats) {
    uint32_t stripped = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t w = insns[i];

        // 1. RETAA (0xD65F0BFF) / RETAB (0xD65F0FFF) -> RET (0xD65F03C0)
        if (w == 0xD65F0BFFu || w == 0xD65F0FFFu) {
            insns[i] = kArm64Ret;
            ++stripped;
            if (stats) ++stats->retaa_converted;
            continue;
        }

        // 2. Hint-space PAC: PACIA1716, PACIB1716, AUTIA1716, AUTIB1716,
        //    PACIAZ, PACIASP, PACIBZ, PACIBSP, AUTIAZ, AUTIASP, AUTIBZ, AUTIBSP, XPACLRI
        if ((w & 0xFFFFF01Fu) == 0xD503201Fu && w != kArm64Nop) {
            uint32_t crm_op2 = (w >> 5) & 0x7F;
            // PAC/AUT hint encodings live in CRm=1..3 (0x08..0x1F)
            if (crm_op2 >= 0x07 && crm_op2 <= 0x1F) {
                insns[i] = kArm64Nop;
                ++stripped;
                continue;
            }
        }

        // 3. BRAAZ / BRABZ / BLRAAZ / BLRABZ -> BR Xn / BLR Xn
        //    BRAAZ:  0xD61F081F | (Rn << 5)  -> BR  Xn: 0xD61F0000 | (Rn << 5)
        //    BRABZ:  0xD61F0C1F | (Rn << 5)  -> BR  Xn: 0xD61F0000 | (Rn << 5)
        //    BLRAAZ: 0xD63F081F | (Rn << 5)  -> BLR Xn: 0xD63F0000 | (Rn << 5)
        //    BLRABZ: 0xD63F0C1F | (Rn << 5)  -> BLR Xn: 0xD63F0000 | (Rn << 5)
        if ((w & 0xFFFFFC1Fu) == 0xD61F081Fu || (w & 0xFFFFFC1Fu) == 0xD61F0C1Fu) {
            uint32_t rn = (w >> 5) & 0x1F;
            insns[i] = 0xD61F0000u | (rn << 5);
            ++stripped;
            if (stats) ++stats->braa_converted;
            continue;
        }
        if ((w & 0xFFFFFC1Fu) == 0xD63F081Fu || (w & 0xFFFFFC1Fu) == 0xD63F0C1Fu) {
            uint32_t rn = (w >> 5) & 0x1F;
            insns[i] = 0xD63F0000u | (rn << 5);
            ++stripped;
            if (stats) ++stats->braa_converted;
            continue;
        }

        // 4. Data-processing 1-source PAC/AUT/XPAC (0xDAC10000 .. 0xDAC147FF) -> NOP
        if ((w & 0xFFFF8000u) == 0xDAC10000u) {
            insns[i] = kArm64Nop;
            ++stripped;
            continue;
        }
    }
    if (stats) stats->pac_insns_stripped += stripped;
    return stripped;
}

bool patch_watchos_macho_in_place(std::vector<uint8_t>& macho,
                                  WatchOsPatchStats& stats,
                                  std::string* err) {
    stats = WatchOsPatchStats{};
    if (macho.size() < sizeof(MachHeader64Raw)) {
        if (err) *err = "Mach-O too small for 64-bit header";
        return false;
    }

    MachHeader64Raw hdr{};
    std::memcpy(&hdr, macho.data(), sizeof(hdr));
    if (hdr.magic != kMhMagic64 || hdr.cputype != kCpuTypeArm64) {
        if (err) *err = "Expected 64-bit arm64/arm64e watchOS Mach-O";
        return false;
    }

    // Strip CPU_SUBTYPE_ARM64E (2) + pointer-auth ABI version bits (0x80000000) -> ARM64_ALL (0)
    if ((hdr.cpusubtype & 0xFF) == 2 || (hdr.cpusubtype & 0x80000000u) != 0) {
        hdr.cpusubtype = 0;
        std::memcpy(macho.data(), &hdr, sizeof(hdr));
        stats.stripped_arm64e_subtype = true;
    }

    size_t off = sizeof(MachHeader64Raw);
    for (uint32_t i = 0; i < hdr.ncmds; ++i) {
        if (off + sizeof(LoadCmdRaw) > macho.size()) break;
        LoadCmdRaw lc{};
        std::memcpy(&lc, macho.data() + off, sizeof(lc));
        if (lc.cmdsize < sizeof(LoadCmdRaw) || off + lc.cmdsize > macho.size()) break;

        if (lc.cmd == kLcBuildVersion && lc.cmdsize >= sizeof(BuildVersionCmdRaw)) {
            BuildVersionCmdRaw bv{};
            std::memcpy(&bv, macho.data() + off, sizeof(bv));
            if (bv.platform == kPlatformWatchOS || bv.platform == kPlatformWatchOSSimulator) {
                stats.original_platform = bv.platform;
                bv.platform = kPlatformIOS;
                std::memcpy(macho.data() + off, &bv, sizeof(bv));
                stats.rewrote_platform = true;
            }
        } else if (lc.cmd == kLcSegment64 && lc.cmdsize >= sizeof(Seg64Raw)) {
            Seg64Raw seg{};
            std::memcpy(&seg, macho.data() + off, sizeof(seg));
            if (std::strncmp(seg.segname, "__TEXT", 6) == 0 &&
                seg.filesize > 0 && seg.fileoff + seg.filesize <= macho.size()) {
                // Skip header + load commands; strip PAC in executable code area
                size_t code_start = seg.fileoff + sizeof(MachHeader64Raw) + hdr.sizeofcmds;
                code_start = (code_start + 3) & ~size_t(3);
                size_t code_end = seg.fileoff + seg.filesize;
                if (code_end > code_start) {
                    size_t nwords = (code_end - code_start) / 4;
                    strip_pac_instructions(
                        reinterpret_cast<uint32_t*>(macho.data() + code_start), nwords, &stats);
                }
            }
        }
        off += lc.cmdsize;
    }

    CINNA_LOGI("watchos_patcher",
               "Patched watchOS Mach-O: platform_rewritten=%d arm64e_stripped=%d pac_stripped=%u (retaa=%u braa=%u)",
               stats.rewrote_platform ? 1 : 0,
               stats.stripped_arm64e_subtype ? 1 : 0,
               stats.pac_insns_stripped,
               stats.retaa_converted,
               stats.braa_converted);
    return true;
}

bool map_watchos_image_into_jit(const std::vector<uint8_t>& patched_macho,
                                jit::JitRegion& jit_region,
                                MappedWatchImage& out,
                                std::string* err) {
    if (!jit_region.valid()) {
        if (err) *err = "JIT region is not initialized (StikJIT not attached?)";
        return false;
    }
    if (patched_macho.size() < sizeof(MachHeader64Raw)) {
        if (err) *err = "Invalid Mach-O size";
        return false;
    }

    MachHeader64Raw hdr{};
    std::memcpy(&hdr, patched_macho.data(), sizeof(hdr));
    if (hdr.magic != kMhMagic64) {
        if (err) *err = "Expected 64-bit Mach-O";
        return false;
    }

    uint64_t text_fileoff = 0, text_filesize = 0, text_vmsize = 0;
    uint64_t entry_off = 0;
    bool found_text = false;

    size_t off = sizeof(MachHeader64Raw);
    for (uint32_t i = 0; i < hdr.ncmds; ++i) {
        if (off + sizeof(LoadCmdRaw) > patched_macho.size()) break;
        LoadCmdRaw lc{};
        std::memcpy(&lc, patched_macho.data() + off, sizeof(lc));
        if (lc.cmd == kLcSegment64 && lc.cmdsize >= sizeof(Seg64Raw)) {
            Seg64Raw seg{};
            std::memcpy(&seg, patched_macho.data() + off, sizeof(seg));
            if (std::strncmp(seg.segname, "__TEXT", 6) == 0) {
                text_fileoff = seg.fileoff;
                text_filesize = seg.filesize;
                text_vmsize = seg.vmsize;
                found_text = true;
            }
        } else if (lc.cmd == kLcMain && lc.cmdsize >= sizeof(EntryPointRaw)) {
            EntryPointRaw ep{};
            std::memcpy(&ep, patched_macho.data() + off, sizeof(ep));
            entry_off = ep.entryoff;
        }
        off += lc.cmdsize;
    }

    if (!found_text || text_vmsize == 0 || text_fileoff + text_filesize > patched_macho.size()) {
        if (err) *err = "Missing or invalid __TEXT segment";
        return false;
    }

    uint8_t* rw = jit_region.alloc_rw(static_cast<size_t>(text_vmsize), 0x4000);
    if (!rw) {
        if (err) *err = "Out of StikJIT executable memory";
        return false;
    }

    jit::JitWxManager::write_begin(jit_region, rw, static_cast<size_t>(text_vmsize));
    std::memset(rw, 0, static_cast<size_t>(text_vmsize));
    std::memcpy(rw, patched_macho.data() + text_fileoff, static_cast<size_t>(text_filesize));
    jit::JitWxManager::write_end(jit_region, rw, static_cast<size_t>(text_vmsize));

    out.text_rw = rw;
    out.text_rx = jit_region.to_rx(rw);
    out.text_size = static_cast<size_t>(text_vmsize);
    out.entry_offset = entry_off;
    return true;
}

} // namespace cinna::loader
