// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's kept transients (metal_transient.h). The first use of
// new memory is dear on Metal: the system prepares it as the GPU meets it,
// which for the targets of a game's frame took a laptop's GPU 4.5 ms of
// every frame, against 0.1 ms in memory used before. So a frame's
// transients are kept, whole sets of them, and a frame takes a set no
// running frame uses, the one used last first.
//
// From a frame's last completion on, its set's memory is purgeable: the
// system may take it back when it runs short, as when the program is in
// the background, and gives it anew at the next use. No frame needs what
// it held.
//
// Nothing else is noted between two uses: the frame that had a set has
// finished, and Metal tracks each resource's uses within a queue, as the
// lanes' events do between queues.

#include "metal_transient.h"

#include "host_clock.h"
#include "invariant.h"
#include "metal_resource.h"

// Lets the system take a resource's memory back, or no longer. A
// memoryless texture has none.
static void SetPurgeable(id object, bool purgeable)
{
    id<MTLResource> resource = object;
    if (resource.storageMode != MTLStorageModeMemoryless)
    {
        (void)[resource
            setPurgeableState:purgeable ? MTLPurgeableStateVolatile : MTLPurgeableStateNonVolatile];
    }
}

static uint64_t BytesOf(id object)
{
    id<MTLResource> resource = object;
    return resource.storageMode != MTLStorageModeMemoryless ? resource.allocatedSize : 0;
}

static void Release(mrhiMetalTransient* transients, uint32_t* count)
{
    for (uint32_t i = 0; i < *count; ++i)
    {
        [transients[i].object release];
        transients[i].object = nil;
    }
    *count = 0;
}

mrhiMetalTransients* mrhiMetalTakeSet(mrhiMetalTransients* sets, uint32_t count, uint64_t serial)
{
    mrhiMetalTransients* set = nullptr;
    for (uint32_t i = 0; i < count; ++i)
    {
        if (!sets[i].taken && (set == nullptr || sets[i].serial > set->serial))
        {
            set = &sets[i];
        }
    }
    MRHI_ASSERT(set != nullptr && set->usedCount == 0);
    set->taken = true;
    set->serial = serial;
    set->takenNs = mrhiHostNs();
    return set;
}

static id Make(id<MTLDevice> device, const mrhiDriverResource* resource)
{
    uint64_t handle = 0;
    if (resource->kind == mrhiDriverTransientBuffer)
    {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = resource->size;
        def.usage = resource->usage;
        (void)mrhiMetalCreateBuffer(device, &def, &handle);
    }
    else
    {
        mrhiTextureDef def = *resource->texture;
        def.usage = resource->usage;
        (void)mrhiMetalCreateTexture(device, &def, &handle);
    }
    return handle != 0 ? mrhiMetalObject(handle) : nil;
}

// Takes a kept transient of a shape, looking from where the last one was
// found on: whether there was one.
static bool TakeKept(mrhiMetalTransients* set, const mrhiTransientShape* shape,
                     mrhiMetalTransient* transientOut)
{
    for (uint32_t step = 0; step < set->keptCount; ++step)
    {
        uint32_t at = set->next + step;
        at = at < set->keptCount ? at : at - set->keptCount;
        mrhiMetalTransient* kept = &set->kept[at];
        if (kept->object != nil && mrhiIsSameShape(&kept->shape, shape))
        {
            *transientOut = *kept;
            kept->object = nil;
            SetPurgeable(transientOut->object, false);
            set->next = at + 1 < set->keptCount ? at + 1 : 0;
            return true;
        }
    }
    return false;
}

id mrhiMetalTakeTransient(mrhiMetalTransients* set, id<MTLDevice> device,
                          const mrhiDriverResource* resource)
{
    MRHI_ASSERT(set->taken && set->usedCount < set->limit);
    const mrhiTransientShape shape = mrhiShapeOfTransient(resource);
    mrhiMetalTransient transient = {0};
    if (!TakeKept(set, &shape, &transient))
    {
        transient.object = Make(device, resource);
        if (transient.object == nil)
        {
            return nil;
        }
        transient.shape = shape;
        transient.bytes = BytesOf(transient.object);
    }
    transient.usedNs = set->takenNs;
    set->used[set->usedCount++] = transient;
    return transient.object;
}

void mrhiMetalRestSet(const mrhiMetalTransients* set)
{
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        SetPurgeable(set->used[i].object, true);
    }
}

// Notes what the set's frame used, and gives the most one of its last
// frames did: a small frame between two large ones, as one that only
// uploads, lets nothing of theirs go.
static uint64_t MostBytes(mrhiMetalTransients* set)
{
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        bytes += set->used[i].bytes;
    }
    if (bytes >= set->mostBytes || mrhiHasRested(set->mostNs, set->takenNs))
    {
        set->mostBytes = bytes;
        set->mostNs = set->takenNs;
    }
    return set->mostBytes;
}

void mrhiMetalGiveSet(mrhiMetalTransients* set)
{
    // Those the frame left lie in the order they were last used.
    uint64_t room = MostBytes(set);
    uint32_t places = set->limit - set->usedCount;
    for (uint32_t i = set->keptCount; i > 0; --i)
    {
        mrhiMetalTransient* kept = &set->kept[i - 1];
        if (kept->object == nil)
        {
            continue;
        }
        if (mrhiHasRested(kept->usedNs, set->takenNs) || places == 0 || kept->bytes > room)
        {
            [kept->object release];
            kept->object = nil;
            continue;
        }
        --places;
        room -= kept->bytes;
    }
    uint32_t count = 0;
    for (uint32_t i = 0; i < set->keptCount; ++i)
    {
        if (set->kept[i].object != nil)
        {
            set->kept[count++] = set->kept[i];
        }
    }
    set->next = set->usedCount > 0 ? count : 0;
    for (uint32_t i = 0; i < set->usedCount; ++i)
    {
        set->kept[count++] = set->used[i];
        set->used[i].object = nil;
    }
    set->keptCount = count;
    set->usedCount = 0;
    set->taken = false;
}

void mrhiMetalDropSet(mrhiMetalTransients* set)
{
    Release(set->used, &set->usedCount);
    set->taken = false;
}

void mrhiMetalTrimSets(mrhiMetalTransients* sets, uint32_t count)
{
    const uint64_t nowNs = mrhiHostNs();
    for (uint32_t i = 0; i < count; ++i)
    {
        if (!sets[i].taken && mrhiHasRested(sets[i].takenNs, nowNs))
        {
            Release(sets[i].kept, &sets[i].keptCount);
        }
    }
}

void mrhiMetalCloseSet(mrhiMetalTransients* set)
{
    Release(set->used, &set->usedCount);
    Release(set->kept, &set->keptCount);
}
