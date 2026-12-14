#include "loader/macho.h"
#include "common/log.h"

#include <cstring>
#include <fstream>

namespace cinna::loader {

namespace {

uint32_t bswap32(uint32_t v) {
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8)  |
           ((v & 0x00FF0000u) >> 8)  |
           ((v & 0xFF000000u) >> 24);
}

template <typename T>
bool read_pod(const uint8_t* base, size_t size, size_t off, T& out) {
    if (off + sizeof(T) > size) return false;
    std::memcpy(&out, base + off, sizeof(T));
    return true;
}

struct FatHeader {
    uint32_t magic;
    uint32_t nfat_arch;
};

struct FatArch {
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t offset;
    uint32_t size;
    uint32_t align;
};

struct MachHeader32 {
    uint32_t magic;
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
    uint32_t flags;
};

struct MachHeader64 {
    uint32_t magic;
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
    uint32_t flags;
    uint32_t reserved;
};

struct LoadCommand {
    uint32_t cmd;
    uint32_t cmdsize;
};

struct SegmentCommand32 {
    uint32_t cmd;
    uint32_t cmdsize;
    char segname[16];
    uint32_t vmaddr;
    uint32_t vmsize;
    uint32_t fileoff;
    uint32_t filesize;
    uint32_t maxprot;
    uint32_t initprot;
    uint32_t nsects;
    uint32_t flags;
};

struct SegmentCommand64 {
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

struct EntryPointCommand {
    uint32_t cmd;
    uint32_t cmdsize;
    uint64_t entryoff;
    uint64_t stacksize;
};

uint8_t vm_prot_to_mmu(uint32_t p) {
    uint8_t out = 0;
    if (p & 1) out |= mem::PROT_R;
    if (p & 2) out |= mem::PROT_W;
    if (p & 4) out |= mem::PROT_X;
    return out;
}

uint32_t preferred_cputype(GuestArch a) {
    switch (a) {
        case GuestArch::ARMv7:
        case GuestArch::ARMv7k:   return kCpuTypeArm;
        case GuestArch::ARM64_32: return kCpuTypeArm6432;
        case GuestArch::ARM64:
        case GuestArch::ARM64e:   return kCpuTypeArm64;
    }
    return kCpuTypeArm64;
}

} // namespace

bool load_macho_bytes(mem::SoftMMU& mmu,
                      const std::vector<uint8_t>& data,
                      GuestArch preferred_arch,
                      uint64_t slide,
                      LoadedImage& out,
                      std::string* err) {
    if (data.size() < 28) {
        if (err) *err = "Mach-O image too small";
        return false;
    }

    size_t slice_off = 0;
    size_t slice_len = data.size();

    uint32_t magic = 0;
    read_pod(data.data(), data.size(), 0, magic);

    if (magic == kFatMagic || magic == kFatCigam) {
        bool swap = (magic == kFatCigam);
        FatHeader fh{};
        read_pod(data.data(), data.size(), 0, fh);
        uint32_t n = swap ? bswap32(fh.nfat_arch) : fh.nfat_arch;
        uint32_t want_cpu = preferred_cputype(preferred_arch);
        bool found = false;
        for (uint32_t i = 0; i < n; ++i) {
            FatArch fa{};
            if (!read_pod(data.data(), data.size(), sizeof(FatHeader) + i * sizeof(FatArch), fa)) break;
            uint32_t cpu = swap ? bswap32(fa.cputype) : fa.cputype;
            uint32_t off = swap ? bswap32(fa.offset) : fa.offset;
            uint32_t sz  = swap ? bswap32(fa.size) : fa.size;
            if (cpu == want_cpu || (!found && i == 0)) {
                slice_off = off;
                slice_len = sz;
                found = true;
                if (cpu == want_cpu) break;
            }
        }
        if (!found || slice_off + slice_len > data.size()) {
            if (err) *err = "No compatible slice in fat Mach-O";
            return false;
        }
    }

    const uint8_t* img = data.data() + slice_off;
    read_pod(img, slice_len, 0, magic);

    bool is64 = false;
    uint32_t ncmds = 0;
    uint32_t cputype = 0;
    size_t cmd_off = 0;

    if (magic == kMhMagic64) {
        MachHeader64 hdr{};
        if (!read_pod(img, slice_len, 0, hdr)) return false;
        is64 = true;
        ncmds = hdr.ncmds;
        cputype = hdr.cputype;
        cmd_off = sizeof(MachHeader64);
    } else if (magic == kMhMagic) {
        MachHeader32 hdr{};
        if (!read_pod(img, slice_len, 0, hdr)) return false;
        is64 = false;
        ncmds = hdr.ncmds;
        cputype = hdr.cputype;
        cmd_off = sizeof(MachHeader32);
    } else {
        if (err) *err = "Invalid Mach-O magic";
        return false;
    }

    out = LoadedImage{};
    out.is_64 = is64;
    out.slide = slide;
    if (cputype == kCpuTypeArm6432) out.arch = GuestArch::ARM64_32;
    else if (cputype == kCpuTypeArm64) out.arch = preferred_arch == GuestArch::ARM64 ? GuestArch::ARM64 : GuestArch::ARM64e;
    else out.arch = preferred_arch == GuestArch::ARMv7k ? GuestArch::ARMv7k : GuestArch::ARMv7;

    uint64_t entry_fileoff = 0;
    bool has_lc_main = false;

    for (uint32_t i = 0; i < ncmds; ++i) {
        LoadCommand lc{};
        if (!read_pod(img, slice_len, cmd_off, lc) || lc.cmdsize < sizeof(LoadCommand)) break;

        if (lc.cmd == kLcSegment64) {
            SegmentCommand64 seg{};
            if (read_pod(img, slice_len, cmd_off, seg)) {
                if (std::strncmp(seg.segname, "__PAGEZERO", 10) != 0 && seg.vmsize > 0) {
                    uint64_t va = seg.vmaddr + slide;
                    uint8_t prot = vm_prot_to_mmu(seg.initprot);
                    if (!mmu.map(va, seg.vmsize, prot)) {
                        if (err) *err = "Failed to map 64-bit segment";
                        return false;
                    }
                    if (seg.filesize > 0 && seg.fileoff + seg.filesize <= slice_len) {
                        mmu.write(va, img + seg.fileoff, static_cast<size_t>(seg.filesize));
                    }
                    if (std::strncmp(seg.segname, "__TEXT", 6) == 0) {
                        out.load_base = va;
                    }
                    out.min_va = std::min(out.min_va, va);
                    out.max_va = std::max(out.max_va, va + seg.vmsize);
                }
            }
        } else if (lc.cmd == kLcSegment) {
            SegmentCommand32 seg{};
            if (read_pod(img, slice_len, cmd_off, seg)) {
                if (std::strncmp(seg.segname, "__PAGEZERO", 10) != 0 && seg.vmsize > 0) {
                    uint64_t va = static_cast<uint64_t>(seg.vmaddr) + slide;
                    uint8_t prot = vm_prot_to_mmu(seg.initprot);
                    if (!mmu.map(va, seg.vmsize, prot)) {
                        if (err) *err = "Failed to map 32-bit segment";
                        return false;
                    }
                    if (seg.filesize > 0 && seg.fileoff + seg.filesize <= slice_len) {
                        mmu.write(va, img + seg.fileoff, static_cast<size_t>(seg.filesize));
                    }
                    if (std::strncmp(seg.segname, "__TEXT", 6) == 0) {
                        out.load_base = va;
                    }
                    out.min_va = std::min(out.min_va, va);
                    out.max_va = std::max(out.max_va, va + seg.vmsize);
                }
            }
        } else if (lc.cmd == kLcMain) {
            EntryPointCommand ep{};
            if (read_pod(img, slice_len, cmd_off, ep)) {
                entry_fileoff = ep.entryoff;
                out.stack_size = ep.stacksize;
                has_lc_main = true;
            }
        } else if (lc.cmd == kLcLoadDylinker && lc.cmdsize > 12) {
            uint32_t str_off = 0;
            read_pod(img, slice_len, cmd_off + 8, str_off);
            if (str_off < lc.cmdsize && cmd_off + str_off < slice_len) {
                const char* s = reinterpret_cast<const char*>(img + cmd_off + str_off);
                size_t max_n = lc.cmdsize - str_off;
                size_t len = strnlen(s, max_n);
                out.dylinker.assign(s, len);
            }
        } else if (lc.cmd == kLcUnixThread) {
            // ARM64 thread state: flavor=6, count=68, pc at offset +8 + 8 + 32*8 = +272
            // ARM32 thread state: flavor=1, count=17, pc at offset +8 + 8 + 15*4 = +76
            if (is64 && lc.cmdsize >= 280) {
                uint64_t pc = 0;
                read_pod(img, slice_len, cmd_off + 8 + 8 + 32 * 8, pc);
                out.entry_pc = pc + slide;
            } else if (!is64 && lc.cmdsize >= 80) {
                uint32_t pc = 0;
                read_pod(img, slice_len, cmd_off + 8 + 8 + 15 * 4, pc);
                out.entry_pc = static_cast<uint64_t>(pc) + slide;
            }
        }

        cmd_off += lc.cmdsize;
    }

    if (has_lc_main) {
        out.entry_pc = out.load_base + entry_fileoff;
    }

    CINNA_LOGI("loader", "Loaded %s Mach-O base=0x%llx entry=0x%llx dylinker='%s'",
               guest_arch_name(out.arch),
               static_cast<unsigned long long>(out.load_base),
               static_cast<unsigned long long>(out.entry_pc),
               out.dylinker.c_str());
    return true;
}

bool load_macho_file(mem::SoftMMU& mmu,
                     const std::string& host_path,
                     GuestArch preferred_arch,
                     uint64_t slide,
                     LoadedImage& out,
                     std::string* err) {
    std::ifstream f(host_path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (err) *err = "Cannot open file: " + host_path;
        return false;
    }
    auto sz = f.tellg();
    if (sz <= 0) {
        if (err) *err = "Empty file: " + host_path;
        return false;
    }
    f.seekg(0);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    f.read(reinterpret_cast<char*>(buf.data()), sz);
    return load_macho_bytes(mmu, buf, preferred_arch, slide, out, err);
}

uint64_t build_initial_stack(mem::SoftMMU& mmu,
                             uint64_t stack_top,
                             bool is_64_ptr,
                             uint64_t mh_va,
                             const std::vector<std::string>& argv,
                             const std::vector<std::string>& envp,
                             const std::vector<std::string>& apple) {
    uint64_t sp = stack_top & ~15ULL;

    auto push_str = [&](const std::string& s) -> uint64_t {
        size_t len = s.size() + 1;
        sp -= len;
        mmu.write(sp, s.c_str(), len);
        return sp;
    };

    std::vector<uint64_t> apple_ptrs, env_ptrs, arg_ptrs;
    for (const auto& s : apple) apple_ptrs.push_back(push_str(s));
    for (const auto& s : envp)  env_ptrs.push_back(push_str(s));
    for (const auto& s : argv)  arg_ptrs.push_back(push_str(s));

    sp &= ~15ULL;
    const size_t ptr_sz = is_64_ptr ? 8 : 4;
    auto push_ptr = [&](uint64_t v) {
        sp -= ptr_sz;
        if (is_64_ptr) mmu.w64(sp, v);
        else           mmu.w32(sp, static_cast<uint32_t>(v));
    };

    // Layout from high to low: apple[], NULL, envp[], NULL, argv[], NULL, argc, mh_va
    push_ptr(0);
    for (auto it = apple_ptrs.rbegin(); it != apple_ptrs.rend(); ++it) push_ptr(*it);
    push_ptr(0);
    for (auto it = env_ptrs.rbegin(); it != env_ptrs.rend(); ++it) push_ptr(*it);
    push_ptr(0);
    for (auto it = arg_ptrs.rbegin(); it != arg_ptrs.rend(); ++it) push_ptr(*it);
    push_ptr(argv.size());
    push_ptr(mh_va);

    return sp;
}

} // namespace cinna::loader
