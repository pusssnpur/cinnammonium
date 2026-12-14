#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

namespace cinna {

enum class OsFamily : uint8_t {
    iOS = 0,
    iPadOS = 1,
    watchOS = 2,
    macOS = 3,
};

enum class GuestArch : uint8_t {
    ARMv7 = 0,     // 32-bit legacy iOS / iPadOS (armv7, armv7s)
    ARMv7k = 1,    // 32-bit watchOS (Apple Watch S0-S3)
    ARM64_32 = 2,  // 64-bit ISA with 32-bit pointers (ILP32 watchOS S4+)
    ARM64 = 3,     // 64-bit iOS / iPadOS / macOS / modern watchOS
    ARM64e = 4,    // 64-bit with PAC (stripped/emulated in JIT)
};

enum class ExecutionMode : uint8_t {
    UsermodeXNU = 0,   // Purplish/iDroid-style: cut out XNU kernel, run real userland + dyld via JIT
    FullSystemVM = 1,  // Henge-style: boot full XNU kernelcache on vmapple hardware (macOS)
};

inline const char* os_family_name(OsFamily f) {
    switch (f) {
        case OsFamily::iOS:     return "iOS";
        case OsFamily::iPadOS:  return "iPadOS";
        case OsFamily::watchOS: return "watchOS";
        case OsFamily::macOS:   return "macOS";
    }
    return "unknown";
}

inline const char* guest_arch_name(GuestArch a) {
    switch (a) {
        case GuestArch::ARMv7:    return "armv7";
        case GuestArch::ARMv7k:   return "armv7k";
        case GuestArch::ARM64_32: return "arm64_32";
        case GuestArch::ARM64:    return "arm64";
        case GuestArch::ARM64e:   return "arm64e";
    }
    return "unknown";
}

inline bool is_64bit_isa(GuestArch a) {
    return a == GuestArch::ARM64 || a == GuestArch::ARM64e || a == GuestArch::ARM64_32;
}

inline bool is_ilp32(GuestArch a) {
    return a == GuestArch::ARM64_32;
}

} // namespace cinna
