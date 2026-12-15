#include "kern/kernel.h"
#include "common/log.h"
#include "jit/arm32_jit.h"
#include "jit/arm64_jit.h"
#include "kern/mig_server.h"
#include "kern/syscalls.h"
#include "loader/shared_cache.h"

namespace cinna::kern {

Kernel::Kernel(const profile::DeviceProfile& prof) : profile_(prof) {
    jit::JitWxManager::install_ios_trap_handler();
    // Allocate a modest JIT region for usermode blocks (scales up to 512MB–1GB on iOS)
    jit_region_ = jit::JitWxManager::allocate(16ULL * 1024 * 1024);

    host_port_ = ipc_.create_port("host", std::make_shared<mig::HostKObject>());
    bootstrap_port_ = ipc_.create_port("bootstrap");
    iokit_.populate_for_profile(profile_);

    CINNA_LOGI("kernel", "Initialized Usermode XNU Kernel for %s (%s, %s, page=%u KB)",
               os_family_name(profile_.os_family),
               profile_.hw_machine.c_str(),
               guest_arch_name(profile_.arch),
               profile_.page_size / 1024);
}

Kernel::~Kernel() {
    jit::JitWxManager::release(jit_region_);
}

std::unique_ptr<jit::Cpu> Kernel::create_cpu(mem::SoftMMU& mmu, GuestArch arch) {
    if (is_64bit_isa(arch)) {
        return std::make_unique<jit::Arm64Jit>(mmu, arch, &jit_region_);
    }
    return std::make_unique<jit::Arm32Jit>(mmu, arch, &jit_region_);
}

void Kernel::wire_cpu_callbacks(Task& task, Thread& thread) {
    thread.cpu->on_svc = [this, &task, &thread](uint32_t imm) {
        this->handle_svc(task, thread, imm);
    };
    thread.cpu->on_fault = [&task, &thread](uint64_t pc, uint64_t addr, const char* reason) {
        CINNA_LOGE("kernel", "Fault in pid=%d tid=%llu at pc=0x%llx addr=0x%llx (%s)",
                   task.pid,
                   static_cast<unsigned long long>(thread.tid),
                   static_cast<unsigned long long>(pc),
                   static_cast<unsigned long long>(addr),
                   reason ? reason : "unknown");
        task.exit_status = -11;
        task.exited = true;
        thread.exited = true;
    };
}

void Kernel::install_commpage(Task& task) {
    // Map commpage RO & RW pages if within the task's VA limit
    if (profile_.commpage_ro + profile_.page_size <= task.mmu->va_limit()) {
        task.mmu->map(profile_.commpage_ro, profile_.page_size, mem::PROT_R);
        // XNU commpage signature & ncpu/page_shift fields
        task.mmu->write(profile_.commpage_ro, "commpage 64-bit", 15);
        task.mmu->w8(profile_.commpage_ro + 0x22, static_cast<uint8_t>(profile_.ncpu));
        task.mmu->w8(profile_.commpage_ro + 0x25, static_cast<uint8_t>(task.mmu->page_shift()));
    }
}

std::shared_ptr<Task> Kernel::spawn_bytes(const std::string& exe_name,
                                          const std::vector<uint8_t>& macho_bytes,
                                          const std::vector<std::string>& argv,
                                          const std::vector<std::string>& envp,
                                          std::string* err) {
    auto task = std::make_shared<Task>();
    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        task->pid = next_pid_++;
    }
    task->exe_path = exe_name;
    task->arch = profile_.arch;
    task->mmu = std::make_unique<mem::SoftMMU>(profile_.page_size, profile_.guest_va_limit);

    loader::LoadedImage img;
    if (!loader::load_macho_bytes(*task->mmu, macho_bytes, profile_.arch, 0, img, err)) {
        return nullptr;
    }
    task->arch = img.arch;

    // Setup Mach ports for task
    task->task_port = ipc_.create_port("task:" + exe_name, std::make_shared<mig::TaskKObject>(task->pid));
    task->task_port_name = task->ports.insert_send(task->task_port);
    task->host_port_name = task->ports.insert_send(host_port_);
    task->bootstrap_port_name = task->ports.insert_send(bootstrap_port_);

    install_commpage(*task);

    // Allocate guest stack (2 MB)
    constexpr uint64_t kStackSize = 2ULL * 1024 * 1024;
    uint64_t stack_hint = (is_64bit_isa(task->arch) && !is_ilp32(task->arch))
                              ? 0x16FC00000ULL : 0x2FC00000ULL;
    uint64_t stack_base = task->mmu->find_free(kStackSize, stack_hint);
    if (!stack_base || !task->mmu->map(stack_base, kStackSize, mem::PROT_R | mem::PROT_W)) {
        if (err) *err = "Failed to allocate guest stack";
        return nullptr;
    }
    uint64_t stack_top = stack_base + kStackSize;

    std::vector<std::string> eff_argv = argv.empty() ? std::vector<std::string>{exe_name} : argv;
    std::vector<std::string> apple = {"executable_path=" + exe_name};
    bool is_64_ptr = is_64bit_isa(task->arch) && !is_ilp32(task->arch);
    uint64_t initial_sp = loader::build_initial_stack(
        *task->mmu, stack_top, is_64_ptr, img.load_base, eff_argv, envp, apple);

    // Create main thread
    auto th = std::make_unique<Thread>();
    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        th->tid = next_tid_++;
    }
    th->self_port = ipc_.create_port("thread:" + std::to_string(th->tid));
    th->cpu = create_cpu(*task->mmu, task->arch);

    if (is_64bit_isa(task->arch)) {
        th->cpu->set_reg(31, initial_sp); // SP
        th->cpu->set_reg(32, img.entry_pc); // PC
    } else {
        th->cpu->set_reg(13, initial_sp); // SP
        th->cpu->set_reg(15, img.entry_pc); // PC
    }
    wire_cpu_callbacks(*task, *th);
    task->threads.push_back(std::move(th));

    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        tasks_[task->pid] = task;
    }
    return task;
}

std::shared_ptr<Task> Kernel::spawn_file(const std::string& guest_path,
                                         const std::vector<std::string>& argv,
                                         const std::vector<std::string>& envp,
                                         std::string* err) {
    std::string host_path = vfs_.resolve_path(guest_path, false);
    loader::LoadedImage img;
    auto task = std::make_shared<Task>();
    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        task->pid = next_pid_++;
    }
    task->exe_path = guest_path;
    task->arch = profile_.arch;
    task->mmu = std::make_unique<mem::SoftMMU>(profile_.page_size, profile_.guest_va_limit);

    if (!loader::load_macho_file(*task->mmu, host_path, profile_.arch, 0, img, err)) {
        return nullptr;
    }
    task->arch = img.arch;
    uint64_t entry_pc = img.entry_pc;

    if (!img.dylinker.empty()) {
        std::string dyld_host = vfs_.resolve_path(img.dylinker, false);
        loader::LoadedImage dyld_img;
        std::string dyld_err;
        if (loader::load_macho_file(*task->mmu, dyld_host, profile_.arch, 0x104000000ULL, dyld_img, &dyld_err)) {
            entry_pc = dyld_img.entry_pc;
            CINNA_LOGI("kernel", "Loaded dylinker %s at 0x%llx (entry=0x%llx)",
                       img.dylinker.c_str(),
                       static_cast<unsigned long long>(dyld_img.load_base),
                       static_cast<unsigned long long>(entry_pc));
        } else {
            CINNA_LOGW("kernel", "Dylinker %s unavailable (%s); entering image directly",
                       img.dylinker.c_str(), dyld_err.c_str());
        }
    }

    // Map dyld_shared_cache if extracted in VFS (iOS/watchOS/macOS)
    for (const char* cache_rel : {
             "/System/Cryptexes/OS/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e",
             "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e",
             "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64"}) {
        std::string cache_host = vfs_.resolve_path(cache_rel, false);
        loader::SharedCacheInfo sc_info;
        std::string sc_err;
        if (loader::SharedCacheLoader::map_into_mmu(cache_host, *task->mmu, sc_info, &sc_err)) {
            CINNA_LOGI("kernel", "Mapped %s at 0x%llx (%zu segments)",
                       cache_rel, static_cast<unsigned long long>(sc_info.base_address),
                       sc_info.mappings.size());
            break;
        }
    }

    task->task_port = ipc_.create_port("task:" + guest_path);
    task->task_port_name = task->ports.insert_send(task->task_port);
    task->host_port_name = task->ports.insert_send(host_port_);
    task->bootstrap_port_name = task->ports.insert_send(bootstrap_port_);

    install_commpage(*task);

    constexpr uint64_t kStackSize = 2ULL * 1024 * 1024;
    uint64_t stack_hint = (is_64bit_isa(task->arch) && !is_ilp32(task->arch))
                              ? 0x16FC00000ULL : 0x2FC00000ULL;
    uint64_t stack_base = task->mmu->find_free(kStackSize, stack_hint);
    if (!stack_base || !task->mmu->map(stack_base, kStackSize, mem::PROT_R | mem::PROT_W)) {
        if (err) *err = "Failed to allocate guest stack";
        return nullptr;
    }
    bool is_64_ptr = is_64bit_isa(task->arch) && !is_ilp32(task->arch);
    uint64_t initial_sp = loader::build_initial_stack(
        *task->mmu, stack_base + kStackSize, is_64_ptr, img.load_base,
        argv.empty() ? std::vector<std::string>{guest_path} : argv,
        envp, {"executable_path=" + guest_path});

    auto th = std::make_unique<Thread>();
    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        th->tid = next_tid_++;
    }
    th->self_port = ipc_.create_port("thread:" + std::to_string(th->tid));
    th->cpu = create_cpu(*task->mmu, task->arch);
    if (is_64bit_isa(task->arch)) {
        th->cpu->set_reg(31, initial_sp);
        th->cpu->set_reg(32, entry_pc);
    } else {
        th->cpu->set_reg(13, initial_sp);
        th->cpu->set_reg(15, entry_pc);
    }
    wire_cpu_callbacks(*task, *th);
    task->threads.push_back(std::move(th));

    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        tasks_[task->pid] = task;
    }
    return task;
}

std::shared_ptr<Task> Kernel::fork_task(Task& parent, Thread& caller_thread) {
    auto child = std::make_shared<Task>();
    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        child->pid = next_pid_++;
    }
    child->ppid = parent.pid;
    child->uid = parent.uid;
    child->gid = parent.gid;
    child->exe_path = parent.exe_path;
    child->arch = parent.arch;
    child->mmu = std::make_unique<mem::SoftMMU>(parent.mmu->page_size(), parent.mmu->va_limit());
    child->mmu->fork_from(*parent.mmu);

    child->task_port = ipc_.create_port("task:" + child->exe_path);
    child->task_port_name = child->ports.insert_send(child->task_port);
    child->host_port_name = child->ports.insert_send(host_port_);
    child->bootstrap_port_name = child->ports.insert_send(bootstrap_port_);

    auto th = std::make_unique<Thread>();
    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        th->tid = next_tid_++;
    }
    th->self_port = ipc_.create_port("thread:" + std::to_string(th->tid));
    th->cpu = create_cpu(*child->mmu, child->arch);

    jit::CpuContext snap;
    caller_thread.cpu->save(snap);
    th->cpu->load(snap);
    // Child returns 0 in x0/r0 and 1 in x1/r1 (Darwin fork convention)
    th->cpu->set_carry(false);
    th->cpu->set_reg(0, 0);
    th->cpu->set_reg(1, 1);

    wire_cpu_callbacks(*child, *th);
    child->threads.push_back(std::move(th));

    {
        std::lock_guard<std::mutex> lk(tasks_mu_);
        tasks_[child->pid] = child;
    }
    return child;
}

int Kernel::run_task_blocking(Task& task) {
    if (task.threads.empty()) return -1;
    task.threads.front()->cpu->run();
    return task.exit_status;
}

void Kernel::handle_svc(Task& task, Thread& thread, uint32_t imm) {
    syscalls::dispatch(*this, task, thread, imm);
}

std::shared_ptr<Task> Kernel::find_task(int32_t pid) {
    std::lock_guard<std::mutex> lk(tasks_mu_);
    auto it = tasks_.find(pid);
    return it == tasks_.end() ? nullptr : it->second;
}

} // namespace cinna::kern
