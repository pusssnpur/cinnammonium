#pragma once

#include "common/types.h"
#include "mem/soft_mmu.h"

#include <cstdint>
#include <string>
#include <vector>

namespace cinna::loader {

// Mach-O constants
constexpr uint32_t kMhMagic     = 0xFEEDFACEu;
constexpr uint32_t kMhMagic64   = 0xFEEDFACFu;
constexpr uint32_t kFatMagic    = 0xCAFEBABEu;
constexpr uint32_t kFatCigam    = 0xBEBAFECA;

constexpr uint32_t kCpuTypeArm     = 12;
constexpr uint32_t kCpuTypeArm64   = 0x0100000Cu;
constexpr uint32_t kCpuTypeArm6432 = 0x0200000Cu; // watchOS ILP32

constexpr uint32_t kLcSegment      = 0x01;
constexpr uint32_t kLcUnixThread   = 0x05;
constexpr uint32_t kLcLoadDylinker = 0x0E;
constexpr uint32_t kLcSegment64    = 0x19;
constexpr uint32_t kLcMain         = 0x80000028u;

struct LoadedImage {
    bool is_64 = true;
    GuestArch arch = GuestArch::ARM64e;
    uint64_t load_base = 0;       // __TEXT base address in guest VA
    uint64_t slide = 0;
    uint64_t entry_pc = 0;        // Entry point VA (if LC_MAIN or LC_UNIXTHREAD)
    uint64_t stack_size = 0;
    std::string dylinker;         // e.g. "/usr/lib/dyld" if LC_LOAD_DYLINKER present
    uint64_t min_va = UINT64_MAX;
    uint64_t max_va = 0;
};

// Load a thin or fat Mach-O binary from raw bytes into SoftMMU.
bool load_macho_bytes(mem::SoftMMU& mmu,
                      const std::vector<uint8_t>& data,
                      GuestArch preferred_arch,
                      uint64_t slide,
                      LoadedImage& out,
                      std::string* err = nullptr);

// Load a Mach-O binary from a host filesystem path.
bool load_macho_file(mem::SoftMMU& mmu,
                     const std::string& host_path,
                     GuestArch preferred_arch,
                     uint64_t slide,
                     LoadedImage& out,
                     std::string* err = nullptr);

// Build an XNU-compatible initial stack (mach_header*, argc, argv[], NULL, envp[], NULL, apple[], NULL).
uint64_t build_initial_stack(mem::SoftMMU& mmu,
                             uint64_t stack_top,
                             bool is_64_ptr,
                             uint64_t mh_va,
                             const std::vector<std::string>& argv,
                             const std::vector<std::string>& envp,
                             const std::vector<std::string>& apple);

} // namespace cinna::loader
