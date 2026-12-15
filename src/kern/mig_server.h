#pragma once

#include "kern/ipc.h"
#include "kern/kernel.h"

#include <memory>

namespace cinna::kern::mig {

// Ported from iDroid kernel/mig.cpp:
// Host, Task, and Clock MIG KObject servers handling mach_host_self() / mach_task_self()
// requests (host_info, host_page_size, host_get_clock_service, host_get_io_main,
// task_info, task_get_special_port, task_restartable_ranges_register, mach_vm_*).
class HostKObject final : public ipc::KObject {
public:
    const char* kind() const override { return "Host"; }
    void handle(Kernel& k, Task& sender, std::unique_ptr<ipc::Message> msg) override;
};

class TaskKObject final : public ipc::KObject {
public:
    explicit TaskKObject(int32_t target_pid) : pid_(target_pid) {}
    const char* kind() const override { return "Task"; }
    void handle(Kernel& k, Task& sender, std::unique_ptr<ipc::Message> msg) override;

private:
    int32_t pid_;
};

} // namespace cinna::kern::mig
