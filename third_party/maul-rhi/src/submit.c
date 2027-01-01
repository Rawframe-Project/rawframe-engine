// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The view of a submitted frame: the frame's resources, kept passes with
// the resources they declare, barriers, commands, uploads and readback
// ring, built in tables the device allocated for them, as its driver
// reads them.

#include "device_core.h"
#include "invariant.h"

#include <stdatomic.h>

// A frame resource as its driver sees it.
static mrhiDriverResource ViewResource(const mrhiFrameResource* resource)
{
    mrhiDriverResource view = {
        .needed = resource->firstPass != 0,
        .sealed = resource->sealed || resource->unsealedAt != 0,
        .handle = resource->handle,
        .size = resource->size,
        .usage = resource->usage,
        .memoryOffset = resource->memoryOffset,
        .memoryBytes = resource->memoryBytes,
        .sharedWait = resource->shared ? resource->turn : 0,
        .sharedSignal = resource->handOver ? resource->turn + 1 : 0,
    };
    switch (resource->kind)
    {
    case mrhiFrameTexture:
        view.kind = mrhiDriverTransientTexture;
        view.texture = &resource->texture;
        break;
    case mrhiFrameBuffer:
        view.kind = mrhiDriverTransientBuffer;
        view.size = mrhiBufferAllocation(resource->size);
        break;
    case mrhiImportedTexture:
        view.kind = mrhiDriverDeviceTexture;
        view.texture = &resource->texture;
        break;
    case mrhiImportedBuffer:
        view.kind = mrhiDriverDeviceBuffer;
        view.size = mrhiBufferAllocation(resource->size);
        break;
    case mrhiSurfaceImage:
        view.kind = mrhiDriverSurfaceImage;
        view.texture = &resource->texture;
        view.image = resource->image;
        view.timed = resource->timed;
        view.targetNs = resource->targetNs;
        break;
    }
    return view;
}

// A kept pass as its driver sees it, its declared resources copied from
// the next free entry of the accesses' table on.
static mrhiDriverPass ViewPass(const mrhiDevice* device, uint32_t index, uint32_t* accessAt)
{
    const mrhiFramePass* pass = &device->framePasses[index];
    mrhiDriverAccess* accesses = &device->driverAccesses[*accessAt];
    for (uint32_t i = 0; i < pass->useCount; ++i)
    {
        const mrhiFrameUse* use = &device->frameUses[pass->firstUse + i];
        accesses[i] = (mrhiDriverAccess){.resource = use->resource, .state = use->state};
    }
    *accessAt += pass->useCount;
    mrhiDriverPass view = {
        .id = {index + 1, device->frameSerial},
        .passClass = pass->runs,
        .label = pass->labelLength > 0 ? &device->frameLabels[(size_t)index * MRHI_MAX_LABEL_BYTES]
                                       : nullptr,
        .labelLength = pass->labelLength,
        .colorTargetCount = pass->colorTargetCount,
        .depthTarget = pass->depthTarget,
        .depthStore = pass->depthStore,
        .stencilStore = pass->stencilStore,
        .width = pass->width,
        .height = pass->height,
        .viewCount = pass->viewCount,
        .occlusionSet = pass->occlusionHandle,
        .timestampSet = pass->timestampSet,
        .heap = pass->heap,
        .accesses = accesses,
        .accessCount = pass->useCount,
        .timestampBegin = pass->timestampBegin,
        .timestampEnd = pass->timestampEnd,
        .firstChunk = pass->firstChunk,
        .commandTypes = pass->commandTypes,
        .native = pass->native,
        .nativeCommands = pass->nativeCommands,
    };
    for (uint32_t c = 0; c < MRHI_PASS_CLASSES; ++c)
    {
        uint32_t wait = pass->waitFor[c];
        view.waitFor[c] = (mrhiPassId){wait, wait == 0 ? 0 : device->frameSerial};
    }
    for (uint32_t i = 0; i < pass->colorTargetCount; ++i)
    {
        view.colorTargets[i] = pass->colorTargets[i];
        view.colorStores[i] = pass->colorStores[i];
    }
    return view;
}

void mrhiViewFrame(mrhiDevice* device, mrhiDriverFrame* frameOut)
{
    for (uint32_t i = 0; i < device->frameResourceCount; ++i)
    {
        device->driverResources[i] = ViewResource(&device->frameResources[i]);
    }
    uint32_t kept = 0;
    // Every pass's uses fit the table, which holds a frame's accesses.
    uint32_t accessAt = 0;
    for (uint32_t i = 0; i < device->framePassCount; ++i)
    {
        if (device->framePasses[i].kept)
        {
            device->driverPasses[kept++] = ViewPass(device, i, &accessAt);
        }
    }
    // A pass that found the arena or the staging full refused the frame
    // before this, so neither counter is past its room.
    uint64_t staged = atomic_load_explicit(&device->stagingTaken, memory_order_relaxed);
    uint32_t chunks = atomic_load_explicit(&device->frameChunksTaken, memory_order_relaxed);
    MRHI_ASSERT(staged <= device->budgets.frameUploadBytes && chunks <= device->frameChunkCount);
    *frameOut = (mrhiDriverFrame){
        .resources = device->driverResources,
        .resourceCount = device->frameResourceCount,
        .passes = device->driverPasses,
        .passCount = kept,
        .barriers = device->frameBarriers,
        .barrierCount = device->frameBarrierCount,
        .chunks = device->frameChunks,
        .chunkCount = chunks,
        .staging = device->uploadRegions[device->stagingRegion],
        .stagingRegion = device->stagingRegion,
        .stagingBytes = staged,
        .readbackRing = device->readbackRing,
        .readbackBytes = device->budgets.readbackBytes,
        .memoryBytes = device->frameMemory,
    };
}
