#import "EmulatorBridge.h"
#import <UIKit/UIKit.h>

#include "common/log.h"
#include "gfx/metal_bridge.h"
#include "gfx/surface.h"
#include "jit/jit_wx.h"
#include "kern/kernel.h"
#include "profile/profile.h"
#include "vm/macos_vm.h"
#include "watch/watch_session.h"
#include "loader/watchos_patcher.h"

#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <vector>

extern "C" {
#include "dmg/tl_dmg.h"
#include "tl/loader/tl_loader.h"
#include "henge-vm.h"
#include "henge-ios-jit.h"
}

static std::mutex g_logMutex;
static std::deque<std::string> g_runtimeLogs;

static void cinna_tl_log(const char *line) {
    if (!line) return;
    CINNA_LOGI("tl_loader", "%s", line);
    std::lock_guard<std::mutex> lk(g_logMutex);
    if (g_runtimeLogs.size() >= 120) g_runtimeLogs.pop_front();
    g_runtimeLogs.emplace_back(line);
}

@implementation CinnaProfileInfo
@end

@implementation CinnaEmulatorBridge {
    std::unique_ptr<cinna::watch::WatchSession> _watchSession;
    std::unique_ptr<cinna::kern::Kernel> _kernel;
    std::unique_ptr<cinna::vm::MacOsVm> _macVm;
    std::unique_ptr<cinna::gfx::SurfaceManager> _surfaces;
    std::unique_ptr<cinna::gfx::MetalBridge> _metal;
    cinna::jit::JitRegion _prewarmedJit;
}

+ (NSArray<CinnaProfileInfo *> *)availableProfiles {
    NSMutableArray<CinnaProfileInfo *> *out = [NSMutableArray array];
    for (const auto &p : cinna::profile::all_profiles()) {
        CinnaProfileInfo *info = [[CinnaProfileInfo alloc] init];
        info.profileId = [NSString stringWithUTF8String:p.id.c_str()];
        info.osFamily = [NSString stringWithUTF8String:cinna::os_family_name(p.os_family)];
        info.arch = [NSString stringWithUTF8String:cinna::guest_arch_name(p.arch)];
        info.hwMachine = [NSString stringWithUTF8String:p.hw_machine.c_str()];
        info.screenWidth = p.screen_w;
        info.screenHeight = p.screen_h;
        info.isFullSystemVM = (p.default_mode == cinna::ExecutionMode::FullSystemVM);
        [out addObject:info];
    }
    return out;
}

+ (void)installJitTrapHandler {
    cinna::jit::JitWxManager::install_ios_trap_handler();
}

- (BOOL)prewarmJitWithSizeMB:(NSUInteger)sizeMB wxMode:(NSInteger)wxMode {
    if (_prewarmedJit.valid()) {
        return YES;
    }
    cinna::jit::JitWxManager::install_ios_trap_handler();
    cinna::jit::WxMode mode = cinna::jit::WxMode::DualMap;
    if (wxMode == 1) mode = cinna::jit::WxMode::Flip;
    else if (wxMode == 2) mode = cinna::jit::WxMode::MapJit;

    _prewarmedJit = cinna::jit::JitWxManager::allocate(
        static_cast<size_t>(sizeMB) * 1024ULL * 1024ULL, mode);
    return _prewarmedJit.valid() ? YES : NO;
}

- (BOOL)isJitAllocated {
    return _prewarmedJit.valid() ? YES : NO;
}

- (NSString *)jitStatusSummary {
    if (_prewarmedJit.valid()) {
        const char *modeName = "DualMap (iOS 26+ TXM)";
        if (_prewarmedJit.mode == cinna::jit::WxMode::Flip) modeName = "Flip (mprotect W^X)";
        else if (_prewarmedJit.mode == cinna::jit::WxMode::MapJit) modeName = "MAP_JIT";
        return [NSString stringWithFormat:@"Active • %s • %zu MB", modeName, _prewarmedJit.size >> 20];
    }
    return @"Standby (Attach StikDebug / JITHelper or tap Prewarm)";
}

- (void)setVerboseLogging:(BOOL)enabled {
    cinna::log::set_level(enabled ? cinna::log::Level::Debug : cinna::log::Level::Info);
}

- (NSString *)recentRuntimeLogs {
    std::lock_guard<std::mutex> lk(g_logMutex);
    if (g_runtimeLogs.empty()) return @"No runtime logs yet.";
    std::string joined;
    for (const auto &s : g_runtimeLogs) {
        joined += s;
        if (!s.empty() && s.back() != '\n') joined += '\n';
    }
    return [NSString stringWithUTF8String:joined.c_str()] ?: @"";
}

- (void)wireWatchTapticAndMetal:(nullable CAMetalLayer *)layer {
    _metal = std::make_unique<cinna::gfx::MetalBridge>();
    if (layer && _watchSession) {
        _metal->attach_layer((__bridge void *)layer);
        cinna::gfx::MetalBridge *metal = _metal.get();
        _watchSession->surfaces().set_frame_callback([metal](const cinna::gfx::Surface &s) {
            if (metal) metal->present_surface(s);
        });
    }
    if (_watchSession) {
        _watchSession->hid().set_haptic_callback([](uint32_t /*pattern*/, float intensity) {
            dispatch_async(dispatch_get_main_queue(), ^{
                UIImpactFeedbackStyle style = intensity > 0.7f
                    ? UIImpactFeedbackStyleMedium : UIImpactFeedbackStyleLight;
                UIImpactFeedbackGenerator *gen = [[UIImpactFeedbackGenerator alloc] initWithStyle:style];
                [gen impactOccurredWithIntensity:intensity];
            });
        });
    }
}

- (BOOL)bootWatchIpsw:(NSString *)ipswPath
              workDir:(NSString *)workDir
           metalLayer:(nullable CAMetalLayer *)layer
             progress:(nullable void (^)(NSString *stage, float progress))progress
                error:(NSError * _Nullable * _Nullable)error {
    [self stop];
    _watchSession = std::make_unique<cinna::watch::WatchSession>();

    std::string err;
    auto cb = [progress](const std::string &stage, float p) {
        if (!progress) return;
        NSString *s = [NSString stringWithUTF8String:stage.c_str()];
        dispatch_async(dispatch_get_main_queue(), ^{
            progress(s, p);
        });
    };

    if (!_watchSession->boot_from_ipsw(ipswPath.UTF8String, workDir.UTF8String, cb, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium"
                                         code:2
                                     userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:err.c_str()]}];
        }
        _watchSession.reset();
        return NO;
    }

    [self wireWatchTapticAndMetal:layer];
    return YES;
}

- (BOOL)bootProfile:(NSString *)profileId
             rootfs:(NSString *)rootfsPath
            overlay:(NSString *)overlayPath
         metalLayer:(nullable CAMetalLayer *)layer
              error:(NSError * _Nullable * _Nullable)error {
    [self stop];
    std::string pid = profileId ? profileId.UTF8String : "";
    std::string root = rootfsPath ? rootfsPath.UTF8String : "";
    std::string ov = overlayPath ? overlayPath.UTF8String : "";

    auto prof = cinna::profile::detect_from_rootfs(root, pid);

    if (prof.os_family == cinna::OsFamily::watchOS) {
        _watchSession = std::make_unique<cinna::watch::WatchSession>();
        std::string err;
        if (!_watchSession->boot_from_rootfs(root, pid, &err)) {
            if (error) {
                *error = [NSError errorWithDomain:@"Cinnammonium"
                                             code:3
                                         userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:err.c_str()]}];
            }
            _watchSession.reset();
            return NO;
        }
        [self wireWatchTapticAndMetal:layer];
        return YES;
    }

    _surfaces = std::make_unique<cinna::gfx::SurfaceManager>();
    _metal = std::make_unique<cinna::gfx::MetalBridge>();
    if (layer) {
        _metal->attach_layer((__bridge void *)layer);
        cinna::gfx::MetalBridge *metal = _metal.get();
        _surfaces->set_frame_callback([metal](const cinna::gfx::Surface &s) {
            if (metal) metal->present_surface(s);
        });
    }

    if (prof.default_mode == cinna::ExecutionMode::FullSystemVM) {
        _macVm = std::make_unique<cinna::vm::MacOsVm>(prof);
        cinna::vm::MacOsVmConfig cfg;
        cfg.ram_mb = prof.physmem_mb;
        cfg.ncpu = prof.ncpu;
        std::string err;
        if (!_macVm->configure(cfg, &err)) {
            if (error) {
                *error = [NSError errorWithDomain:@"Cinnammonium"
                                             code:1
                                         userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:err.c_str()]}];
            }
            return NO;
        }
        return YES;
    }

    _kernel = std::make_unique<cinna::kern::Kernel>(prof);
    _kernel->vfs().set_roots(root, ov);
    return YES;
}

- (BOOL)extractDmgAtPath:(NSString *)dmgPath
               toRootfs:(NSString *)rootfsPath
                  error:(NSError * _Nullable * _Nullable)error {
    char errbuf[256] = {};
    TlDisk *disk = tl_disk_open(dmgPath.UTF8String, errbuf, sizeof(errbuf));
    if (!disk) {
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium"
                                         code:10
                                     userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:errbuf]}];
        }
        return NO;
    }
    TlVolume *vol = tl_volume_open(disk, errbuf, sizeof(errbuf));
    if (!vol) {
        tl_disk_close(disk);
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium"
                                         code:11
                                     userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:errbuf]}];
        }
        return NO;
    }

    NSString *launchdDst = [rootfsPath stringByAppendingPathComponent:@"sbin/launchd"];
    NSString *xpcDst     = [rootfsPath stringByAppendingPathComponent:@"System/Library/xpc/launchd.plist"];
    NSString *cryptexSc  = [rootfsPath stringByAppendingPathComponent:@"System/Cryptexes/OS/System/Library/Caches/com.apple.dyld"];
    NSString *dyldDst    = [rootfsPath stringByAppendingPathComponent:@"usr/lib/dyld"];
    NSString *scDst      = [rootfsPath stringByAppendingPathComponent:@"System/Library/Caches/com.apple.dyld"];
    NSString *notDst     = [rootfsPath stringByAppendingPathComponent:@"usr/sbin/notifyd"];
    NSString *cfpDst     = [rootfsPath stringByAppendingPathComponent:@"usr/sbin/cfprefsd"];
    NSString *bbDst      = [rootfsPath stringByAppendingPathComponent:@"usr/libexec/backboardd"];
    NSString *cslDst     = [rootfsPath stringByAppendingPathComponent:@"System/Library/CoreServices/Carousel.app"];
    NSString *sbDst      = [rootfsPath stringByAppendingPathComponent:@"System/Library/CoreServices/SpringBoard.app"];
    NSString *fndDst     = [rootfsPath stringByAppendingPathComponent:@"System/Library/CoreServices/Finder.app"];

    tl_volume_extract(vol, "/sbin/launchd", launchdDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/System/Library/xpc/launchd.plist", xpcDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/System/Cryptexes/OS/System/Library/Caches/com.apple.dyld", cryptexSc.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/usr/lib/dyld", dyldDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/System/Library/Caches/com.apple.dyld", scDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/usr/sbin/notifyd", notDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/usr/sbin/cfprefsd", cfpDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/usr/libexec/backboardd", bbDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/System/Library/CoreServices/Carousel.app", cslDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/System/Library/CoreServices/SpringBoard.app", sbDst.UTF8String, errbuf, sizeof(errbuf));
    tl_volume_extract(vol, "/System/Library/CoreServices/Finder.app", fndDst.UTF8String, errbuf, sizeof(errbuf));

    tl_volume_close(vol);
    tl_disk_close(disk);
    return YES;
}

- (BOOL)bootUsermodeGuestFromRootfs:(NSString *)rootfsPath
                            overlay:(NSString *)overlayPath
                          profileId:(NSString *)profileId
                         metalLayer:(nullable CAMetalLayer *)layer
                              error:(NSError * _Nullable * _Nullable)error {
    const auto *prof = cinna::profile::find_profile(profileId.UTF8String);
    if (!prof) prof = cinna::profile::find_profile("ios-modern");
    if (!prof) {
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium" code:50
                                     userInfo:@{NSLocalizedDescriptionKey: @"No matching device profile"}];
        }
        return NO;
    }

    _kernel = std::make_unique<cinna::kern::Kernel>(*prof);
    _kernel->vfs().set_roots(rootfsPath.UTF8String, overlayPath.UTF8String);
    _surfaces = std::make_unique<cinna::gfx::SurfaceManager>();
    if (layer) {
        [self attachMetalLayer:layer];
    }

    NSFileManager *fm = [NSFileManager defaultManager];
    NSArray<NSString *> *candidates = @[
        @"/sbin/launchd",
        @"/System/Library/CoreServices/SpringBoard.app/SpringBoard",
        @"/System/Library/CoreServices/Carousel.app/Carousel",
        @"/usr/sbin/notifyd"
    ];
    NSString *entryGuest = nil;
    for (NSString *cand in candidates) {
        NSString *host = [rootfsPath stringByAppendingPathComponent:cand];
        if ([fm fileExistsAtPath:host]) {
            entryGuest = cand;
            break;
        }
    }
    if (!entryGuest) {
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium" code:51
                                     userInfo:@{NSLocalizedDescriptionKey: @"No /sbin/launchd or CoreServices binary found in extracted rootfs"}];
        }
        return NO;
    }

    std::string err;
    auto task = _kernel->spawn_file(entryGuest.UTF8String, {entryGuest.UTF8String}, {"HOME=/var/mobile"}, &err);
    if (!task) {
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium" code:52
                                     userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:err.c_str()]}];
        }
        return NO;
    }

    cinna_tl_log([[NSString stringWithFormat:@"[kernel] Booting %@ (pid=%d) via Usermode XNU + AArch64 DBT...", entryGuest, task->pid] UTF8String]);
    cinna::kern::Kernel *kernPtr = _kernel.get();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int rc = kernPtr->run_task_blocking(*task);
        std::string out = kernPtr->vfs().take_captured_stdout();
        if (!out.empty()) cinna_tl_log(out.c_str());
        cinna_tl_log([[NSString stringWithFormat:@"[kernel] %@ exited with status %d", entryGuest, rc] UTF8String]);
    });
    return YES;
}

- (BOOL)launchInProcessMachO:(NSString *)machoPath
                       error:(NSError * _Nullable * _Nullable)error {
    if (!_prewarmedJit.valid()) {
        if (![self prewarmJitWithSizeMB:256 wxMode:0]) {
            if (error) {
                *error = [NSError errorWithDomain:@"Cinnammonium"
                                             code:12
                                         userInfo:@{NSLocalizedDescriptionKey: @"StikJIT region not allocated (attach StikDebug / prewarm in Settings)"}];
            }
            return NO;
        }
    }

    static TlHost host{};
    tl_host_init_region(&host, _prewarmedJit.rx_base, _prewarmedJit.rw_base, _prewarmedJit.size);
    host.map_install_name = tl_ios_map_install_name;
    host.log = cinna_tl_log;
    host.soft_missing = 1;
    host.ios_kernel_rules = 1;
    host.processes_as_threads = 1;

    // Strip arm64e PAC instructions and rewrite PLATFORM_WATCHOS -> PLATFORM_IOS before tl_load
    std::string targetPath = machoPath.UTF8String;
    {
        std::ifstream in(targetPath, std::ios::binary | std::ios::ate);
        if (in.is_open()) {
            auto sz = in.tellg();
            if (sz > 0) {
                in.seekg(0);
                std::vector<uint8_t> raw(static_cast<size_t>(sz));
                in.read(reinterpret_cast<char *>(raw.data()), sz);
                cinna::loader::WatchOsPatchStats stats{};
                std::string perr;
                if (cinna::loader::patch_watchos_macho_in_place(raw, stats, &perr)) {
                    std::string patchedPath = targetPath + ".patched";
                    std::ofstream out(patchedPath, std::ios::binary | std::ios::trunc);
                    if (out.is_open()) {
                        out.write(reinterpret_cast<const char *>(raw.data()), static_cast<std::streamsize>(raw.size()));
                        targetPath = patchedPath;
                    }
                }
            }
        }
    }

    char errbuf[256] = {};
    TlImage *img = tl_load(&host, targetPath.c_str(), errbuf, sizeof(errbuf));
    if (!img) {
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium"
                                         code:13
                                     userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithUTF8String:errbuf]}];
        }
        return NO;
    }

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const char *argv[] = { machoPath.UTF8String, nullptr };
        const char *envp[] = { "HOME=/var/mobile", nullptr };
        tl_run_main(img, 1, argv, envp);
    });
    return YES;
}

- (void)attachMetalLayer:(CAMetalLayer *)layer {
    if (!layer) return;
    if (_watchSession) {
        [self wireWatchTapticAndMetal:layer];
    } else if (_surfaces) {
        if (!_metal) _metal = std::make_unique<cinna::gfx::MetalBridge>();
        _metal->attach_layer((__bridge void *)layer);
        cinna::gfx::MetalBridge *metal = _metal.get();
        _surfaces->set_frame_callback([metal](const cinna::gfx::Surface &s) {
            if (metal) metal->present_surface(s);
        });
    }
}

- (void)sendTouchX:(float)normX y:(float)normY pressure:(float)pressure phase:(uint8_t)phase {
    if (_watchSession) {
        _watchSession->hid().push_touch(normX, normY, pressure,
                                        static_cast<cinna::watch::TouchPhase>(phase));
    }
}

- (void)sendDigitalCrownScroll:(float)deltaDetents {
    if (_watchSession) _watchSession->hid().push_crown_scroll(deltaDetents);
}

- (void)sendCrownButton:(BOOL)pressed {
    if (_watchSession) _watchSession->hid().push_crown_button(pressed);
}

- (void)sendSideButton:(BOOL)pressed {
    if (_watchSession) _watchSession->hid().push_side_button(pressed);
}

- (void)sendActionButton:(BOOL)pressed {
    if (_watchSession) _watchSession->hid().push_action_button(pressed);
}

- (void)setWristDetected:(BOOL)onWrist {
    if (_watchSession) _watchSession->hid().set_on_wrist(onWrist);
}

- (void)attachHengeMetalLayer:(CAMetalLayer *)layer {
    if (layer) {
        henge_vm_set_display_layer((__bridge void *)layer);
    }
}

- (BOOL)prewarmHengeJitWithSizeMB:(NSUInteger)sizeMB {
    henge_ios_jit_install_trap_handler();
    size_t bytes = static_cast<size_t>(sizeMB) * 1024ULL * 1024ULL;
    bool ok = henge_ios_jit_prewarm(bytes);
    cinna_tl_log(ok ? "[henge] JIT prewarm succeeded" : "[henge] JIT prewarm failed (attach StikDebug)");
    return ok ? YES : NO;
}

- (BOOL)installMacOSFromIpsw:(NSString *)ipswPath
                     romPath:(NSString *)romPath
                     workDir:(NSString *)workDir
                       ramMB:(NSUInteger)ramMB
                        cpus:(NSInteger)cpus
                    progress:(nullable void (^)(NSInteger step, double progress))progress
                       error:(NSError * _Nullable * _Nullable)error {
    henge_ios_jit_install_trap_handler();
    NSFileManager *fm = [NSFileManager defaultManager];
    [fm createDirectoryAtPath:workDir withIntermediateDirectories:YES attributes:nil error:nil];

    NSString *diskPath = [workDir stringByAppendingPathComponent:@"disk.img"];
    NSString *auxPath = [workDir stringByAppendingPathComponent:@"auxiliary.bin"];
    if (![fm fileExistsAtPath:diskPath]) {
        // Create 48 GB sparse disk image
        int fd = open(diskPath.UTF8String, O_CREAT | O_RDWR, 0644);
        if (fd < 0 || ftruncate(fd, 48LL * 1024 * 1024 * 1024) != 0) {
            if (fd >= 0) close(fd);
            if (error) {
                *error = [NSError errorWithDomain:@"Cinnammonium" code:40
                                         userInfo:@{NSLocalizedDescriptionKey: @"Failed to create sparse disk.img"}];
            }
            return NO;
        }
        close(fd);
    }
    if (![fm fileExistsAtPath:auxPath]) {
        if (henge_make_aux(auxPath.UTF8String) != 0) {
            if (error) {
                *error = [NSError errorWithDomain:@"Cinnammonium" code:41
                                         userInfo:@{NSLocalizedDescriptionKey: @"Failed to create auxiliary.bin"}];
            }
            return NO;
        }
    }

    uint64_t ecid = 0x0011223344556677ULL;
    char errbuf[512] = {0};
    __block BOOL done = NO;
    if (progress) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            while (!done) {
                NSInteger st = henge_install_step();
                double pr = henge_install_progress();
                dispatch_async(dispatch_get_main_queue(), ^{
                    progress(st, pr);
                });
                usleep(250000);
            }
        });
    }

    cinna_tl_log("[henge] Starting macOS restore (DFU + idevicerestore)...");
    int rc = henge_vm_install(romPath.UTF8String, diskPath.UTF8String, auxPath.UTF8String,
                              ecid, ipswPath.UTF8String, workDir.UTF8String,
                              static_cast<uint64_t>(ramMB), static_cast<int>(cpus),
                              errbuf, sizeof(errbuf));
    done = YES;
    if (rc != 0) {
        NSString *msg = [NSString stringWithUTF8String:errbuf[0] ? errbuf : "macOS restore failed"];
        cinna_tl_log(msg.UTF8String);
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium" code:42
                                     userInfo:@{NSLocalizedDescriptionKey: msg}];
        }
        return NO;
    }
    cinna_tl_log("[henge] macOS restore finished successfully");
    return YES;
}

- (BOOL)bootMacOSFromWorkDir:(NSString *)workDir
                     romPath:(NSString *)romPath
                       ramMB:(NSUInteger)ramMB
                        cpus:(NSInteger)cpus
                  metalLayer:(nullable CAMetalLayer *)layer
                       error:(NSError * _Nullable * _Nullable)error {
    henge_ios_jit_install_trap_handler();
    if (layer) {
        henge_vm_set_display_layer((__bridge void *)layer);
    }
    NSString *diskPath = [workDir stringByAppendingPathComponent:@"disk.img"];
    NSString *auxPath = [workDir stringByAppendingPathComponent:@"auxiliary.bin"];
    uint64_t ecid = 0x0011223344556677ULL;
    uint64_t seed = 0xCAFEBABE12345678ULL;
    char errbuf[512] = {0};
    cinna_tl_log("[henge] Booting macOS VM...");
    int rc = henge_vm_boot(romPath.UTF8String, diskPath.UTF8String, auxPath.UTF8String,
                           ecid, seed, static_cast<uint64_t>(ramMB), static_cast<int>(cpus),
                           errbuf, sizeof(errbuf));
    if (rc != 0) {
        NSString *msg = [NSString stringWithUTF8String:errbuf[0] ? errbuf : "macOS boot failed"];
        cinna_tl_log(msg.UTF8String);
        if (error) {
            *error = [NSError errorWithDomain:@"Cinnammonium" code:43
                                     userInfo:@{NSLocalizedDescriptionKey: msg}];
        }
        return NO;
    }
    cinna_tl_log("[henge] macOS VM running");
    return YES;
}

- (void)stopMacOS {
    henge_vm_stop();
}

- (NSInteger)macOSState {
    return henge_vm_state();
}

- (uint64_t)macOSBlocksExecuted {
    return henge_vm_blocks();
}

- (uint64_t)macOSGpuFrames {
    return henge_vm_gpu_frames();
}

- (void)sendMacPointerAtX:(double)normX y:(double)normY {
    henge_vm_pointer_at(normX, normY);
}

- (void)sendMacMouseMoveDX:(int)dx dy:(int)dy {
    henge_vm_mouse_move(dx, dy);
}

- (void)sendMacMouseButton:(NSInteger)button down:(BOOL)down {
    henge_vm_mouse_button(static_cast<int>(button), down ? 1 : 0);
}

- (void)sendMacKeyCode:(uint16_t)linuxKeyCode down:(BOOL)down {
    henge_vm_key(linuxKeyCode, down ? 1 : 0);
}

- (NSString *)runGuestSelfTest {
    const auto *prof = cinna::profile::find_profile("ios-modern");
    if (!prof) return @"Profile ios-modern not found";
    cinna::kern::Kernel kern(*prof);

    // Build a minimal valid arm64 Mach-O (MH_EXECUTE) that runs:
    //   adr x1, msg; mov x0, #1; mov x2, #18; mov x16, #4 (SYS_write); svc #0x80
    //   mov x0, #0; mov x16, #1 (SYS_exit); svc #0x80
    std::vector<uint8_t> bin(0x4000, 0);
    auto w32 = [&](size_t off, uint32_t v) { memcpy(&bin[off], &v, 4); };
    auto w64 = [&](size_t off, uint64_t v) { memcpy(&bin[off], &v, 8); };
    // mach_header_64
    w32(0x00, 0xFEEDFACF); w32(0x04, 0x0100000C); w32(0x08, 0);
    w32(0x0C, 2); // MH_EXECUTE
    w32(0x10, 2); // ncmds
    w32(0x14, 72 + 168); // sizeofcmds (SEGMENT_64 + UNIXTHREAD)
    w32(0x18, 0); w32(0x1C, 0);
    // LC_SEGMENT_64 __TEXT
    size_t lc = 0x20;
    w32(lc + 0x00, 0x19); w32(lc + 0x04, 72);
    memcpy(&bin[lc + 0x08], "__TEXT", 6);
    w64(lc + 0x18, 0x100000000ULL); w64(lc + 0x20, 0x4000);
    w64(lc + 0x28, 0); w64(lc + 0x30, 0x4000);
    w32(lc + 0x38, 5); w32(lc + 0x3C, 5); // R|X
    // LC_UNIXTHREAD (arm64 state: flavor=6, count=68)
    size_t ut = lc + 72;
    w32(ut + 0x00, 0x5); w32(ut + 0x04, 16 + 68 * 4);
    w32(ut + 0x08, 6); w32(ut + 0x0C, 68);
    w64(ut + 0x10 + 32 * 8, 0x100001000ULL); // PC
    // Code at 0x1000:
    // 0x1000: adr x1, #0x20 (0x1020) -> 0x10000101
    w32(0x1000, 0x10000101);
    // 0x1004: mov x0, #1 -> 0xD2800020
    w32(0x1004, 0xD2800020);
    // 0x1008: mov x2, #18 -> 0xD2800242
    w32(0x1008, 0xD2800242);
    // 0x100C: mov x16, #4 -> 0xD2800090
    w32(0x100C, 0xD2800090);
    // 0x1010: svc #0x80 -> 0xD4001001
    w32(0x1010, 0xD4001001);
    // 0x1014: mov x0, #0 -> 0xD2800000
    w32(0x1014, 0xD2800000);
    // 0x1018: mov x16, #1 -> 0xD2800030
    w32(0x1018, 0xD2800030);
    // 0x101C: svc #0x80 -> 0xD4001001
    w32(0x101C, 0xD4001001);
    memcpy(&bin[0x1020], "HELLO_CINNAMONIUM\n", 18);

    std::string err;
    auto task = kern.spawn_bytes("/selftest", bin, {"/selftest"}, {}, &err);
    if (!task) {
        return [NSString stringWithFormat:@"spawn_bytes failed: %s", err.c_str()];
    }
    int exitCode = kern.run_task_blocking(*task);
    std::string captured = kern.vfs().take_captured_stdout();
    NSString *out = [NSString stringWithFormat:@"exit=%d stdout=\"%@\"",
                     exitCode,
                     [NSString stringWithUTF8String:captured.c_str()] ?: @""];
    cinna_tl_log(out.UTF8String);
    return out;
}

- (void)stop {
    henge_vm_stop();
    _watchSession.reset();
    _kernel.reset();
    _macVm.reset();
    _surfaces.reset();
    _metal.reset();
}

@end
