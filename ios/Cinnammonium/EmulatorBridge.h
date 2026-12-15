#import <Foundation/Foundation.h>
#import <QuartzCore/CAMetalLayer.h>

NS_ASSUME_NONNULL_BEGIN

@interface CinnaProfileInfo : NSObject
@property (nonatomic, copy) NSString *profileId;
@property (nonatomic, copy) NSString *osFamily;
@property (nonatomic, copy) NSString *arch;
@property (nonatomic, copy) NSString *hwMachine;
@property (nonatomic, assign) uint32_t screenWidth;
@property (nonatomic, assign) uint32_t screenHeight;
@property (nonatomic, assign) BOOL isFullSystemVM;
@end

@interface CinnaEmulatorBridge : NSObject
+ (NSArray<CinnaProfileInfo *> *)availableProfiles;

// JIT & W^X Engine Controls (StikDebug / BreakpointJIT / DualMap / Flip / MAP_JIT)
+ (void)installJitTrapHandler;
- (BOOL)prewarmJitWithSizeMB:(NSUInteger)sizeMB wxMode:(NSInteger)wxMode;
- (NSString *)jitStatusSummary;
- (BOOL)isJitAllocated;
- (void)setVerboseLogging:(BOOL)enabled;
- (NSString *)recentRuntimeLogs;

// Boot a real watchOS/iOS/iPadOS/macOS .ipsw directly on iOS.
- (BOOL)bootWatchIpsw:(NSString *)ipswPath
              workDir:(NSString *)workDir
           metalLayer:(nullable CAMetalLayer *)layer
             progress:(nullable void (^)(NSString *stage, float progress))progress
                error:(NSError * _Nullable * _Nullable)error;

// Boot from an already-extracted rootfs.
- (BOOL)bootProfile:(NSString *)profileId
             rootfs:(NSString *)rootfsPath
            overlay:(NSString *)overlayPath
         metalLayer:(nullable CAMetalLayer *)layer
              error:(NSError * _Nullable * _Nullable)error;

// Extract key Apple OS directories (/usr/lib/dyld, dyld_shared_cache, Carousel/SpringBoard/Finder) from a decrypted DMG.
- (BOOL)extractDmgAtPath:(NSString *)dmgPath
               toRootfs:(NSString *)rootfsPath
                  error:(NSError * _Nullable * _Nullable)error;

// Boot extracted guest /sbin/launchd (or target daemon) through Usermode XNU + AArch64 DBT
- (BOOL)bootUsermodeGuestFromRootfs:(NSString *)rootfsPath
                            overlay:(NSString *)overlayPath
                          profileId:(NSString *)profileId
                         metalLayer:(nullable CAMetalLayer *)layer
                              error:(NSError * _Nullable * _Nullable)error;

// Load & execute an extracted arm64 Mach-O natively in-process using Henge's tl_load + StikJIT split-W^X memory.
- (BOOL)launchInProcessMachO:(NSString *)machoPath
                       error:(NSError * _Nullable * _Nullable)error;

- (void)attachMetalLayer:(CAMetalLayer *)layer;

// Henge Full-System macOS VM (vmapple)
- (BOOL)prewarmHengeJitWithSizeMB:(NSUInteger)sizeMB;
- (BOOL)installMacOSFromIpsw:(NSString *)ipswPath
                     romPath:(NSString *)romPath
                     workDir:(NSString *)workDir
                       ramMB:(NSUInteger)ramMB
                        cpus:(NSInteger)cpus
                    progress:(nullable void (^)(NSInteger step, double progress))progress
                       error:(NSError * _Nullable * _Nullable)error;
- (BOOL)bootMacOSFromWorkDir:(NSString *)workDir
                     romPath:(NSString *)romPath
                       ramMB:(NSUInteger)ramMB
                        cpus:(NSInteger)cpus
                  metalLayer:(nullable CAMetalLayer *)layer
                       error:(NSError * _Nullable * _Nullable)error;
- (void)stopMacOS;
- (NSInteger)macOSState;
- (uint64_t)macOSBlocksExecuted;
- (uint64_t)macOSGpuFrames;
- (void)attachHengeMetalLayer:(CAMetalLayer *)layer;
- (void)sendMacPointerAtX:(double)normX y:(double)normY;
- (void)sendMacMouseMoveDX:(int)dx dy:(int)dy;
- (void)sendMacMouseButton:(NSInteger)button down:(BOOL)down;
- (void)sendMacKeyCode:(uint16_t)linuxKeyCode down:(BOOL)down;

// Self-test: runs a minimal arm64 Mach-O through Usermode XNU + DBT and returns captured stdout
- (NSString *)runGuestSelfTest;

// Virtualized Apple Watch HID inputs
- (void)sendTouchX:(float)normX y:(float)normY pressure:(float)pressure phase:(uint8_t)phase;
- (void)sendDigitalCrownScroll:(float)deltaDetents;
- (void)sendCrownButton:(BOOL)pressed;
- (void)sendSideButton:(BOOL)pressed;
- (void)sendActionButton:(BOOL)pressed;
- (void)setWristDetected:(BOOL)onWrist;

- (void)stop;
@end

NS_ASSUME_NONNULL_END
