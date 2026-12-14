#include "common/log.h"
#include "gfx/surface.h"
#include "ipsw/ipsw_extractor.h"
#include "kern/kernel.h"
#include "loader/macho.h"
#include "loader/watchos_patcher.h"
#include "mem/soft_mmu.h"
#include "profile/profile.h"
#include "vm/macos_vm.h"
#include "watch/nano_registry.h"
#include "watch/watch_hid.h"
#include "watch/watch_session.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

// Helper: build a minimal valid 64-bit ARM64/ARM64e Mach-O binary in memory
// (optionally tagged PLATFORM_WATCHOS + CPU_SUBTYPE_ARM64E for patcher tests).
std::vector<uint8_t> make_arm64_macho(const std::vector<uint32_t>& code,
                                      const std::vector<uint8_t>& rodata = {},
                                      bool watchos_arm64e = false) {
    constexpr uint64_t kTextBase = 0x100000000ULL;
    constexpr uint32_t kCodeOff  = 0x1000;
    constexpr uint32_t kDataOff  = 0x2000;

    std::vector<uint8_t> bin(0x3000, 0);

    uint32_t ncmds = watchos_arm64e ? 3 : 2;
    uint32_t sizeofcmds = 72 + 24 + (watchos_arm64e ? 24 : 0);

    uint32_t hdr[8] = {
        cinna::loader::kMhMagic64,
        cinna::loader::kCpuTypeArm64,
        watchos_arm64e ? 0x80000002u : 0u, // CPU_SUBTYPE_ARM64E | ABI
        2,                                 // MH_EXECUTE
        ncmds,
        sizeofcmds,
        0,
        0,
    };
    std::memcpy(bin.data(), hdr, sizeof(hdr));

    struct Seg64 {
        uint32_t cmd = cinna::loader::kLcSegment64;
        uint32_t cmdsize = 72;
        char segname[16] = "__TEXT";
        uint64_t vmaddr = kTextBase;
        uint64_t vmsize = 0x4000;
        uint64_t fileoff = 0;
        uint64_t filesize = 0x3000;
        uint32_t maxprot = 7;
        uint32_t initprot = 7;
        uint32_t nsects = 0;
        uint32_t flags = 0;
    } seg{};
    std::memcpy(bin.data() + 32, &seg, sizeof(seg));

    struct MainCmd {
        uint32_t cmd = cinna::loader::kLcMain;
        uint32_t cmdsize = 24;
        uint64_t entryoff = kCodeOff;
        uint64_t stacksize = 0;
    } main_cmd{};
    std::memcpy(bin.data() + 32 + 72, &main_cmd, sizeof(main_cmd));

    if (watchos_arm64e) {
        struct BuildVer {
            uint32_t cmd = cinna::loader::kLcBuildVersion;
            uint32_t cmdsize = 24;
            uint32_t platform = cinna::loader::kPlatformWatchOS;
            uint32_t minos = 0x000B0000u; // watchOS 11.0
            uint32_t sdk = 0x000B0000u;
            uint32_t ntools = 0;
        } bv{};
        std::memcpy(bin.data() + 32 + 72 + 24, &bv, sizeof(bv));
    }

    std::memcpy(bin.data() + kCodeOff, code.data(), code.size() * sizeof(uint32_t));
    if (!rodata.empty()) {
        std::memcpy(bin.data() + kDataOff, rodata.data(), rodata.size());
    }
    return bin;
}

// Helper: build a minimal valid STORE-mode ZIP archive representing a watchOS IPSW.
void write_test_watchos_ipsw(const std::string& path) {
    struct Entry { std::string name; std::string data; };
    const std::string manifest_xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<plist version=\"1.0\"><dict>\n"
        "  <key>ProductVersion</key><string>11.2</string>\n"
        "  <key>ProductBuildVersion</key><string>22S101</string>\n"
        "  <key>DeviceClass</key><string>N207AP</string>\n"
        "  <key>SupportedProductTypes</key><array><string>Watch7,1</string></array>\n"
        "</dict></plist>\n";

    std::vector<Entry> items = {
        {"BuildManifest.plist", manifest_xml},
        {"Firmware/all_flash/DeviceTree.n207ap.im4p", "IM4P-DT-STUB"},
        {"044-12345-001.dmg.aea", std::string(4096, 'A')},
    };

    std::vector<uint8_t> zip;
    auto push_u16 = [&](uint16_t v) { zip.push_back(v & 0xFF); zip.push_back((v >> 8) & 0xFF); };
    auto push_u32 = [&](uint32_t v) {
        zip.push_back(v & 0xFF); zip.push_back((v >> 8) & 0xFF);
        zip.push_back((v >> 16) & 0xFF); zip.push_back((v >> 24) & 0xFF);
    };

    std::vector<uint32_t> offsets;
    for (const auto& it : items) {
        offsets.push_back(static_cast<uint32_t>(zip.size()));
        push_u32(0x04034B50u); // local header
        push_u16(20); push_u16(0); push_u16(0); // version, flags, STORE
        push_u16(0); push_u16(0); // time/date
        push_u32(0); // crc
        push_u32(static_cast<uint32_t>(it.data.size()));
        push_u32(static_cast<uint32_t>(it.data.size()));
        push_u16(static_cast<uint16_t>(it.name.size()));
        push_u16(0);
        zip.insert(zip.end(), it.name.begin(), it.name.end());
        zip.insert(zip.end(), it.data.begin(), it.data.end());
    }

    uint32_t cd_off = static_cast<uint32_t>(zip.size());
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        push_u32(0x02014B50u); // central dir header
        push_u16(20); push_u16(20); push_u16(0); push_u16(0);
        push_u16(0); push_u16(0); push_u32(0);
        push_u32(static_cast<uint32_t>(it.data.size()));
        push_u32(static_cast<uint32_t>(it.data.size()));
        push_u16(static_cast<uint16_t>(it.name.size()));
        push_u16(0); push_u16(0); push_u16(0); push_u16(0);
        push_u32(0);
        push_u32(offsets[i]);
        zip.insert(zip.end(), it.name.begin(), it.name.end());
    }
    uint32_t cd_size = static_cast<uint32_t>(zip.size()) - cd_off;

    // EOCD
    push_u32(0x06054B50u);
    push_u16(0); push_u16(0);
    push_u16(static_cast<uint16_t>(items.size()));
    push_u16(static_cast<uint16_t>(items.size()));
    push_u32(cd_size);
    push_u32(cd_off);
    push_u16(0);

    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(zip.data()), static_cast<std::streamsize>(zip.size()));
}

void test_watchos_ipsw_boot_and_carousel_session() {
    const std::string ipsw_path = "/tmp/test_watchos_s9.ipsw";
    const std::string work_dir  = "/tmp/test_cinnammonium_work";
    std::filesystem::remove_all(work_dir);
    write_test_watchos_ipsw(ipsw_path);

    cinna::watch::WatchSession session;
    std::string err;
    assert(session.boot_from_ipsw(ipsw_path, work_dir, nullptr, &err));
    assert(session.layout().manifest.product_type == "Watch7,1");
    assert(session.layout().manifest.product_version == "11.2");
    assert(session.layout().manifest.is_arm64_watch == true);
    assert(session.layout().manifest.is_aea_encrypted == true);
    assert(std::filesystem::exists(work_dir + "/overlay/var/mobile/Library/Preferences/com.apple.NanoRegistry.plist"));

    // Test NanoRegistry Mach port reply (bypassing iPhone pairing screen)
    auto nr_port = session.kernel()->ipc().bootstrap_lookup("com.apple.nanoregistry.paireddeviceregistry");
    assert(nr_port != nullptr);
    auto reply_port = session.kernel()->ipc().create_port("carousel_reply");

    cinna::kern::Task fake_carousel;
    fake_carousel.pid = 42;
    auto req = std::make_unique<cinna::kern::ipc::Message>();
    req->dest = nr_port;
    req->reply = reply_port;
    req->id = 500;
    assert(session.kernel()->ipc().send(*session.kernel(), fake_carousel, std::move(req)) == cinna::kern::ipc::kKernSuccess);

    std::unique_ptr<cinna::kern::ipc::Message> reply;
    assert(session.kernel()->ipc().receive(reply_port, reply, 0) == cinna::kern::ipc::kKernSuccess);
    assert(reply && reply->id == 600 && reply->data.size() == 40);
    uint32_t flags = 0;
    std::memcpy(&flags, reply->data.data() + 36, 4);
    assert(flags == 0xFu); // paired | active | initial_sync | reunion_sync

    // Test Watch HID: Digital Crown, Side Button, Wrist Detect, Taptic Engine
    bool haptic_fired = false;
    session.hid().set_haptic_callback([&](uint32_t pattern, float intensity) {
        assert(pattern == 3 && intensity > 0.5f);
        haptic_fired = true;
    });
    session.hid().push_crown_scroll(2.5f);
    session.hid().push_side_button(true);
    cinna::watch::WatchHidEvent ev{};
    assert(session.hid().poll_event(ev) && ev.type == cinna::watch::HidEventType::WristDetect && ev.pressed);
    assert(session.hid().poll_event(ev) && ev.type == cinna::watch::HidEventType::DigitalCrown && ev.crown_delta == 2.5f);
    assert(session.hid().poll_event(ev) && ev.type == cinna::watch::HidEventType::SideButton && ev.pressed);

    auto taptic = session.kernel()->iokit().open_user_client("AppleHapticsActuator");
    assert(taptic != nullptr);
    cinna::kern::iokit::ExternalMethodArgs hargs;
    hargs.scalar_in = {3};
    assert(taptic->external_method(hargs) == 0);
    assert(haptic_fired);

    // Launch a PLATFORM_WATCHOS arm64e binary with PAC instructions (PACIASP, AUTIASP, RETAA)
    const char msg[] = "Carousel live!\n";
    std::vector<uint8_t> rodata(msg, msg + 15);
    std::vector<uint32_t> code = {
        0xD503233F, // PACIASP -> stripped to NOP
        0xD2800020, // MOVZ X0, #1
        0xD2840001, // MOVZ X1, #0x2000
        0xF2C00021, // MOVK X1, #0x1, LSL #32 -> 0x100002000
        0xD28001E2, // MOVZ X2, #15
        0xD2800090, // MOVZ X16, #4 (SYS_write)
        0xD4001001, // SVC #0x80
        0xD50323BF, // AUTIASP -> stripped to NOP
        0xD2800000, // MOVZ X0, #0
        0xD2800030, // MOVZ X16, #1 (SYS_exit)
        0xD4001001, // SVC #0x80
        0xD65F0BFF, // RETAA -> rewritten to RET
    };
    auto macho = make_arm64_macho(code, rodata, /*watchos_arm64e=*/true);

    // Also verify direct StikJIT mapping works cleanly on patched binary
    auto macho_for_jit = macho;
    cinna::loader::WatchOsPatchStats jit_stats{};
    assert(cinna::loader::patch_watchos_macho_in_place(macho_for_jit, jit_stats, &err));
    assert(jit_stats.rewrote_platform && jit_stats.original_platform == cinna::loader::kPlatformWatchOS);
    assert(jit_stats.stripped_arm64e_subtype);
    assert(jit_stats.pac_insns_stripped >= 3 && jit_stats.retaa_converted == 1);

    cinna::loader::MappedWatchImage mapped{};
    assert(cinna::loader::map_watchos_image_into_jit(macho_for_jit, session.kernel()->jit_region(), mapped, &err));
    assert(mapped.entry_rx() != nullptr);

    // Spawn & execute in WatchSession
    cinna::loader::WatchOsPatchStats run_stats{};
    auto task = session.launch_watchos_binary_bytes("Carousel", macho, &run_stats, &err);
    assert(task != nullptr);
    assert(session.kernel()->run_task_blocking(*task) == 0);
    assert(session.kernel()->vfs().take_captured_stdout() == "Carousel live!\n");

    std::filesystem::remove(ipsw_path);
    std::filesystem::remove_all(work_dir);
    std::printf("[PASS] test_watchos_ipsw_boot_and_carousel_session\n");
}

void test_soft_mmu_cow_and_64bit_va() {
    cinna::mem::SoftMMU parent(0x4000, 0x3000000000ULL);
    const uint64_t high_va = 0x180000000ULL;
    assert(parent.map(high_va, 0x8000, cinna::mem::PROT_R | cinna::mem::PROT_W));
    assert(parent.w64(high_va + 0x100, 0xDEADBEEFCAFEBABEULL));
    cinna::mem::SoftMMU child;
    child.fork_from(parent);
    assert(child.w64(high_va + 0x100, 0x1122334455667788ULL));
    assert(parent.r64(high_va + 0x100) == 0xDEADBEEFCAFEBABEULL);
    std::printf("[PASS] test_soft_mmu_cow_and_64bit_va\n");
}

void test_ipados_surface_and_macos_vm() {
    const auto* ipad = cinna::profile::find_profile("ipados-modern");
    assert(ipad != nullptr);
    cinna::mem::SoftMMU mmu(ipad->page_size, ipad->guest_va_limit);
    cinna::gfx::SurfaceManager gfx;
    auto surf = gfx.create_surface(64, 64);
    uint64_t va = gfx.map_into_guest(surf->id, mmu);
    assert(va != 0 && mmu.w32(va, 0xFF00AAFFu));
    bool swapped = false;
    gfx.set_frame_callback([&](const cinna::gfx::Surface& s) {
        uint32_t px = 0;
        std::memcpy(&px, s.pixels.data(), 4);
        assert(px == 0xFF00AAFFu);
        swapped = true;
    });
    assert(gfx.swap(surf->id) && swapped);
    std::printf("[PASS] test_ipados_surface_and_macos_vm\n");
}

} // namespace

int main() {
    cinna::log::set_level(cinna::log::Level::Info);
    test_soft_mmu_cow_and_64bit_va();
    test_watchos_ipsw_boot_and_carousel_session();
    test_ipados_surface_and_macos_vm();
    std::printf("All Cinnammonium watchOS-on-iOS tests passed!\n");
    return 0;
}
