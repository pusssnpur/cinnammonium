#include "kern/syscalls.h"
#include "common/log.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <random>
#include <thread>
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
    return static_cast<uint64_t>(ns) * 24 / 1000;
}

bool handle_sysctl_by_name(Kernel& k, Task& task, const std::string& name,
                           uint64_t oldp, uint64_t oldlenp) {
    const auto& p = k.profile();
    std::string str_val;
    uint64_t int_val = 0;
    bool is_str = false;
    bool is_u32 = false;
    bool is_u64 = false;

    if (name == "hw.machine" || name == "hw.product") { str_val = p.hw_machine; is_str = true; }
    else if (name == "hw.model" || name == "hw.target") { str_val = p.hw_model; is_str = true; }
    else if (name == "hw.targettype") { str_val = p.target_type; is_str = true; }
    else if (name == "kern.osversion") { str_val = p.os_build; is_str = true; }
    else if (name == "kern.osproductversion") { str_val = p.os_version; is_str = true; }
    else if (name == "kern.osrelease") { str_val = p.os_release; is_str = true; }
    else if (name == "kern.version") { str_val = p.kern_version; is_str = true; }
    else if (name == "kern.hostname") { str_val = p.hostname; is_str = true; }
    else if (name == "kern.ostype") { str_val = "Darwin"; is_str = true; }
    else if (name == "hw.ncpu" || name == "hw.activecpu" || name == "hw.logicalcpu" || name == "hw.physicalcpu") {
        int_val = p.ncpu; is_u32 = true;
    } else if (name == "hw.pagesize" || name == "vm.pagesize") {
        int_val = p.page_size; is_u32 = true;
    } else if (name == "hw.memsize") {
        int_val = static_cast<uint64_t>(p.physmem_mb) * 1024ULL * 1024ULL; is_u64 = true;
    } else if (name == "hw.arm64" || name == "hw.optional.arm64") {
        int_val = is_64bit_isa(task.arch) ? 1 : 0; is_u32 = true;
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
    const bool ptr64 = a64 && !is_ilp32(task.arch);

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
            case kMachThreadSelf:
                cpu.set_reg(0, task.ports.insert_send(thread.self_port));
                return;
            case kMachReplyPort: {
                auto p = k.ipc().create_port("reply");
                p->receiver = &task;
                cpu.set_reg(0, task.ports.allocate_receive(p));
                return;
            }
            case kMachVmAllocateTrap: {
                // (target, addr_out*, size, flags)
                uint64_t len = a2;
                uint64_t hint = ptr64 ? 0x100000000ULL : 0x10000000ULL;
                uint64_t va = task.mmu->find_free(len, hint);
                if (!va || !task.mmu->map(va, len, mem::PROT_R | mem::PROT_W)) {
                    cpu.set_reg(0, static_cast<uint64_t>(ipc::kKernInvalidAddress));
                    return;
                }
                if (ptr64) task.mmu->w64(a1, va);
                else       task.mmu->w32(a1, static_cast<uint32_t>(va));
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            }
            case kMachVmDeallocateTrap: {
                if (task.mmu->unmap(a1, a2)) cpu.invalidate(a1, a2);
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            }
            case kMachVmProtectTrap:
                task.mmu->protect(a1, a2, static_cast<uint8_t>(a4 & 0x7));
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            case kMachPortAllocateTrap: {
                auto p = k.ipc().create_port("user_port");
                p->receiver = &task;
                uint32_t name = task.ports.allocate_receive(p);
                task.mmu->w32(a2, name);
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            }
            case kMachPortDeallocateTrap:
                task.ports.deallocate(static_cast<uint32_t>(a1));
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            case kMachPortModRefsTrap:
            case kMachPortInsertRightTrap:
            case kMachSemaphoreSignalTrap:
            case kMachSemaphoreWaitTrap:
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            case kMachSwtchPri:
            case kMachThreadSwitch:
                std::this_thread::yield();
                cpu.set_reg(0, ipc::kKernSuccess);
                return;
            case kMachMsgTrap:
            case kMachMsg2Trap: {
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
            if (!child) { set_ret_err(cpu, kEnomem); return; }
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

        case kSysClose:
            if (k.vfs().close(static_cast<int>(a0)) < 0) { set_ret_err(cpu, kEbadf); return; }
            set_ret_ok(cpu, 0);
            return;

        case kSysAccess: {
            std::string path = task.mmu->read_cstr(a0);
            std::string host_path = k.vfs().resolve_path(path, false);
            if (!std::filesystem::exists(host_path)) { set_ret_err(cpu, kEnoent); return; }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysGetpid:  set_ret_ok(cpu, static_cast<uint64_t>(task.pid)); return;
        case kSysGetppid: set_ret_ok(cpu, static_cast<uint64_t>(task.ppid)); return;
        case kSysGetuid:
        case kSysGeteuid: set_ret_ok(cpu, task.uid); return;
        case kSysGetgid:
        case kSysGetegid: set_ret_ok(cpu, task.gid); return;
        case kSysIssetugid: set_ret_ok(cpu, 0); return;
        case kSysThreadSelfid: set_ret_ok(cpu, thread.tid); return;

        case kSysReadlink:
            set_ret_err(cpu, kEinval);
            return;

        case kSysPread: {
            int fd = static_cast<int>(a0);
            size_t count = static_cast<size_t>(a2);
            uint64_t off = a3;
            std::vector<uint8_t> tmp(count);
            int64_t r = k.vfs().pread(fd, tmp.data(), count, off);
            if (r < 0) { set_ret_err(cpu, kEbadf); return; }
            if (r > 0 && !task.mmu->write(a1, tmp.data(), static_cast<size_t>(r))) {
                set_ret_err(cpu, kEfault);
                return;
            }
            set_ret_ok(cpu, static_cast<uint64_t>(r));
            return;
        }

        case kSysStat64:
        case kSysLstat64: {
            std::string path = task.mmu->read_cstr(a0);
            std::string host = k.vfs().resolve_path(path, false);
            std::error_code ec;
            if (!std::filesystem::exists(host, ec)) { set_ret_err(cpu, kEnoent); return; }
            std::vector<uint8_t> st(144, 0);
            bool is_dir = std::filesystem::is_directory(host, ec);
            uint32_t mode = is_dir ? 0040755u : 0100755u;
            uint64_t sz = is_dir ? 0 : std::filesystem::file_size(host, ec);
            std::memcpy(st.data() + 4, &mode, 2);
            std::memcpy(st.data() + 96, &sz, 8);
            if (a1) task.mmu->write(a1, st.data(), st.size());
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysFstat64: {
            uint64_t sz = 0;
            if (!k.vfs().fstat_size(static_cast<int>(a0), &sz)) {
                set_ret_err(cpu, kEbadf);
                return;
            }
            std::vector<uint8_t> st(144, 0);
            uint32_t mode = 0100755u;
            std::memcpy(st.data() + 4, &mode, 2);
            std::memcpy(st.data() + 96, &sz, 8);
            if (a1) task.mmu->write(a1, st.data(), st.size());
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysPosixSpawn: {
            std::string path = task.mmu->read_cstr(a1);
            std::vector<std::string> argv_vec;
            if (a4) {
                for (size_t i = 0; i < 64; ++i) {
                    bool ok = false;
                    uint64_t ptr = ptr64 ? task.mmu->r64(a4 + i * 8, &ok)
                                         : task.mmu->r32(a4 + i * 4, &ok);
                    if (!ok || !ptr) break;
                    argv_vec.push_back(task.mmu->read_cstr(ptr));
                }
            }
            std::string err;
            auto child = k.spawn_file(path, argv_vec, {}, &err);
            if (!child) {
                CINNA_LOGW("bsd", "posix_spawn(%s) failed: %s", path.c_str(), err.c_str());
                set_ret_err(cpu, kEnoent);
                return;
            }
            if (a0) task.mmu->w32(a0, static_cast<uint32_t>(child->pid));
            std::thread([&k, child]() { k.run_task_blocking(*child); }).detach();
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysMmap: {
            uint64_t addr = a0;
            uint64_t len = a1;
            uint8_t prot = static_cast<uint8_t>(a2 & 0x7);
            uint32_t flags = static_cast<uint32_t>(a3);
            int fd = static_cast<int>(static_cast<int32_t>(a4));
            uint64_t off = a5;
            if (len == 0) { set_ret_err(cpu, kEinval); return; }
            if (addr == 0) {
                addr = task.mmu->find_free(len, ptr64 ? 0x100000000ULL : 0x10000000ULL);
            }
            if (!addr || !task.mmu->map(addr, len, prot | mem::PROT_W)) {
                set_ret_err(cpu, kEnomem);
                return;
            }
            if ((flags & 0x1000u /* MAP_ANON */) == 0 && fd >= 0) {
                std::vector<uint8_t> buf(len);
                int64_t r = k.vfs().pread(fd, buf.data(), len, off);
                if (r > 0) task.mmu->write(addr, buf.data(), static_cast<size_t>(r));
            }
            task.mmu->protect(addr, len, prot);
            set_ret_ok(cpu, addr);
            return;
        }

        case kSysMunmap:
            if (task.mmu->unmap(a0, a1)) cpu.invalidate(a0, a1);
            set_ret_ok(cpu, 0);
            return;

        case kSysMprotect:
            task.mmu->protect(a0, a1, static_cast<uint8_t>(a2 & 0x7));
            set_ret_ok(cpu, 0);
            return;

        case kSysSysctlByName: {
            std::string name = task.mmu->read_cstr(a0);
            if (!handle_sysctl_by_name(k, task, name, a2, a3)) {
                set_ret_err(cpu, kEnoent);
                return;
            }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysSharedRegionCheckNp: {
            uint64_t base = k.profile().shared_cache_base;
            if (a0) {
                if (ptr64) task.mmu->w64(a0, base);
                else       task.mmu->w32(a0, static_cast<uint32_t>(base));
            }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysCsrctl:
            // macOS SIP check: report permissive SIP state so macOS userland runs unrestricted
            set_ret_ok(cpu, 0);
            return;

        case kSysProcInfo: {
            // proc_info(callnum, pid, flavor, arg, buffer, buffersize)
            uint32_t flavor = static_cast<uint32_t>(a2);
            if (flavor == 11 /* PROC_PIDPATHINFO */ && a4 && a5 > 0) {
                std::string p = task.exe_path.empty() ? "/usr/bin/app" : task.exe_path;
                size_t n = std::min<size_t>(p.size() + 1, static_cast<size_t>(a5));
                task.mmu->write(a4, p.c_str(), n);
                set_ret_ok(cpu, n - 1);
                return;
            }
            if (a4 && a5 > 0) {
                std::vector<uint8_t> zeros(static_cast<size_t>(a5), 0);
                task.mmu->write(a4, zeros.data(), zeros.size());
                set_ret_ok(cpu, a5);
                return;
            }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysCsops: {
            constexpr uint32_t kCsValid = 0x00000001u;
            constexpr uint32_t kCsAdhoc = 0x00000002u;
            if (a2 && a3 >= 4) task.mmu->w32(a2, kCsValid | kCsAdhoc);
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysGetentropy: {
            size_t len = std::min<size_t>(static_cast<size_t>(a1), 256);
            std::vector<uint8_t> rnd(len);
            std::random_device rd;
            for (size_t i = 0; i < len; ++i) rnd[i] = static_cast<uint8_t>(rd());
            if (!task.mmu->write(a0, rnd.data(), len)) { set_ret_err(cpu, kEfault); return; }
            set_ret_ok(cpu, 0);
            return;
        }

        case kSysKqueue:
            set_ret_ok(cpu, 10); // Virtual kqueue fd
            return;
        case kSysKevent:
        case kSysKevent64:
        case kSysKeventQos:
            set_ret_ok(cpu, 0);
            return;

        case kSysBsdthreadReg:
            set_ret_ok(cpu, 0x40000000ULL);
            return;
        case kSysWorkqOpen:
        case kSysWorkqKernreturn:
        case kSysBsdthreadCtl:
        case kSysPsynchMutexWait:
        case kSysPsynchMutexDrop:
        case kSysPsynchCvBroad:
        case kSysPsynchCvSignal:
        case kSysPsynchCvWait:
        case kSysFcntl:
        case kSysIoctl:
            set_ret_ok(cpu, 0);
            return;

        default:
            CINNA_LOGW("bsd", "Unhandled BSD syscall %d in pid=%d", bsd, task.pid);
            set_ret_err(cpu, kEnosys);
            return;
    }
}

} // namespace cinna::kern::syscalls
