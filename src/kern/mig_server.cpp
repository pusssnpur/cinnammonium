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

void send_port_reply(Kernel& k, Task& sender, const ipc::Message& req, ipc::PortRef port) {
    if (!req.reply) return;
    uint32_t port_name = port ? sender.ports.insert_send(port) : 0;
    auto reply = std::make_unique<ipc::Message>();
    reply->dest = req.reply;
    reply->id = req.id + 100;
    reply->sender_pid = 0;

    // 24-byte mach_msg_header_t (with COMPLEX bit) + 4-byte descriptor_count + 12-byte port_descriptor = 40 bytes
    constexpr uint32_t kTotal = 40;
    reply->bits = 0x80000000u; // MACH_MSGH_BITS_COMPLEX
    reply->data.resize(kTotal, 0);
    std::memcpy(reply->data.data() + 0,  &reply->bits, 4);
    std::memcpy(reply->data.data() + 4,  &kTotal, 4);
    std::memcpy(reply->data.data() + 20, &reply->id, 4);
    uint32_t desc_count = 1;
    std::memcpy(reply->data.data() + 24, &desc_count, 4);
    // mach_msg_port_descriptor_t: name(4), pad1(4), pad2(2), disposition(1=17 MOVE_SEND), type(1=0 PORT)
    std::memcpy(reply->data.data() + 28, &port_name, 4);
    reply->data[38] = ipc::kMoveSend;
    reply->data[39] = 0; // MACH_MSG_PORT_DESCRIPTOR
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
            if (flavor == 1) { // HOST_BASIC_INFO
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
            send_port_reply(k, sender, *msg, k.host_port());
            return;
        case kMigHostGetSpecialPort:
            // which_port: 4 = HOST_PORT / bootstrap fallback
            send_port_reply(k, sender, *msg, k.bootstrap_port());
            return;
        case kMigHostGetIoMain:
            send_port_reply(k, sender, *msg, k.host_port());
            return;
        default:
            CINNA_LOGD("mig", "HostKObject unhandled id=%d from pid=%d", msg->id, sender.pid);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
    }
}

void TaskKObject::handle(Kernel& k, Task& sender, std::unique_ptr<ipc::Message> msg) {
    uint32_t flavor = 0;
    if (msg->data.size() >= 36) {
        std::memcpy(&flavor, msg->data.data() + 32, 4);
    }

    switch (msg->id) {
        case kMigTaskInfo: {
            if (flavor == 15) { // TASK_AUDIT_TOKEN (8 x uint32_t)
                uint32_t count = 8;
                std::vector<uint8_t> out(4 + count * 4, 0);
                std::memcpy(out.data(), &count, 4);
                uint32_t pid = static_cast<uint32_t>(sender.pid);
                std::memcpy(out.data() + 4 + 5 * 4, &pid, 4);
                send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
                return;
            }
            if (flavor == 20) { // MACH_TASK_BASIC_INFO (12 x uint32_t)
                uint32_t count = 12;
                std::vector<uint8_t> out(4 + count * 4, 0);
                std::memcpy(out.data(), &count, 4);
                uint64_t vsize = 0x10000000ULL;
                uint64_t rsize = 0x01000000ULL;
                std::memcpy(out.data() + 4 + 0, &vsize, 8);
                std::memcpy(out.data() + 4 + 8, &rsize, 8);
                send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
                return;
            }
            uint32_t count = 12;
            std::vector<uint8_t> out(4 + count * 4, 0);
            std::memcpy(out.data(), &count, 4);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
            return;
        }
        case kMigTaskGetSpecialPort: {
            ipc::PortRef p = sender.task_port;
            if (flavor == 2) p = k.host_port();
            else if (flavor == 4) p = k.bootstrap_port();
            send_port_reply(k, sender, *msg, p);
            return;
        }
        case kMigTaskSetSpecialPort:
        case kMigTaskRestartableRegister:
        case kMigTaskRestartableSync:
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
        case kMigMachVmAllocate: {
            uint64_t addr = 0, size = 0;
            int32_t flags = 1;
            if (msg->data.size() >= 52) {
                std::memcpy(&addr, msg->data.data() + 32, 8);
                std::memcpy(&size, msg->data.data() + 40, 8);
                std::memcpy(&flags, msg->data.data() + 48, 4);
            }
            uint64_t hint = (flags & 1) ? 0x110000000ULL : (addr ? addr : 0x110000000ULL);
            uint64_t mapped = sender.mmu->find_free(size ? size : k.profile().page_size, hint);
            if (!mapped || !sender.mmu->map(mapped, size ? size : k.profile().page_size, mem::PROT_R | mem::PROT_W)) {
                send_simple_reply(k, sender, *msg, ipc::kKernInvalidAddress);
                return;
            }
            std::vector<uint8_t> out(8);
            std::memcpy(out.data(), &mapped, 8);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess, out);
            return;
        }
        case kMigMachVmDeallocate: {
            uint64_t addr = 0, size = 0;
            if (msg->data.size() >= 48) {
                std::memcpy(&addr, msg->data.data() + 32, 8);
                std::memcpy(&size, msg->data.data() + 40, 8);
            }
            if (addr && size) sender.mmu->unmap(addr, size);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
        }
        case kMigMachVmProtect: {
            uint64_t addr = 0, size = 0;
            uint32_t prot = 0;
            if (msg->data.size() >= 56) {
                std::memcpy(&addr, msg->data.data() + 32, 8);
                std::memcpy(&size, msg->data.data() + 40, 8);
                std::memcpy(&prot, msg->data.data() + 52, 4);
            }
            if (addr && size) sender.mmu->protect(addr, size, static_cast<uint8_t>(prot & 7));
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
        }
        default:
            CINNA_LOGD("mig", "TaskKObject(pid=%d) unhandled id=%d", pid_, msg->id);
            send_simple_reply(k, sender, *msg, ipc::kKernSuccess);
            return;
    }
}

} // namespace cinna::kern::mig
