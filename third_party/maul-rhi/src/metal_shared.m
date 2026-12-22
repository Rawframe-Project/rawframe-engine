// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's shared textures (metal_shared.h). A shared texture
// is an MTLTexture on its IOSurface, in shared storage, with its timeline
// surface kept as the texture's associated object, so that it lives as
// long as the texture. An opened surface is checked against the
// description before a texture is made on it: its size, its pixel
// format and that format's bytes per element, its one plane, rows Metal
// can use, and the bytes it takes.

#include "metal_shared.h"

#include "invariant.h"
#include "metal_names.h"
#include "metal_resource.h"

#include <mach/mach.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#if MRHI_METAL_SHARES

// The key the timeline surface is associated with its texture by: only
// its address matters.
static const char s_timelineKey = 0;

// IOSurface pixel formats, Core Video's four-character codes.
#define PIXEL_RGBA     0x52474241u // 'RGBA'
#define PIXEL_BGRA     0x42475241u // 'BGRA'
#define PIXEL_RGBA_F16 0x52476841u // 'RGhA'
#define PIXEL_BYTE     0x4C303038u // 'L008'

// A shareable format's IOSurface pixel format and bytes per element.
static void SurfaceFormatOf(mrhiFormat format, uint32_t* pixelOut, uint32_t* bytesOut)
{
    switch (format)
    {
    case mrhi_formatRgba16Float:
        *pixelOut = PIXEL_RGBA_F16;
        *bytesOut = 8;
        return;
    case mrhi_formatBgra8Unorm:
    case mrhi_formatBgra8UnormSrgb:
        *pixelOut = PIXEL_BGRA;
        *bytesOut = 4;
        return;
    default:
        *pixelOut = PIXEL_RGBA;
        *bytesOut = 4;
        return;
    }
}

// A new IOSurface of a width, height, pixel format and bytes per
// element, or NULL.
static IOSurfaceRef MakeSurface(uint32_t width, uint32_t height, uint32_t pixel, uint32_t bytes)
{
    size_t row = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, (size_t)width * bytes);
    NSDictionary* properties = @{
        (id)kIOSurfaceWidth : @(width),
        (id)kIOSurfaceHeight : @(height),
        (id)kIOSurfaceBytesPerElement : @(bytes),
        (id)kIOSurfaceBytesPerRow : @(row),
        (id)kIOSurfacePixelFormat : @(pixel),
    };
    return IOSurfaceCreate((CFDictionaryRef)properties);
}

// The 64-bit value a timeline surface holds.
static _Atomic uint64_t* ValueOf(IOSurfaceRef timeline)
{
    return IOSurfaceGetBaseAddress(timeline);
}

// Makes the texture of a def on a surface, with its timeline associated:
// its handle, or 0 when Metal makes none.
static uint64_t Hold(id<MTLDevice> device, const mrhiTextureDef* def, IOSurfaceRef surface,
                     IOSurfaceRef timeline)
{
    MTLTextureDescriptor* descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:mrhiMetalFormat(def->format)
                                                           width:def->width
                                                          height:def->height
                                                       mipmapped:NO];
    descriptor.usage = mrhiMetalTextureUsage(def);
    descriptor.storageMode = MTLStorageModeShared;
    id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor iosurface:surface plane:0];
    if (texture == nil)
    {
        return 0;
    }
    objc_setAssociatedObject(texture, &s_timelineKey, (id)timeline,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (def->labelLength > 0)
    {
        texture.label = mrhiMetalLabel(def->label, def->labelLength);
    }
    return (uint64_t)(uintptr_t)(void*)texture;
}

mrhiResult mrhiMetalMakeShared(id<MTLDevice> device, const mrhiTextureDef* def, uint64_t* handleOut)
{
    *handleOut = 0;
    @autoreleasepool
    {
        uint32_t pixel = 0;
        uint32_t bytes = 0;
        SurfaceFormatOf(def->format, &pixel, &bytes);
        IOSurfaceRef surface = MakeSurface(def->width, def->height, pixel, bytes);
        IOSurfaceRef timeline = surface != nullptr ? MakeSurface(8, 1, PIXEL_BYTE, 1) : nullptr;
        if (timeline != nullptr)
        {
            atomic_store_explicit(ValueOf(timeline), 0, memory_order_relaxed);
            *handleOut = Hold(device, def, surface, timeline);
        }
        if (timeline != nullptr)
        {
            CFRelease(timeline);
        }
        if (surface != nullptr)
        {
            CFRelease(surface);
        }
    }
    return *handleOut != 0 ? mrhi_success : mrhi_errorCapacity;
}

// The device's identity in a description: its registryID, zeros after.
static void Identify(id<MTLDevice> device, uint8_t adapterOut[MRHI_SHARED_ADAPTER_BYTES])
{
    uint64_t registry = device.registryID;
    memset(adapterOut, 0, MRHI_SHARED_ADAPTER_BYTES);
    memcpy(adapterOut, &registry, sizeof(registry));
}

mrhiResult mrhiMetalExportShared(id<MTLDevice> device, uint64_t texture,
                                 mrhiSharedTexture* sharedOut)
{
    id<MTLTexture> shared = mrhiMetalObject(texture);
    IOSurfaceRef timeline = mrhiMetalTimelineOf(texture);
    MRHI_ASSERT(timeline != nullptr && shared.iosurface != nullptr);
    mach_port_t memory = IOSurfaceCreateMachPort(shared.iosurface);
    mach_port_t value =
        memory != MACH_PORT_NULL ? IOSurfaceCreateMachPort(timeline) : MACH_PORT_NULL;
    if (value == MACH_PORT_NULL)
    {
        if (memory != MACH_PORT_NULL)
        {
            (void)mach_port_deallocate(mach_task_self(), memory);
        }
        return mrhi_errorPlatform;
    }
    uint64_t id = 0;
    while (id == 0)
    {
        arc4random_buf(&id, sizeof(id));
    }
    Identify(device, sharedOut->adapter);
    sharedOut->bytes = IOSurfaceGetAllocSize(shared.iosurface);
    sharedOut->memory = memory;
    sharedOut->timeline = value;
    sharedOut->id = id;
    return mrhi_success;
}

// The surface a port the program holds names, retained, or NULL.
static IOSurfaceRef Lookup(uint64_t port)
{
    return port <= UINT32_MAX ? IOSurfaceLookupFromMachPort((mach_port_t)port) : nullptr;
}

// Whether a surface is the texture the description and the def say, of
// one plane in the maker's pixel format, with rows Metal makes a texture
// on: Metal aborts the process, validation layer or not, on rows not
// aligned to its linear texture alignment.
MRHI_NODISCARD static bool IsDescribed(id<MTLDevice> device, IOSurfaceRef surface,
                                       const mrhiSharedTexture* shared, const mrhiTextureDef* def)
{
    uint32_t pixel = 0;
    uint32_t bytes = 0;
    SurfaceFormatOf(def->format, &pixel, &bytes);
    size_t row = IOSurfaceGetBytesPerRow(surface);
    NSUInteger alignment =
        [device minimumLinearTextureAlignmentForPixelFormat:mrhiMetalFormat(def->format)];
    return IOSurfaceGetWidth(surface) == def->width && IOSurfaceGetHeight(surface) == def->height &&
           IOSurfaceGetBytesPerElement(surface) == bytes &&
           IOSurfaceGetPixelFormat(surface) == pixel && IOSurfaceGetPlaneCount(surface) == 0 &&
           row >= (size_t)def->width * bytes && alignment != 0 && row % alignment == 0 &&
           IOSurfaceGetAllocSize(surface) == shared->bytes;
}

mrhiResult mrhiMetalImportShared(id<MTLDevice> device, const mrhiSharedTexture* shared,
                                 const mrhiTextureDef* def, uint64_t* handleOut)
{
    *handleOut = 0;
    uint8_t mine[MRHI_SHARED_ADAPTER_BYTES];
    Identify(device, mine);
    if (memcmp(mine, shared->adapter, sizeof(mine)) != 0)
    {
        return mrhi_errorUnsupported;
    }
    mrhiResult status = mrhi_success;
    @autoreleasepool
    {
        IOSurfaceRef surface = Lookup(shared->memory);
        IOSurfaceRef timeline = surface != nullptr ? Lookup(shared->timeline) : nullptr;
        if (timeline == nullptr)
        {
            status = mrhi_errorInvalid;
        }
        else if (!IsDescribed(device, surface, shared, def) || IOSurfaceGetAllocSize(timeline) < 8)
        {
            status = mrhi_errorPlatform;
        }
        else
        {
            // A surface Metal makes no texture on is memory other than
            // described, not a reached limit.
            *handleOut = Hold(device, def, surface, timeline);
            status = *handleOut != 0 ? mrhi_success : mrhi_errorPlatform;
        }
        if (timeline != nullptr)
        {
            CFRelease(timeline);
        }
        if (surface != nullptr)
        {
            CFRelease(surface);
        }
    }
    return status;
}

bool mrhiMetalSharedReady(uint64_t texture, uint64_t value)
{
    IOSurfaceRef timeline = mrhiMetalTimelineOf(texture);
    MRHI_ASSERT(timeline != nullptr);
    return atomic_load_explicit(ValueOf(timeline), memory_order_acquire) == value;
}

IOSurfaceRef mrhiMetalTimelineOf(uint64_t texture)
{
    return (IOSurfaceRef)objc_getAssociatedObject(mrhiMetalObject(texture), &s_timelineKey);
}

#else

mrhiResult mrhiMetalMakeShared(id<MTLDevice> device, const mrhiTextureDef* def, uint64_t* handleOut)
{
    (void)device;
    (void)def;
    *handleOut = 0;
    return mrhi_errorUnsupported;
}

mrhiResult mrhiMetalExportShared(id<MTLDevice> device, uint64_t texture,
                                 mrhiSharedTexture* sharedOut)
{
    (void)device;
    (void)texture;
    (void)sharedOut;
    return mrhi_errorUnsupported;
}

mrhiResult mrhiMetalImportShared(id<MTLDevice> device, const mrhiSharedTexture* shared,
                                 const mrhiTextureDef* def, uint64_t* handleOut)
{
    (void)device;
    (void)shared;
    (void)def;
    *handleOut = 0;
    return mrhi_errorUnsupported;
}

bool mrhiMetalSharedReady(uint64_t texture, uint64_t value)
{
    (void)texture;
    (void)value;
    return false;
}

IOSurfaceRef mrhiMetalTimelineOf(uint64_t texture)
{
    (void)texture;
    return nullptr;
}

#endif
