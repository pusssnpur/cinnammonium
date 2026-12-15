#pragma once

#include "common/types.h"
#include "jit/cpu.h"
#include "jit/jit_wx.h"
#include "kern/iokit.h"
#include "kern/ipc.h"
#include "kern/vfs.h"
#include "loader/macho.h"
#include "mem/soft_mmu.h"
#include "profile/profile.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cinna::kern {

struct Thread {
    uint64_t tid = 0;
    std::unique_ptr<jit::Cpu> cpu;
    ipc::PortRef self_port;
    bool exited = false;
};

struct Task {
    int32_t pid = 0;
    int32_t ppid = 0;
    uint32_t uid = 501; // mobile / user
    uint32_t gid = 501;
    std::string exe_path;
    GuestArch arch = GuestArch::ARM64e;
    std::unique_ptr<mem::SoftMMU> mmu;
    ipc::PortSpace ports;
    ipc::PortRef task_port;
    uint32_t task_port_name = 0;
    uint32_t host_port_name = 0;
    uint32_t bootstrap_port_name = 0;
    std::vector<std::unique_ptr<Thread>> threads;
    int exit_status = 0;
    bool exited = false;
};

// Purplish/iDroid-inspired Usermode XNU Kernel.
// Cuts out the real XNU kernel and runs unmodified watchOS, iOS, iPadOS, and macOS
// userland binaries inside a single iOS app process using SoftMMU + JIT.
class Kernel {
public:
    explicit Kernel(const profile::DeviceProfile& prof);
    ~Kernel();

    const profile::DeviceProfile& profile() const { return profile_; }
    ipc::IpcSystem& ipc() { return ipc_; }
    iokit::IOKitRegistry& iokit() { return iokit_; }
    vfs::Vfs& vfs() { return vfs_; }
    jit::JitRegion& jit_region() { return jit_region_; }

    // Create a new task from raw Mach-O bytes (great for tests & direct binary execution).
    std::shared_ptr<Task> spawn_bytes(const std::string& exe_name,
                                      const std::vector<uint8_t>& macho_bytes,
                                      const std::vector<std::string>& argv,
                                      const std::vector<std::string>& envp = {},
                                      std::string* err = nullptr);

    // Create a new task from a Mach-O file inside the guest rootfs.
    std::shared_ptr<Task> spawn_file(const std::string& guest_path,
                                     const std::vector<std::string>& argv,
                                     const std::vector<std::string>& envp = {},
                                     std::string* err = nullptr);

    // Fork an existing task (COW SoftMMU clone, single-process multi-task).
    std::shared_ptr<Task> fork_task(Task& parent, Thread& caller_thread);

    // Run a task's main thread until it exits or faults. Returns exit_status.
    int run_task_blocking(Task& task);

    // Syscall / Mach trap entry called directly from JIT `on_svc`.
    void handle_svc(Task& task, Thread& thread, uint32_t imm);

    // Populate guest commpage (timebase, ncpu, cache line size, page shift).
    void install_commpage(Task& task);

    std::shared_ptr<Task> find_task(int32_t pid);

    ipc::PortRef host_port() const { return host_port_; }
    ipc::PortRef bootstrap_port() const { return bootstrap_port_; }

private:
    std::unique_ptr<jit::Cpu> create_cpu(mem::SoftMMU& mmu, GuestArch arch);
    void wire_cpu_callbacks(Task& task, Thread& thread);

    profile::DeviceProfile profile_;
    jit::JitRegion jit_region_;
    ipc::IpcSystem ipc_;
    iokit::IOKitRegistry iokit_;
    vfs::Vfs vfs_;

    ipc::PortRef host_port_;
    ipc::PortRef bootstrap_port_;

    std::mutex tasks_mu_;
    int32_t next_pid_ = 1; // PID 1 = launchd
    uint64_t next_tid_ = 100;
    std::unordered_map<int32_t, std::shared_ptr<Task>> tasks_;
};

} // namespace cinna::kern
