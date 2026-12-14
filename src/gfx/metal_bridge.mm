#include "gfx/metal_bridge.h"
#include <algorithm>

#if defined(__APPLE__)
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

namespace cinna::gfx {

struct MetalBridgeImpl {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    CAMetalLayer* layer = nil;
    id<MTLTexture> staging = nil;
    uint32_t tex_w = 0;
    uint32_t tex_h = 0;
};

MetalBridge::MetalBridge() {
    auto* m = new MetalBridgeImpl();
    m->device = MTLCreateSystemDefaultDevice();
    if (m->device) {
        m->queue = [m->device newCommandQueue];
    }
    impl_ = m;
}

MetalBridge::~MetalBridge() {
    delete static_cast<MetalBridgeImpl*>(impl_);
    impl_ = nullptr;
}

bool MetalBridge::attach_layer(void* ca_metal_layer) {
    auto* m = static_cast<MetalBridgeImpl*>(impl_);
    if (!m || !m->device || !ca_metal_layer) return false;
    m->layer = (__bridge CAMetalLayer*)ca_metal_layer;
    m->layer.device = m->device;
    m->layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    m->layer.framebufferOnly = NO;
    return true;
}

void MetalBridge::present_surface(const Surface& surface) {
    auto* m = static_cast<MetalBridgeImpl*>(impl_);
    if (!m || !m->layer || !m->queue || surface.width == 0 || surface.height == 0) return;

    @autoreleasepool {
        if (!m->staging || m->tex_w != surface.width || m->tex_h != surface.height) {
            MTLTextureDescriptor* desc = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                             width:surface.width
                                            height:surface.height
                                         mipmapped:NO];
            desc.usage = MTLTextureUsageShaderRead;
            m->staging = [m->device newTextureWithDescriptor:desc];
            m->tex_w = surface.width;
            m->tex_h = surface.height;
        }
        MTLRegion region = MTLRegionMake2D(0, 0, surface.width, surface.height);
        [m->staging replaceRegion:region
                      mipmapLevel:0
                        withBytes:surface.pixels.data()
                      bytesPerRow:surface.bytes_per_row];

        id<CAMetalDrawable> drawable = [m->layer nextDrawable];
        if (!drawable) return;

        id<MTLCommandBuffer> cmd = [m->queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cmd blitCommandEncoder];
        MTLSize copySize = MTLSizeMake(
            std::min<NSUInteger>(surface.width, drawable.texture.width),
            std::min<NSUInteger>(surface.height, drawable.texture.height),
            1);
        [blit copyFromTexture:m->staging
                  sourceSlice:0
                  sourceLevel:0
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:copySize
                    toTexture:drawable.texture
             destinationSlice:0
             destinationLevel:0
            destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
        [cmd presentDrawable:drawable];
        [cmd commit];
    }
}

bool MetalBridge::submit_metal_command_stream(const uint8_t* data, size_t len) {
    // Hook for Henge pvg_metal.m / IOAcceleratorES command stream replay.
    return data != nullptr && len > 0 && impl_ != nullptr;
}

} // namespace cinna::gfx
#endif
