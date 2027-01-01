// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's objects: buffers, textures, views, samplers, query
// sets and heaps, each a retained Metal object whose pointer is its
// handle, which the device releases once no frame can read it
// (metal_device.m). Included by the driver's Objective-C files only.

#ifndef MAUL_RHI_SRC_METAL_RESOURCE_H
#define MAUL_RHI_SRC_METAL_RESOURCE_H

#include "driver.h"

#import <Metal/Metal.h>

// The object a handle holds, not retained again.
id mrhiMetalObject(uint64_t handle);

// Releases the object a handle holds.
void mrhiMetalRelease(uint64_t handle);

// Each maker answers success with the handle, never zero. Metal says nothing
// of why it makes none: of a buffer or a texture, whose size and format the
// core has checked, it is mrhi_errorMemory, and of a view or a sampler, which
// take none, mrhi_errorPlatform.
mrhiResult mrhiMetalCreateBuffer(id<MTLDevice> device, const mrhiBufferDef* def,
                                 uint64_t* handleOut);
mrhiResult mrhiMetalCreateTexture(id<MTLDevice> device, const mrhiTextureDef* def,
                                  uint64_t* handleOut);
mrhiResult mrhiMetalCreateView(uint64_t texture, const mrhiViewDef* def, uint64_t* handleOut);
mrhiResult mrhiMetalCreateSampler(id<MTLDevice> device, const mrhiSamplerDef* def,
                                  uint64_t* handleOut);
// An occlusion query set is a buffer of 8 bytes per query, which render
// passes take as their visibility results; a timestamp query set is a
// counter sample buffer of the timestamp counter set, a sample per
// query, of which Metal does say when it has no memory. Metal makes at most
// MRHI_METAL_SAMPLE_BUFFERS of those on a device; past them the maker answers
// mrhi_errorPlatform.
#define MRHI_METAL_SAMPLE_BUFFERS 32
mrhiResult mrhiMetalCreateQuerySet(id<MTLDevice> device, const mrhiQuerySetDef* def,
                                   uint64_t* handleOut);

// A heap is a buffer in shared memory of 8-byte entries, the sampler
// heap's first and the resource heap's after them, at resourcesAt bytes:
// a sampler's or texture view's resource id, or a buffer range's GPU
// address. Every heap of a device keeps room for the device's sampler
// entries, so that its resources lie at the same offset in each, which
// the device chooses; shaders
// read each heap as an argument buffer bound at that offset. A heap is
// made with every entry zero, and an entry is written in place, since no
// running frame reads it.
#define MRHI_METAL_HEAP_ENTRY_BYTES 8
mrhiResult mrhiMetalCreateHeap(id<MTLDevice> device, uint64_t resourcesAt, uint32_t entries,
                               const char* label, size_t labelLength, uint64_t* handleOut);
void mrhiMetalWriteHeapEntry(uint64_t heap, uint64_t resourcesAt, uint32_t index,
                             const mrhiDriverHeapEntry* entry);
void mrhiMetalWriteHeapSampler(uint64_t heap, uint32_t index, uint64_t sampler);

// Whether a query set's handle holds a timestamp set's counter sample
// buffer.
MRHI_NODISCARD bool mrhiMetalIsTimestamps(uint64_t set);

// The device's timestamp counter set, or nil for a device without one.
id<MTLCounterSet> mrhiMetalTimestampCounters(id<MTLDevice> device);

// The Metal usage a texture's def asks for.
MTLTextureUsage mrhiMetalTextureUsage(const mrhiTextureDef* def);

// The bytes and alignment a texture or buffer takes in a Metal heap; 0
// bytes for a transient texture on a device that keeps it in tile memory.
void mrhiMetalTextureMemory(id<MTLDevice> device, const mrhiTextureDef* def, uint64_t* bytesOut,
                            uint64_t* alignmentOut);
void mrhiMetalBufferMemory(id<MTLDevice> device, const mrhiBufferDef* def, uint64_t* bytesOut,
                           uint64_t* alignmentOut);

#endif // MAUL_RHI_SRC_METAL_RESOURCE_H
