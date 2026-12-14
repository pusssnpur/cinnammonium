#include "kern/ipc.h"
#include "common/log.h"

#include <chrono>

namespace cinna::kern::ipc {

uint32_t PortSpace::alloc_name() {
    while (table_.find(next_name_) != table_.end() || next_name_ == kNameNull) {
        next_name_ += 0x100;
    }
    uint32_t n = next_name_;
    next_name_ += 0x100;
    return n;
}

uint32_t PortSpace::allocate_receive(PortRef port) {
    uint32_t name = alloc_name();
    PortEntry e;
    e.port = std::move(port);
    e.has_receive = true;
    table_[name] = std::move(e);
    return name;
}

uint32_t PortSpace::insert_send(PortRef port) {
    for (auto& [name, entry] : table_) {
        if (entry.port == port) {
            ++entry.urefs_send;
            ++port->srights;
            return name;
        }
    }
    uint32_t name = alloc_name();
    PortEntry e;
    e.port = std::move(port);
    e.urefs_send = 1;
    ++e.port->srights;
    table_[name] = std::move(e);
    return name;
}

uint32_t PortSpace::insert_send_once(PortRef port) {
    uint32_t name = alloc_name();
    PortEntry e;
    e.port = std::move(port);
    e.urefs_send_once = 1;
    ++e.port->sorights;
    table_[name] = std::move(e);
    return name;
}

PortEntry* PortSpace::lookup(uint32_t name) {
    auto it = table_.find(name);
    return it == table_.end() ? nullptr : &it->second;
}

bool PortSpace::deallocate(uint32_t name) {
    auto it = table_.find(name);
    if (it == table_.end()) return false;
    table_.erase(it);
    return true;
}

PortRef IpcSystem::create_port(const std::string& label, std::shared_ptr<KObject> kobj) {
    std::lock_guard<std::mutex> lk(mu);
    auto p = std::make_shared<Port>();
    p->serial = next_serial_++;
    p->label = label;
    p->kobj = std::move(kobj);
    return p;
}

int32_t IpcSystem::send(Kernel& k, Task& sender, std::unique_ptr<Message> msg) {
    if (!msg || !msg->dest || msg->dest->dead) {
        return kSendInvalidDest;
    }
    PortRef dest = msg->dest;
    if (dest->kobj) {
        dest->kobj->handle(k, sender, std::move(msg));
        return kKernSuccess;
    }
    {
        std::lock_guard<std::mutex> lk(mu);
        dest->queue.push_back(std::move(msg));
    }
    cv.notify_all();
    return kKernSuccess;
}

int32_t IpcSystem::receive(const PortRef& port, std::unique_ptr<Message>& out, int timeout_ms) {
    if (!port) return kRcvInvalidName;
    std::unique_lock<std::mutex> lk(mu);
    auto ready = [&] { return !port->queue.empty() || port->dead; };
    if (!ready()) {
        if (timeout_ms == 0) return kRcvTimedOut;
        if (timeout_ms > 0) {
            if (!cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), ready)) {
                return kRcvTimedOut;
            }
        } else {
            cv.wait(lk, ready);
        }
    }
    if (port->queue.empty()) return kRcvInvalidName;
    out = std::move(port->queue.front());
    port->queue.pop_front();
    return kKernSuccess;
}

int32_t IpcSystem::bootstrap_register(const std::string& service_name, PortRef port) {
    std::lock_guard<std::mutex> lk(mu);
    bootstrap_services_[service_name] = std::move(port);
    CINNA_LOGD("ipc", "bootstrap_register('%s')", service_name.c_str());
    return kKernSuccess;
}

PortRef IpcSystem::bootstrap_lookup(const std::string& service_name) {
    std::lock_guard<std::mutex> lk(mu);
    auto it = bootstrap_services_.find(service_name);
    return it == bootstrap_services_.end() ? nullptr : it->second;
}

} // namespace cinna::kern::ipc
