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

    NSString *dyldDst = [rootfsPath stringByAppendingPathComponent:@"usr/lib/dyld"];
    NSString *scDst   = [rootfsPath stringByAppendingPathComponent:@"System/Library/Caches/com.apple.dyld"];
    NSString *notDst  = [rootfsPath stringByAppendingPathComponent:@"usr/sbin/notifyd"];
    NSString *cfpDst  = [rootfsPath stringByAppendingPathComponent:@"usr/sbin/cfprefsd"];
    NSString *bbDst   = [rootfsPath stringByAppendingPathComponent:@"usr/libexec/backboardd"];
    NSString *cslDst  = [rootfsPath stringByAppendingPathComponent:@"System/Library/CoreServices/Carousel.app"];
    NSString *sbDst   = [rootfsPath stringByAppendingPathComponent:@"System/Library/CoreServices/SpringBoard.app"];
    NSString *fndDst  = [rootfsPath stringByAppendingPathComponent:@"System/Library/CoreServices/Finder.app"];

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

- (void)stop {
    _watchSession.reset();
    _kernel.reset();
    _macVm.reset();
    _surfaces.reset();
    _metal.reset();
}

@end
