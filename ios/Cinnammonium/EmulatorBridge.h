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

// Boot a real watchOS .ipsw directly on iOS (streaming extraction + NanoRegistry stubs + Metal presenter).
- (BOOL)bootWatchIpsw:(NSString *)ipswPath
              workDir:(NSString *)workDir
           metalLayer:(nullable CAMetalLayer *)layer
             progress:(nullable void (^)(NSString *stage, float progress))progress
                error:(NSError * _Nullable * _Nullable)error;

// Boot from an already-extracted rootfs (watchOS / iOS / iPadOS / macOS).
- (BOOL)bootProfile:(NSString *)profileId
             rootfs:(NSString *)rootfsPath
            overlay:(NSString *)overlayPath
         metalLayer:(nullable CAMetalLayer *)layer
              error:(NSError * _Nullable * _Nullable)error;

// Attach or re-attach the live CAMetalLayer presenter once the display view appears.
- (void)attachMetalLayer:(CAMetalLayer *)layer;

// Virtualized Apple Watch HID inputs (routed to iDroid-style WatchHidHub)
- (void)sendTouchX:(float)normX y:(float)normY pressure:(float)pressure phase:(uint8_t)phase;
- (void)sendDigitalCrownScroll:(float)deltaDetents;
- (void)sendCrownButton:(BOOL)pressed;
- (void)sendSideButton:(BOOL)pressed;
- (void)sendActionButton:(BOOL)pressed;
- (void)setWristDetected:(BOOL)onWrist;

- (void)stop;
@end

NS_ASSUME_NONNULL_END
