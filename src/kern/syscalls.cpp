#include "kern/syscalls.h"
#include "common/log.h"

#include <chrono>
#include <cstring>
#include <vector>

namespace cinna::kern::syscalls {

namespace {

constexpr uint64_t kEperm  = 1;
constexpr uint64_t kEnoent = 2;
constexpr uint64_t kEbadf  = 9;
constexpr uint64_t kEnomem = 12;
constexpr uint64_t kEfault = 14;
constexpr uint64_t kEinval = 22;
constexpr uint64_t kEnosys = 78;

void set_ret_ok(jit::Cpu& cpu, uint64_t val) {
    cpu.set_carry(false);
    cpu.set_reg(0, val);
}

void set_ret_err(jit::Cpu& cpu, uint64_t err) {
    cpu.set_carry(true);
    cpu.set_reg(0, err);
}

uint64_t apple_mach_ticks() {
    auto ns = std::chrono::steady_clock::now().time_since_epoch().count();
    return static_cast<uint64_t>(ns) * 24 / 1000; // 24 MHz Apple Silicon timebase
}

bool handle_sysctl_by_name(Kernel& k, Task& task, const std::string& name,
                           uint64_t oldp, uint64_t oldlenp) {
    const auto& p = k.profile();
    std::string str_val;
    uint64_t int_val = 0;
    bool is_str = false;
    bool is_u32 = false;
    bool is_u64 = false;

    if (name == "hw.machine") { str_val = p.hw_machine; is_str = true; }
    else if (name == "hw.model" || name == "hw.target") { str_val = p.hw_model; is_str = true; }
    else if (name == "hw.targettype") { str_val = p.target_type; is_str = true; }
    else if (name == "kern.osversion") { str_val = p.os_build; is_str = true; }
    else if (name == "kern.osproductversion") { str_val = p.os_version; is_str = true; }
    else if (name == "kern.osrelease") { str_val = p.os_release; is_str = true; }
    else if (name == "kern.version") { str_val = p.kern_version; is_str = true; }
    else if (name == "kern.hostname") { str_val = p.hostname; is_str = true; }
    else if (name == "hw.ncpu" || name == "hw.activecpu" || name == "hw.logicalcpu") {
        int_val = p.ncpu; is_u32 = true;
    } else if (name == "hw.pagesize") {
        int_val = p.page_size; is_u32 = true;
    } else if (name == "hw.memsize") {
        int_val = static_cast<uint64_t>(p.physmem_mb) * 1024ULL * 1024ULL; is_u64 = true;
    } else {
        return false;
    }

    auto write_len = [&](uint64_t len) {
        if (!oldlenp) return;
        if (is_64bit_isa(task.arch) && !is_ilp32(task.arch)) task.mmu->w64(oldlenp, len);
        else task.mmu->w32(oldlenp, static_cast<uint32_t>(len));
    };

    if (is_str) {
        size_t need = str_val.size() + 1;
        if (oldp) task.mmu->write(oldp, str_val.c_str(), need);
        write_len(need);
        return true;
    }
    if (is_u32) {
        uint32_t v = static_cast<uint32_t>(int_val);
        if (oldp) task.mmu->w32(oldp, v);
        write_len(4);
        return true;
    }
    if (is_u64) {
        if (oldp) task.mmu->w64(oldp, int_val);
        write_len(8);
        return true;
    }
    return false;
}

} // namespace

void dispatch(Kernel& k, Task& task, Thread& thread, uint32_t svc_imm) {
    (void)svc_imm;
    auto& cpu = *thread.cpu;
    const bool a64 = is_64bit_isa(task.arch);

    // On arm64, syscall number is in x16; on arm32, r12.
    int32_t num = static_cast<int32_t>(cpu.get_reg(a64 ? 16 : 12));
    uint64_t a0 = cpu.get_reg(0);
    uint64_t a1 = cpu.get_reg(1);
    uint64_t a2 = cpu.get_reg(2);
    uint64_t a3 = cpu.get_reg(3);
    uint64_t a4 = cpu.get_reg(4);
    uint64_t a5 = cpu.get_reg(5);

    // --- Mach traps (negative numbers) ---
    if (num < 0) {
        switch (num) {
            case kMachAbsoluteTime:
            case kMachContinuousTime:
                cpu.set_reg(0, apple_mach_ticks());
                return;
            case kMachTaskSelf:
                cpu.set_reg(0, task.task_port_name);
                return;
            case kMachHostSelf:
                cpu.set_reg(0, task.host_port_name);
                return;
            case kMachThreadSelf: {
                uint32_t name = task.ports.insert_send(thread.self_port);
                cpu.set_reg(0, name);
                return;
            }
            case kMachReplyPort: {
                auto p = k.ipc().create_port("reply");
                p->receiver = &task;
                uint32_t name = task.ports.allocate_receive(p);
                cpu.set_reg(0, name);
                return;
            }
            case kMachMsgTrap:
            case kMachMsg2Trap: {
                // Minimal mach_msg_trap: send/receive message via IpcSystem
                // a0 = msg_va, a1 = option, a2 = send_size, a3 = rcv_size, a4 = rcv_name, a5 = timeout
                constexpr uint32_t kMachSendMsg = 1;
                constexpr uint32_t kMachRcvMsg  = 2;
                uint32_t option = static_cast<uint32_t>(a1);
                if (option & kMachSendMsg) {
                    uint32_t send_sz = static_cast<uint32_t>(a2);
                    if (send_sz < 24) {
                        cpu.set_reg(0, static_cast<uint64_t>(ipc::kKernInvalidArgument));
                        return;
                    }
                    auto msg = std::make_unique<ipc::Message>();
                    msg->data.resize(send_sz);
                    if (!task.mmu->read(a0, msg->data.data(), send_sz)) {
                        cpu.set_reg(0, static_cast<uint64_t>(ipc::kKernInvalidAddress));
                        return;
                    }
                    uint32_t remote_name = 0;
                    std::memcpy(&msg->bits, msg->data.data() + 0, 4);
                    std::memcpy(&remote_name, msg->data.data() + 8, 4);
                    std::memcpy(&msg->id, msg->data.data() + 20, 4);
                    msg->sender_pid = task.pid;
                    auto* entry = task.ports.lookup(remote_name);
                    if (!entry || !entry->port) {
                        cpu.set_reg(0, static_cast<uint64_t>(ipc::kSendInvalidDest));
                        return;
                    }
                    msg->dest = entry->port;
                    int32_t kr = k.ipc().send(k, task, std::move(msg));
                    if (kr != ipc::kKernSuccess) {
                        cpu.set_reg(0, static_cast<uint64_t>(kr));
                        return;
                    }
                }
                if (option & kMachRcvMsg) {
                    uint32_t rcv_name = static_cast<uint32_t>(a4);
                    auto* entry = task.ports.lookup(rcv_name);
                    if (!entry || !entry->port) {
                        cpu.set_reg(0, static_cast<uint64_t>(ipc::kRcvInvalidName));
                        return;
                    }
                    std::unique_ptr<ipc::Message> rcv_msg;
                    int timeout = (option & 0x100) ? static_cast<int>(a5) : -1;
                    int32_t kr = k.ipc().receive(entry->port, rcv_msg, timeout);
                    if (kr != ipc::kKernSuccess) {
                        cpu.set_reg(0, static_cast<uint64_t>(kr));
                        return;
                    }
                    if (rcv_msg->data.size() > a3) {
                        cpu.set_reg(0, static_cast<uint64_t>(ipc::kRcvTooLarge));
                        return;
                    }
                    task.mmu->write(a0, rcv_msg->data.data(), rcv_msg->data.size());
                }
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            }
            default:
                CINNA_LOGW("mach", "Unhandled Mach trap %d in pid=%d", num, task.pid);
                cpu.set_reg(0, static_cast<uint64_t>(ipc::kKernFailure));
                return;
        }
    }

    // --- BSD syscalls ---
    // Mask off BSD class prefix (0x2000000) if present
    int32_t bsd = num & 0xFFFF;
    switch (bsd) {
        case kSysExit:
            task.exit_status = static_cast<int>(a0 & 0xFF);
            task.exited = true;
            thread.exited = true;
            cpu.halt();
            CINNA_LOGI("bsd", "pid=%d exited with status %d", task.pid, task.exit_status);
            return;

        case kSysFork: {
            auto child = k.fork_task(task, thread);
            if (!child) {
                set_ret_err(cpu, kEnomem);
                return;
            }
            // Parent gets child PID in x0, 0 in x1
            set_ret_ok(cpu, static_cast<uint64_t>(child->pid));
            cpu.set_reg(1, 0);
            return;
        }

        case kSysRead: {
            int fd = static_cast<int>(a0);
            size_t count = static_cast<size_t>(a2);
            std::vector<uint8_t> tmp(count);
            int64_t r = k.vfs().read(fd, tmp.data(), count);
            if (r < 0) { set_ret_err(cpu, kEbadf); return; }
            if (r > 0 && !task.mmu->write(a1, tmp.data(), static_cast<size_t>(r))) {
                set_ret_err(cpu, kEfault);
                return;
            }
            set_ret_ok(cpu, static_cast<uint64_t>(r));
            return;
        }

        case kSysWrite: {
            int fd = static_cast<int>(a0);
            size_t count = static_cast<size_t>(a2);
            std::vector<uint8_t> tmp(count);
            if (count > 0 && !task.mmu->read(a1, tmp.data(), count)) {
                set_ret_err(cpu, kEfault);
                return;
            }
            int64_t w = k.vfs().write(fd, tmp.data(), count);
            if (w < 0) { set_ret_err(cpu, kEbadf); return; }
            set_ret_ok(cpu, static_cast<uint64_t>(w));
            return;
        }

        case kSysOpen: {
            std::string path = task.mmu->read_cstr(a0);
            int fd = k.vfs().open(path, static_cast<int>(a1), static_cast<int>(a2));
            if (fd < 0) { set_ret_err(cpu, kEnoent); return; }
            set_ret_ok(cpu, static_cast<uint64_t>(fd));
            return;
        }

        case kSysClose: {
            if (k.vfs().close(static_cast<int>(a0)) < 0) { set_ret_err(cpu, kEbadf); return; }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysGetpid:
            set_ret_ok(cpu, static_cast<uint64_t>(task.pid));
            return;
        case kSysGetppid:
            set_ret_ok(cpu, static_cast<uint64_t>(task.ppid));
            return;
        case kSysGetuid:
        case kSysGeteuid:
            set_ret_ok(cpu, task.uid);
            return;
        case kSysIssetugid:
            set_ret_ok(cpu, 0);
            return;

        case kSysMmap: {
            uint64_t addr = a0;
            uint64_t len = a1;
            uint8_t prot = static_cast<uint8_t>(a2 & 0x7);
            if (len == 0) { set_ret_err(cpu, kEinval); return; }
            if (addr == 0) {
                uint64_t hint = is_64bit_isa(task.arch) && !is_ilp32(task.arch)
                                    ? 0x100000000ULL : 0x10000000ULL;
                addr = task.mmu->find_free(len, hint);
            }
            if (!addr || !task.mmu->map(addr, len, prot)) {
                set_ret_err(cpu, kEnomem);
                return;
            }
            set_ret_ok(cpu, addr);
            return;
        }

        case kSysMunmap: {
            bool had_code = task.mmu->unmap(a0, a1);
            if (had_code) cpu.invalidate(a0, a1);
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysMprotect: {
            task.mmu->protect(a0, a1, static_cast<uint8_t>(a2 & 0x7));
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysSysctlByName: {
            std::string name = task.mmu->read_cstr(a0);
            if (!handle_sysctl_by_name(k, task, name, a2, a3)) {
                set_ret_err(cpu, kEnoent);
                return;
            }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysCsops: {
            // Report valid + debugged codesigning status (like iDroid/Purplish)
            constexpr uint32_t kCsValid = 0x00000001u;
            constexpr uint32_t kCsAdhoc = 0x00000002u;
            if (a2 && a3 >= 4) {
                task.mmu->w32(a2, kCsValid | kCsAdhoc);
            }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysBsdthreadReg:
            set_ret_ok(cpu, 0x40000000ULL);
            return;

        default:
            CINNA_LOGW("bsd", "Unhandled BSD syscall %d in pid=%d", bsd, task.pid);
            set_ret_err(cpu, kEnosys);
            return;
    }
}

} // namespace cinna::kern::syscalls
