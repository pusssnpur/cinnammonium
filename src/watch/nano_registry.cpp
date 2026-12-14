#include "watch/nano_registry.h"
#include "common/log.h"

#include <cstring>

namespace cinna::watch {

NanoRegistryStub::NanoRegistryStub(PairedCompanionState state)
    : state_(std::move(state)) {}

void NanoRegistryStub::handle(kern::Kernel& k,
                              kern::Task& sender,
                              std::unique_ptr<kern::ipc::Message> msg) {
    ++handled_;
    CINNA_LOGD("nanoregistry",
               "Handled Mach request id=%d from pid=%d (paired=%d synced=%d)",
               msg->id, sender.pid,
               state_.is_paired ? 1 : 0,
               state_.initial_sync_complete ? 1 : 0);

    // If caller supplied a reply port, send a MIG-style success reply carrying pairing/sync flags.
    if (msg->reply) {
        auto reply = std::make_unique<kern::ipc::Message>();
        reply->dest = msg->reply;
        reply->id = msg->id + 100; // Standard MIG reply ID convention
        reply->sender_pid = 0;     // kernel/daemon

        // 24-byte mach_msg_header_t + 8-byte NDR + 4-byte kern_return_t + 4-byte flags
        reply->data.resize(40, 0);
        uint32_t size = 40;
        int32_t ret_code = kern::ipc::kKernSuccess;
        uint32_t flags = (state_.is_paired ? 1u : 0u) |
                         (state_.is_active ? 2u : 0u) |
                         (state_.initial_sync_complete ? 4u : 0u) |
                         (state_.reunion_sync_complete ? 8u : 0u);
        std::memcpy(reply->data.data() + 4, &size, 4);
        std::memcpy(reply->data.data() + 20, &reply->id, 4);
        std::memcpy(reply->data.data() + 32, &ret_code, 4);
        std::memcpy(reply->data.data() + 36, &flags, 4);

        k.ipc().send(k, sender, std::move(reply));
    }
}

std::shared_ptr<NanoRegistryStub> NanoRegistryStub::install(kern::Kernel& kernel,
                                                            PairedCompanionState state) {
    auto stub = std::make_shared<NanoRegistryStub>(std::move(state));

    static const char* kServices[] = {
        "com.apple.nanoregistry.paireddeviceregistry",
        "com.apple.nano.registry",
        "com.apple.pairedsyncd.syncstate",
        "com.apple.pairedsyncd.progress",
        "com.apple.nano.pairedsync.coordinator",
    };

    for (const char* name : kServices) {
        auto port = kernel.ipc().create_port(name, stub);
        kernel.ipc().bootstrap_register(name, port);
    }

    CINNA_LOGI("nanoregistry",
               "Installed NanoRegistry & pairedsyncd boot stubs (companion=%s, paired=true, synced=true)",
               stub->state().companion_product_type.c_str());
    return stub;
}

} // namespace cinna::watch
