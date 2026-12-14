#include "common/log.h"
#include "kern/kernel.h"
#include "profile/profile.h"
#include "vm/macos_vm.h"
#include "watch/watch_session.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static void print_usage() {
    std::printf(
        "Cinnammonium — watchOS-on-iOS User-Space Compatibility Layer & Universal Apple Emulator\n"
        "Usage:\n"
        "  cinnammonium --list-profiles\n"
        "  cinnammonium --ipsw <watchos.ipsw> --workdir <dir>\n"
        "  cinnammonium [--profile <id>] [--rootfs <dir>] [--overlay <dir>] --exec <guest-macho> [args...]\n"
        "  cinnammonium --profile macos-vmapple --rom <AVPBooter.bin> --disk <disk.img>\n"
    );
}

int main(int argc, char** argv) {
    std::string profile_id;
    std::string rootfs;
    std::string overlay;
    std::string exec_path;
    std::string rom_path;
    std::string disk_path;
    std::string ipsw_path;
    std::string work_dir = "/tmp/cinnammonium_watchos";
    std::vector<std::string> guest_args;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--help" || a == "-h") {
            print_usage();
            return 0;
        } else if (a == "--list-profiles") {
            for (const auto& p : cinna::profile::all_profiles()) {
                std::printf("  %-16s  %-7s  %-8s  %-14s  %ux%u  (%s)\n",
                            p.id.c_str(),
                            cinna::os_family_name(p.os_family),
                            cinna::guest_arch_name(p.arch),
                            p.hw_machine.c_str(),
                            p.screen_w, p.screen_h,
                            p.default_mode == cinna::ExecutionMode::UsermodeXNU ? "usermode-xnu" : "vmapple-vm");
            }
            return 0;
        } else if (a == "--profile" && i + 1 < argc) {
            profile_id = argv[++i];
        } else if (a == "--rootfs" && i + 1 < argc) {
            rootfs = argv[++i];
        } else if (a == "--overlay" && i + 1 < argc) {
            overlay = argv[++i];
        } else if (a == "--ipsw" && i + 1 < argc) {
            ipsw_path = argv[++i];
        } else if (a == "--workdir" && i + 1 < argc) {
            work_dir = argv[++i];
        } else if (a == "--rom" && i + 1 < argc) {
            rom_path = argv[++i];
        } else if (a == "--disk" && i + 1 < argc) {
            disk_path = argv[++i];
        } else if (a == "--exec" && i + 1 < argc) {
            exec_path = argv[++i];
            for (int j = i + 1; j < argc; ++j) guest_args.emplace_back(argv[j]);
            break;
        }
    }

    if (!ipsw_path.empty()) {
        cinna::watch::WatchSession session;
        std::string err;
        bool ok = session.boot_from_ipsw(
            ipsw_path, work_dir,
            [](const std::string& stage, float p) {
                std::printf("[%3.0f%%] %s\n", p * 100.0f, stage.c_str());
            },
            &err);
        if (!ok) {
            CINNA_LOGE("main", "IPSW boot failed: %s", err.c_str());
            return 1;
        }
        std::printf("watchOS IPSW prepared at %s (Carousel ready)\n",
                    session.layout().rootfs_dir.c_str());
        return 0;
    }

    auto prof = cinna::profile::detect_from_rootfs(rootfs, profile_id);

    if (prof.default_mode == cinna::ExecutionMode::FullSystemVM) {
        cinna::vm::MacOsVm vm(prof);
        cinna::vm::MacOsVmConfig cfg;
        cfg.boot_rom_path = rom_path;
        cfg.disk_image_path = disk_path;
        std::string err;
        if (!vm.configure(cfg, &err)) {
            CINNA_LOGE("main", "%s", err.c_str());
            return 1;
        }
        return vm.boot_blocking();
    }

    if (exec_path.empty()) {
        print_usage();
        return 1;
    }

    cinna::kern::Kernel kernel(prof);
    kernel.vfs().set_roots(rootfs, overlay);

    std::vector<std::string> eff_argv;
    eff_argv.push_back(exec_path);
    eff_argv.insert(eff_argv.end(), guest_args.begin(), guest_args.end());

    std::string err;
    auto task = kernel.spawn_file(exec_path, eff_argv, {}, &err);
    if (!task) {
        CINNA_LOGE("main", "Failed to spawn '%s': %s", exec_path.c_str(), err.c_str());
        return 1;
    }

    int status = kernel.run_task_blocking(*task);
    std::string out = kernel.vfs().take_captured_stdout();
    if (!out.empty()) {
        std::fwrite(out.data(), 1, out.size(), stdout);
    }
    return status;
}
