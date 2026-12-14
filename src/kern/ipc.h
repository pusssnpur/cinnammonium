#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cinna::kern {

class Kernel;
struct Task;

namespace ipc {

// Mach return codes (mach/kern_return.h & mach/message.h)
constexpr int32_t kKernSuccess          = 0;
constexpr int32_t kKernInvalidAddress   = 1;
constexpr int32_t kKernInvalidArgument  = 4;
constexpr int32_t kKernFailure          = 5;
constexpr int32_t kKernInvalidName      = 15;
constexpr int32_t kKernInvalidRight     = 17;
constexpr int32_t kKernNameExists       = 13;
constexpr int32_t kSendInvalidDest      = 0x10000003;
constexpr int32_t kRcvInvalidName       = 0x10004002;
constexpr int32_t kRcvTimedOut          = 0x10004003;
constexpr int32_t kRcvTooLarge          = 0x10004004;

// Port right dispositions
constexpr uint8_t kMoveReceive   = 16;
constexpr uint8_t kMoveSend      = 17;
constexpr uint8_t kMoveSendOnce  = 18;
constexpr uint8_t kCopySend      = 19;
constexpr uint8_t kMakeSend      = 20;
constexpr uint8_t kMakeSendOnce  = 21;

constexpr uint32_t kNameNull = 0;

struct Port;
using PortRef = std::shared_ptr<Port>;

struct Message {
    uint32_t bits = 0;
    int32_t  id = 0;
    PortRef  dest;
    PortRef  reply;
    uint8_t  reply_type = 0;
    int32_t  sender_pid = 0;
    std::vector<uint8_t> data; // Full mach_msg_header_t + body
};

// Host-side MIG server (Task, Thread, Host, Bootstrap, IOKit, Clock, Semaphore)
struct KObject {
    virtual ~KObject() = default;
    virtual const char* kind() const = 0;
    virtual void handle(Kernel& k, Task& sender, std::unique_ptr<Message> msg) = 0;
};

struct Port {
    uint64_t serial = 0;
    std::shared_ptr<KObject> kobj;
    Task* receiver = nullptr;
    bool dead = false;
    std::deque<std::unique_ptr<Message>> queue;
    uint32_t srights = 0;
    uint32_t sorights = 0;
    std::string label;
};

struct PortEntry {
    PortRef port;
    uint32_t urefs_send = 0;
    uint32_t urefs_send_once = 0;
    bool has_receive = false;
};

// Per-task Mach port name space (like Purplish's kern::ipc::Space).
class PortSpace {
public:
    uint32_t allocate_receive(PortRef port);
    uint32_t insert_send(PortRef port);
    uint32_t insert_send_once(PortRef port);
    PortEntry* lookup(uint32_t name);
    bool deallocate(uint32_t name);

private:
    uint32_t alloc_name();
    uint32_t next_name_ = 0x103; // Standard XNU-style initial port name
    std::unordered_map<uint32_t, PortEntry> table_;
};

// Kernel-wide Mach IPC coordinator + bootstrap service registry (launchd stand-in).
class IpcSystem {
public:
    PortRef create_port(const std::string& label, std::shared_ptr<KObject> kobj = nullptr);

    // Send a message to dest (dispatches to KObject synchronously or enqueues for receiver).
    int32_t send(Kernel& k, Task& sender, std::unique_ptr<Message> msg);

    // Receive next message from `port` (optional timeout in ms; <0 = infinite, 0 = poll).
    int32_t receive(const PortRef& port, std::unique_ptr<Message>& out, int timeout_ms = -1);

    // Bootstrap / launchd Mach service registry (shared across all guest tasks).
    int32_t bootstrap_register(const std::string& service_name, PortRef port);
    PortRef bootstrap_lookup(const std::string& service_name);

    std::mutex mu;
    std::condition_variable cv;

private:
    uint64_t next_serial_ = 1;
    std::unordered_map<std::string, PortRef> bootstrap_services_;
};

} // namespace ipc
} // namespace cinna::kern
