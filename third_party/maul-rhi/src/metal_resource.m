// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's objects. Buffers and textures live in private
// memory, since the frame graph fills and reads them; a transient
// render target lives in tile memory where the device keeps one there.
// A texture with view formats, or with stencil, which a view sees as
// X32_Stencil8, may be viewed in another pixel format. Samplers are
// made to sit in argument buffers, for the heaps, and a heap is a buffer
// in shared memory whose entries are written in place.

#include "metal_resource.h"

#include "capabilities_core.h"
#include "invariant.h"
#include "metal_names.h"
#include "vertex_range.h"

#include <string.h>

static uint64_t HandleOf(id object)
{
    return (uint64_t)(uintptr_t)(void*)object;
}

id mrhiMetalObject(uint64_t handle)
{
    MRHI_ASSERT(handle != 0);
    return (id)(void*)(uintptr_t)handle;
}

void mrhiMetalRelease(uint64_t handle)
{
    [mrhiMetalObject(handle) release];
}

// The bytes a buffer is made with: one with the vertex usage has room past
// its end (vertex_range.h).
static NSUInteger BufferBytes(id<MTLDevice> device, const mrhiBufferDef* def)
{
    const mrhiVertexRoom room = {.bytes = MRHI_VERTEX_ROOM_BYTES,
                                 .largest = device.maxBufferLength};
    return (NSUInteger)((def->usage & mrhi_bufferVertex) != 0 ? mrhiVertexBytes(def->size, &room)
                                                              : def->size);
}

mrhiResult mrhiMetalCreateBuffer(id<MTLDevice> device, const mrhiBufferDef* def,
                                 uint64_t* handleOut)
{
    @autoreleasepool
    {
        id<MTLBuffer> buffer = [device newBufferWithLength:BufferBytes(device, def)
                                                   options:MTLResourceStorageModePrivate];
        *handleOut = HandleOf(buffer);
        if (buffer == nil)
        {
            return mrhi_errorMemory;
        }
        if (def->labelLength > 0)
        {
            buffer.label = mrhiMetalLabel(def->label, def->labelLength);
        }
    }
    return mrhi_success;
}

// Whether a transient render target lives in tile memory: on Apple
// family GPUs, which keep memoryless textures.
static bool IsMemoryless(id<MTLDevice> device, const mrhiTextureDef* def)
{
    return (def->usage & mrhi_textureTransient) != 0 && [device supportsFamily:MTLGPUFamilyApple1];
}

MTLTextureUsage mrhiMetalTextureUsage(const mrhiTextureDef* def)
{
    MTLTextureUsage usage = MTLTextureUsageUnknown;
    usage |= (def->usage & mrhi_textureSampled) != 0 ? MTLTextureUsageShaderRead : 0;
    usage |= (def->usage & mrhi_textureStorage) != 0
                 ? MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite
                 : 0;
    // Every depth texture, so that its first frame clears it in a render
    // pass.
    usage |= (def->usage & mrhi_textureRenderTarget) != 0 || mrhiFormatHasDepth(def->format)
                 ? MTLTextureUsageRenderTarget
                 : 0;
    bool views = def->format == mrhi_formatDepthStencil;
    for (int i = 0; i < MRHI_VIEW_FORMATS; ++i)
    {
        views = views || def->viewFormats[i] != mrhi_formatNone;
    }
    return usage | (views ? MTLTextureUsagePixelFormatView : 0);
}

// A texture's descriptor in private memory, which the caller's
// autorelease pool owns.
static MTLTextureDescriptor* Describe(const mrhiTextureDef* def)
{
    MTLTextureDescriptor* descriptor = [[[MTLTextureDescriptor alloc] init] autorelease];
    bool volume = def->kind == mrhi_texture3d;
    // A cube array of layers out of sixes is a 2D array, which Metal
    // views as cubes and cube arrays too.
    bool cube = def->kind == mrhi_textureCube ||
                (def->kind == mrhi_textureCubeArray && def->depthOrLayers % 6 == 0);
    mrhiTextureKind kind =
        def->kind == mrhi_textureCubeArray && !cube ? mrhi_texture2dArray : def->kind;
    descriptor.textureType = mrhiMetalTextureType(kind, def->sampleCount);
    descriptor.pixelFormat = mrhiMetalFormat(def->format);
    descriptor.width = def->width;
    descriptor.height = def->height;
    descriptor.depth = volume ? def->depthOrLayers : 1;
    descriptor.arrayLength = volume ? 1 : cube ? def->depthOrLayers / 6 : def->depthOrLayers;
    descriptor.mipmapLevelCount = def->mipLevels;
    descriptor.sampleCount = def->sampleCount;
    descriptor.usage = mrhiMetalTextureUsage(def);
    descriptor.storageMode = MTLStorageModePrivate;
    return descriptor;
}

mrhiResult mrhiMetalCreateTexture(id<MTLDevice> device, const mrhiTextureDef* def,
                                  uint64_t* handleOut)
{
    @autoreleasepool
    {
        MTLTextureDescriptor* descriptor = Describe(def);
        if (IsMemoryless(device, def))
        {
            descriptor.storageMode = MTLStorageModeMemoryless;
        }
        id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
        *handleOut = HandleOf(texture);
        if (texture == nil)
        {
            return mrhi_errorMemory;
        }
        if (def->labelLength > 0)
        {
            texture.label = mrhiMetalLabel(def->label, def->labelLength);
        }
    }
    return mrhi_success;
}

mrhiResult mrhiMetalCreateView(uint64_t texture, const mrhiViewDef* def, uint64_t* handleOut)
{
    @autoreleasepool
    {
        id<MTLTexture> source = mrhiMetalObject(texture);
        MTLPixelFormat format = mrhiMetalAspectFormat(mrhiMetalFormat(def->format), def->aspect);
        MTLTextureType type = mrhiMetalTextureType(def->kind, (uint32_t)source.sampleCount);
        id<MTLTexture> view =
            [source newTextureViewWithPixelFormat:format
                                      textureType:type
                                           levels:NSMakeRange(def->baseMip, def->mipCount)
                                           slices:NSMakeRange(def->baseLayer, def->layerCount)];
        *handleOut = HandleOf(view);
        if (view == nil)
        {
            return mrhi_errorPlatform;
        }
        if (def->labelLength > 0)
        {
            view.label = mrhiMetalLabel(def->label, def->labelLength);
        }
    }
    return mrhi_success;
}

mrhiResult mrhiMetalCreateSampler(id<MTLDevice> device, const mrhiSamplerDef* def,
                                  uint64_t* handleOut)
{
    @autoreleasepool
    {
        MTLSamplerDescriptor* descriptor = [[[MTLSamplerDescriptor alloc] init] autorelease];
        descriptor.minFilter = def->minFilter == mrhi_filterLinear ? MTLSamplerMinMagFilterLinear
                                                                   : MTLSamplerMinMagFilterNearest;
        descriptor.magFilter = def->magFilter == mrhi_filterLinear ? MTLSamplerMinMagFilterLinear
                                                                   : MTLSamplerMinMagFilterNearest;
        descriptor.mipFilter = def->mipFilter == mrhi_filterLinear ? MTLSamplerMipFilterLinear
                                                                   : MTLSamplerMipFilterNearest;
        descriptor.sAddressMode = mrhiMetalAddress(def->addressU);
        descriptor.tAddressMode = mrhiMetalAddress(def->addressV);
        descriptor.rAddressMode = mrhiMetalAddress(def->addressW);
        descriptor.lodMinClamp = def->lodMin;
        descriptor.lodMaxClamp = def->lodMax;
        // Metal takes 1 to 16.
        descriptor.maxAnisotropy = def->maxAnisotropy < 16 ? def->maxAnisotropy : 16;
        if (def->compare != mrhi_compareNone)
        {
            descriptor.compareFunction = mrhiMetalCompare(def->compare);
        }
        descriptor.supportArgumentBuffers = YES;
        if (def->labelLength > 0)
        {
            descriptor.label = mrhiMetalLabel(def->label, def->labelLength);
        }
        id<MTLSamplerState> sampler = [device newSamplerStateWithDescriptor:descriptor];
        *handleOut = HandleOf(sampler);
        if (sampler == nil)
        {
            return mrhi_errorPlatform;
        }
    }
    return mrhi_success;
}

mrhiResult mrhiMetalCreateHeap(id<MTLDevice> device, uint64_t resourcesAt, uint32_t entries,
                               const char* label, size_t labelLength, uint64_t* handleOut)
{
    uint64_t bytes = resourcesAt + (uint64_t)entries * MRHI_METAL_HEAP_ENTRY_BYTES;
    @autoreleasepool
    {
        id<MTLBuffer> buffer = [device newBufferWithLength:bytes
                                                   options:MTLResourceStorageModeShared];
        *handleOut = HandleOf(buffer);
        if (buffer == nil)
        {
            return mrhi_errorMemory;
        }
        memset(buffer.contents, 0, bytes);
        if (labelLength > 0)
        {
            buffer.label = mrhiMetalLabel(label, labelLength);
        }
    }
    return mrhi_success;
}

// Writes an entry's 8 bytes at its offset in a heap.
static void WriteEntry(uint64_t heap, uint64_t at, uint64_t value)
{
    id<MTLBuffer> buffer = mrhiMetalObject(heap);
    MRHI_ASSERT(at + MRHI_METAL_HEAP_ENTRY_BYTES <= buffer.length);
    memcpy((unsigned char*)buffer.contents + at, &value, sizeof(value));
}

// A resource id's 8 bytes.
static uint64_t ValueOf(MTLResourceID resource) API_AVAILABLE(macos(13.0), ios(16.0))
{
    uint64_t value = 0;
    static_assert(sizeof(resource) == sizeof(value), "a resource id is 8 bytes");
    memcpy(&value, &resource, sizeof(value));
    return value;
}

void mrhiMetalWriteHeapEntry(uint64_t heap, uint64_t resourcesAt, uint32_t index,
                             const mrhiDriverHeapEntry* entry)
{
    uint64_t value = 0;
    // Heaps are granted only from macOS 13 and iOS 16.
    if (@available(macOS 13.0, iOS 16.0, *))
    {
        if (entry->kind == mrhi_heapStorageBuffer)
        {
            id<MTLBuffer> buffer = mrhiMetalObject(entry->handle);
            value = buffer.gpuAddress + entry->offset;
        }
        else
        {
            id<MTLTexture> view = mrhiMetalObject(entry->handle);
            value = ValueOf(view.gpuResourceID);
        }
    }
    WriteEntry(heap, resourcesAt + (uint64_t)index * MRHI_METAL_HEAP_ENTRY_BYTES, value);
}

void mrhiMetalWriteHeapSampler(uint64_t heap, uint32_t index, uint64_t sampler)
{
    uint64_t value = 0;
    if (@available(macOS 13.0, iOS 16.0, *))
    {
        id<MTLSamplerState> state = mrhiMetalObject(sampler);
        value = ValueOf(state.gpuResourceID);
    }
    WriteEntry(heap, (uint64_t)index * MRHI_METAL_HEAP_ENTRY_BYTES, value);
}

id<MTLCounterSet> mrhiMetalTimestampCounters(id<MTLDevice> device)
{
    for (id<MTLCounterSet> set in device.counterSets)
    {
        if ([set.name isEqualToString:MTLCommonCounterSetTimestamp])
        {
            return set;
        }
    }
    return nil;
}

bool mrhiMetalIsTimestamps(uint64_t set)
{
    return [mrhiMetalObject(set) conformsToProtocol:@protocol(MTLCounterSampleBuffer)];
}

// A timestamp set: a sample per query, one for a set of none, since
// Metal takes no empty sample buffer.
static mrhiResult CreateTimestamps(id<MTLDevice> device, const mrhiQuerySetDef* def,
                                   uint64_t* handleOut)
{
    MRHI_ASSERT(def->count <= MRHI_MAX_QUERY_SET_QUERIES);
    MTLCounterSampleBufferDescriptor* describe =
        [[MTLCounterSampleBufferDescriptor new] autorelease];
    describe.counterSet = mrhiMetalTimestampCounters(device);
    describe.sampleCount = def->count > 0 ? def->count : 1;
    describe.storageMode = MTLStorageModeShared;
    if (def->labelLength > 0)
    {
        describe.label = mrhiMetalLabel(def->label, def->labelLength);
    }
    NSError* error = nil;
    id<MTLCounterSampleBuffer> samples = [device newCounterSampleBufferWithDescriptor:describe
                                                                                error:&error];
    *handleOut = HandleOf(samples);
    // The one maker that says why.
    bool memory = [error.domain isEqualToString:MTLCounterErrorDomain] &&
                  error.code == MTLCounterSampleBufferErrorOutOfMemory;
    return samples != nil ? mrhi_success : memory ? mrhi_errorMemory : mrhi_errorPlatform;
}

mrhiResult mrhiMetalCreateQuerySet(id<MTLDevice> device, const mrhiQuerySetDef* def,
                                   uint64_t* handleOut)
{
    MRHI_ASSERT(def->kind == mrhi_queryOcclusion || def->kind == mrhi_queryTimestamp);
    @autoreleasepool
    {
        if (def->kind == mrhi_queryTimestamp)
        {
            return CreateTimestamps(device, def, handleOut);
        }
        id<MTLBuffer> results = [device newBufferWithLength:(NSUInteger)def->count * 8
                                                    options:MTLResourceStorageModePrivate];
        *handleOut = HandleOf(results);
        if (results == nil)
        {
            return mrhi_errorMemory;
        }
        if (def->labelLength > 0)
        {
            results.label = mrhiMetalLabel(def->label, def->labelLength);
        }
    }
    return mrhi_success;
}

void mrhiMetalTextureMemory(id<MTLDevice> device, const mrhiTextureDef* def, uint64_t* bytesOut,
                            uint64_t* alignmentOut)
{
    @autoreleasepool
    {
        MTLSizeAndAlign needs = [device heapTextureSizeAndAlignWithDescriptor:Describe(def)];
        *bytesOut = IsMemoryless(device, def) ? 0 : needs.size;
        *alignmentOut = needs.align;
    }
}

void mrhiMetalBufferMemory(id<MTLDevice> device, const mrhiBufferDef* def, uint64_t* bytesOut,
                           uint64_t* alignmentOut)
{
    MTLSizeAndAlign needs = [device heapBufferSizeAndAlignWithLength:BufferBytes(device, def)
                                                             options:MTLResourceStorageModePrivate];
    *bytesOut = needs.size;
    *alignmentOut = needs.align;
}
