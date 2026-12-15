#include "kern/mig_server.h"
#include "common/log.h"

#include <cstring>
#include <vector>

namespace cinna::kern::mig {

namespace {

// Standard XNU MIG message IDs (from iDroid kernel/mig.cpp & gen/mig_names.inc)
constexpr int32_t kMigHostInfo                 = 200;
constexpr int32_t kMigHostPageSize             = 201;
constexpr int32_t kMigHostGetClockService      = 206;
constexpr int32_t kMigHostGetSpecialPort       = 400;
constexpr int32_t kMigHostGetIoMain            = 2800;

constexpr int32_t kMigTaskInfo                 = 3400;
constexpr int32_t kMigTaskGetSpecialPort       = 3404;
constexpr int32_t kMigTaskSetSpecialPort       = 3405;
constexpr int32_t kMigMachVmAllocate           = 4800;
constexpr int32_t kMigMachVmDeallocate         = 4801;
constexpr int32_t kMigMachVmProtect            = 4802;
constexpr int32_t kMigTaskRestartableRegister  = 8000;
constexpr int32_t kMigTaskRestartableSync      = 8001;

void send_simple_reply(Kernel& k, Task& sender, const ipc::Message& req, int32_t ret_code,
                       const std::vector<uint8_t>& payload = {}) {
    if (!req.reply) return;
    auto reply = std::make_unique<ipc::Message>();
    reply->dest = req.reply;
    reply->id = req.id + 100;
    reply->sender_pid = 0;

    // 24-byte header + 8-byte NDR + 4-byte kern_return_t + payload
    const uint32_t total = static_cast<uint32_t>(36 + payload.size());
    reply->data.resize(total, 0);
    std::memcpy(reply->data.data() + 4, &total, 4);
    std::memcpy(reply->data.data() + 20, &reply->id, 4);
    std::memcpy(reply->data.data() + 32, &ret_code, 4);
    if (!payload.empty()) {
        std::memcpy(reply->data.data() + 36, payload.data(), payload.size());
    }
    k.ipc().send(k, sender, std::move(reply));
}

} // namespace

void HostKObject::handle(Kernel& k, Task& sender, std::unique_ptr<ipc::Message> msg) {
    const auto& prof = k.profile();
    uint32_t flavor = 0;
    if (msg->data.size() >= 36) {
        std::memcpy(&flavor, msg->data.data() + 32, 4);
    }

    switch (msg->id) {
        case kMigHostPageSize: {
            uint32_t ps = prof.page_size;
            std::vector<uint8_t> out(4);
            std::memcpy(out.data(), &ps, 4);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
            return;
        }
        case kMigHostInfo: {
            // HOST_BASIC_INFO (1): max_cpus, avail_cpus, memory_size, cpu_type, cpu_subtype
            if (flavor == 1) {
                uint32_t count = 12;
                std::vector<uint8_t> out(4 + count * 4, 0);
                std::memcpy(out.data(), &count, 4);
                uint32_t ncpu = prof.ncpu;
                uint32_t mem32 = static_cast<uint32_t>(
                    std::min<uint64_t>(static_cast<uint64_t>(prof.physmem_mb) << 20, 0x80000000u));
                uint32_t cputype = is_64bit_isa(prof.arch) ? 0x0100000Cu : 12u;
                uint32_t cpusubtype = (prof.arch == GuestArch::ARM64e) ? 2u : 0u;
                std::memcpy(out.data() + 4 + 0,  &ncpu, 4);
                std::memcpy(out.data() + 4 + 4,  &ncpu, 4);
                std::memcpy(out.data() + 4 + 8,  &mem32, 4);
                std::memcpy(out.data() + 4 + 12, &cputype, 4);
                std::memcpy(out.data() + 4 + 16, &cpusubtype, 4);
                send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
                return;
            }
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
        }
        case kMigHostGetClockService:
        case kMigHostGetSpecialPort:
        case kMigHostGetIoMain:
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
        default:
            CINNA_LOGD("mig", "HostKObject unhandled id=%d from pid=%d", msg->id, sender.pid);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
    }
}

void TaskKObject::handle(Kernel& k, Task& sender, std::unique_ptr<ipc::Message> msg) {
    switch (msg->id) {
        case kMigTaskInfo: {
            // Return zero-initialized task_info block with count
            uint32_t count = 12;
            std::vector<uint8_t> out(4 + count * 4, 0);
            std::memcpy(out.data(), &count, 4);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
            return;
        }
        case kMigTaskGetSpecialPort:
        case kMigTaskSetSpecialPort:
        case kMigTaskRestartableRegister:
        case kMigTaskRestartableSync:
        case kMigMachVmAllocate:
        case kMigMachVmDeallocate:
        case kMigMachVmProtect:
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
        default:
            CINNA_LOGD("mig", "TaskKObject(pid=%d) unhandled id=%d", pid_, msg->id);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
    }
}

} // namespace cinna::kern::mig
