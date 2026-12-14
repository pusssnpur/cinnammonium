#pragma once

#include "kern/kernel.h"
#include <cstdint>

namespace cinna::kern::syscalls {

// Darwin/XNU BSD syscall numbers (unified across watchOS, iOS, iPadOS, macOS).
constexpr int32_t kSysExit        = 1;
constexpr int32_t kSysFork        = 2;
constexpr int32_t kSysRead        = 3;
constexpr int32_t kSysWrite       = 4;
constexpr int32_t kSysOpen        = 5;
constexpr int32_t kSysClose       = 6;
constexpr int32_t kSysGetpid      = 20;
constexpr int32_t kSysGetuid      = 24;
constexpr int32_t kSysGeteuid     = 25;
constexpr int32_t kSysGetppid     = 39;
constexpr int32_t kSysMunmap      = 73;
constexpr int32_t kSysMprotect    = 74;
constexpr int32_t kSysIssetugid   = 327;
constexpr int32_t kSysMmap        = 197;
constexpr int32_t kSysSysctl      = 202;
constexpr int32_t kSysCsops       = 169;
constexpr int32_t kSysSysctlByName= 274;
constexpr int32_t kSysBsdthreadReg= 366;

// Mach traps (negative syscall numbers in x16 on arm64, r12 on arm32)
constexpr int32_t kMachAbsoluteTime = -3;
constexpr int32_t kMachContinuousTime = -4;
constexpr int32_t kMachReplyPort    = -26;
constexpr int32_t kMachThreadSelf   = -27;
constexpr int32_t kMachTaskSelf     = -28;
constexpr int32_t kMachHostSelf     = -29;
constexpr int32_t kMachMsgTrap      = -31;
constexpr int32_t kMachMsg2Trap     = -47;

// Dispatch a Darwin BSD syscall or Mach trap from guest CPU state.
void dispatch(Kernel& k, Task& task, Thread& thread, uint32_t svc_imm);

} // namespace cinna::kern::syscalls
