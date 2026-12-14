#pragma once

#include "kern/ipc.h"
#include "kern/kernel.h"

#include <atomic>
#include <cstdint>
#include <string>

namespace cinna::watch {

struct PairedCompanionState {
    bool is_paired = true;
    bool is_active = true;
    bool initial_sync_complete = true;
    bool reunion_sync_complete = true;
    std::string pairing_uuid = "C1AA7777-0000-4000-8000-C1AA00000001";
    std::string companion_product_type = "iPhone16,2";
    std::string companion_name = "Host iPhone";
};

// Mach/XPC KObject server stubbing NanoRegistry + pairedsyncd so watchOS Carousel
// boots straight past the iPhone pairing screen into the watch face.
class NanoRegistryStub final : public kern::ipc::KObject {
public:
    explicit NanoRegistryStub(PairedCompanionState state = {});

    const char* kind() const override { return "NanoRegistryStub"; }
    void handle(kern::Kernel& k, kern::Task& sender, std::unique_ptr<kern::ipc::Message> msg) override;

    // Register all required NanoRegistry & pairedsyncd Mach bootstrap ports on `kernel`.
    static std::shared_ptr<NanoRegistryStub> install(kern::Kernel& kernel,
                                                     PairedCompanionState state = {});

    const PairedCompanionState& state() const { return state_; }
    uint64_t handled_requests() const { return handled_.load(std::memory_order_relaxed); }

private:
    PairedCompanionState state_;
    std::atomic<uint64_t> handled_{0};
};

} // namespace cinna::watch
