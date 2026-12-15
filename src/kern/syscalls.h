#pragma once

#include "kern/kernel.h"
#include <cstdint>

namespace cinna::kern::syscalls {

// Darwin/XNU BSD syscall numbers (unified across macOS, watchOS, iOS, iPadOS).
constexpr int32_t kSysExit                = 1;
constexpr int32_t kSysFork                = 2;
constexpr int32_t kSysRead                = 3;
constexpr int32_t kSysWrite               = 4;
constexpr int32_t kSysOpen                = 5;
constexpr int32_t kSysClose               = 6;
constexpr int32_t kSysGetpid              = 20;
constexpr int32_t kSysGetuid              = 24;
constexpr int32_t kSysGeteuid             = 25;
constexpr int32_t kSysAccess              = 33;
constexpr int32_t kSysGetppid             = 39;
constexpr int32_t kSysDup                 = 41;
constexpr int32_t kSysGetegid             = 43;
constexpr int32_t kSysGetgid              = 47;
constexpr int32_t kSysIoctl               = 54;
constexpr int32_t kSysReadlink            = 58;
constexpr int32_t kSysMunmap              = 73;
constexpr int32_t kSysMprotect            = 74;
constexpr int32_t kSysDup2                = 90;
constexpr int32_t kSysFcntl               = 92;
constexpr int32_t kSysPread               = 153;
constexpr int32_t kSysPwrite              = 154;
constexpr int32_t kSysCsops               = 169;
constexpr int32_t kSysMmap                = 197;
constexpr int32_t kSysLseek               = 199;
constexpr int32_t kSysSysctl              = 202;
constexpr int32_t kSysPosixSpawn          = 244;
constexpr int32_t kSysSysctlByName        = 274;
constexpr int32_t kSysSharedRegionCheckNp = 294;
constexpr int32_t kSysPsynchMutexWait     = 301;
constexpr int32_t kSysPsynchMutexDrop     = 302;
constexpr int32_t kSysPsynchCvBroad       = 303;
constexpr int32_t kSysPsynchCvSignal      = 304;
constexpr int32_t kSysPsynchCvWait        = 305;
constexpr int32_t kSysIssetugid           = 327;
constexpr int32_t kSysProcInfo            = 336;
constexpr int32_t kSysStat64              = 338;
constexpr int32_t kSysFstat64             = 339;
constexpr int32_t kSysLstat64             = 340;
constexpr int32_t kSysKqueue              = 362;
constexpr int32_t kSysKevent              = 363;
constexpr int32_t kSysBsdthreadReg        = 366;
constexpr int32_t kSysWorkqOpen           = 367;
constexpr int32_t kSysWorkqKernreturn     = 368;
constexpr int32_t kSysKevent64            = 369;
constexpr int32_t kSysThreadSelfid        = 372;
constexpr int32_t kSysKeventQos           = 374;
constexpr int32_t kSysBsdthreadCtl        = 478;
constexpr int32_t kSysCsrctl              = 483; // macOS SIP check
constexpr int32_t kSysGetentropy          = 500;

// Mach traps (negative syscall numbers in x16 on arm64, r12 on arm32)
constexpr int32_t kMachAbsoluteTime           = -3;
constexpr int32_t kMachContinuousTime         = -4;
constexpr int32_t kMachVmAllocateTrap         = -10;
constexpr int32_t kMachVmDeallocateTrap       = -12;
constexpr int32_t kMachVmProtectTrap          = -14;
constexpr int32_t kMachPortAllocateTrap       = -16;
constexpr int32_t kMachPortDeallocateTrap     = -18;
constexpr int32_t kMachPortModRefsTrap        = -19;
constexpr int32_t kMachPortInsertRightTrap    = -21;
constexpr int32_t kMachReplyPort              = -26;
constexpr int32_t kMachThreadSelf             = -27;
constexpr int32_t kMachTaskSelf               = -28;
constexpr int32_t kMachHostSelf               = -29;
constexpr int32_t kMachMsgTrap                = -31;
constexpr int32_t kMachSemaphoreSignalTrap    = -33;
constexpr int32_t kMachSemaphoreWaitTrap      = -36;
constexpr int32_t kMachMsg2Trap               = -47;
constexpr int32_t kMachSwtchPri               = -59;
constexpr int32_t kMachThreadSwitch           = -61;

// Dispatch a Darwin BSD syscall or Mach trap from guest CPU state.
void dispatch(Kernel& k, Task& task, Thread& thread, uint32_t svc_imm);

} // namespace cinna::kern::syscalls
