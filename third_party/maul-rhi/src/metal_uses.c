// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The uses of a Metal device's lasting objects by the frames that run
// (metal_uses.h). Each frame lists its own as it records, by its resources'
// slots, so nothing is kept of an object that no running frame has. A
// frame looks up the lists before it once, through a table of handles made
// for it, and only where work of two lanes can meet. A handle may be that
// of an object ended since and made again, which then waits for more than it
// has to.

#include "metal_uses.h"

#include "invariant.h"

#include <string.h>

uint32_t mrhiMetalUsePlaces(uint32_t limit)
{
    // Twice the objects of the frames before the one recording.
    uint32_t wanted = (MRHI_METAL_FRAMES - 1) * 2;
    uint32_t places = 1;
    while (places < wanted || places / wanted < limit)
    {
        // A device's block of such a size has overflowed before.
        if (places > UINT32_MAX / 2)
        {
            return UINT32_MAX;
        }
        places *= 2;
    }
    return places;
}

// The place of a handle, or the free one where it belongs.
static uint32_t* PlaceOf(const mrhiMetalUses* uses, uint64_t handle)
{
    uint32_t mask = uses->placeCount - 1;
    // Handles are addresses, alike in their low bits.
    uint32_t at = (uint32_t)((handle * UINT64_C(0x9E3779B97F4A7C15)) >> 32) & mask;
    while (uses->places[at] != 0 && uses->uses[uses->places[at] - 1].handle != handle)
    {
        at = (at + 1) & mask;
    }
    return &uses->places[at];
}

static void Raise(uint64_t* value, uint64_t to)
{
    *value = to > *value ? to : *value;
}

// Puts a frame's uses into the table, over those of the frame before it,
// which they take in.
static void Keep(mrhiMetalUses* uses, uint32_t frame)
{
    for (uint32_t i = 0; i < uses->counts[frame]; ++i)
    {
        uint32_t index = frame * uses->limit + i;
        mrhiMetalUse* use = &uses->uses[index];
        if (use->handle == 0)
        {
            continue;
        }
        uint32_t* place = PlaceOf(uses, use->handle);
        if (*place != 0)
        {
            const mrhiMetalUse* before = &uses->uses[*place - 1];
            for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
            {
                Raise(&use->used[lane], before->used[lane]);
                Raise(&use->wrote[lane], before->wrote[lane]);
                Raise(&use->heaped[lane], before->heaped[lane]);
            }
        }
        *place = index + 1;
    }
}

void mrhiMetalBeginUses(mrhiMetalUses* uses, const mrhiDriverFrame* frame, uint32_t at,
                        bool follows)
{
    MRHI_ASSERT(frame->resourceCount <= uses->limit);
    uses->at = at;
    uses->counts[at] = frame->resourceCount;
    if (follows)
    {
        memset(uses->places, 0, uses->placeCount * sizeof(uses->places[0]));
        for (uint32_t ago = MRHI_METAL_FRAMES - 1; ago > 0; --ago)
        {
            Keep(uses, (at + MRHI_METAL_FRAMES - ago) % MRHI_METAL_FRAMES);
        }
    }
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        bool lasts =
            resource->kind == mrhiDriverDeviceTexture || resource->kind == mrhiDriverDeviceBuffer;
        uint64_t handle = lasts ? resource->handle : 0;
        uses->uses[at * uses->limit + i] = (mrhiMetalUse){.handle = handle};
        uses->earlier[i] = follows && handle != 0 ? *PlaceOf(uses, handle) : 0;
    }
}

// Whether an access only reads. Every other waits for all uses.
MRHI_NODISCARD static bool Reads(mrhiResourceState state)
{
    switch (state)
    {
    case mrhi_stateSampled:
    case mrhi_stateUniform:
    case mrhi_stateVertex:
    case mrhi_stateIndex:
    case mrhi_stateIndirect:
    case mrhi_stateStorageRead:
    case mrhi_stateCopySource:
    case mrhi_stateDepthRead:
    case mrhi_stateSealed:
        return true;
    default:
        return false;
    }
}

void mrhiMetalFollowUses(const mrhiMetalUses* uses, const mrhiDriverPass* pass, mrhiMetalLane lane,
                         uint64_t* waits)
{
    for (uint32_t i = 0; i < pass->accessCount; ++i)
    {
        uint32_t earlier = uses->earlier[pass->accesses[i].resource - 1];
        if (earlier == 0)
        {
            continue;
        }
        const mrhiMetalUse* use = &uses->uses[earlier - 1];
        bool reads = Reads(pass->accesses[i].state);
        const uint64_t* follows = reads ? use->wrote : use->used;
        for (int other = 0; other < mrhiMetalLaneCount; ++other)
        {
            Raise(&waits[other], other != (int)lane ? follows[other] : 0);
            Raise(&waits[other], reads ? 0 : use->heaped[other]);
        }
    }
}

void mrhiMetalNoteUses(mrhiMetalUses* uses, const mrhiDriverPass* pass, mrhiMetalLane lane,
                       uint64_t value)
{
    mrhiMetalUse* now = &uses->uses[uses->at * uses->limit];
    for (uint32_t i = 0; i < pass->accessCount; ++i)
    {
        mrhiMetalUse* use = &now[pass->accesses[i].resource - 1];
        Raise(&use->used[lane], value);
        Raise(&use->wrote[lane], Reads(pass->accesses[i].state) ? 0 : value);
    }
}

void mrhiMetalNoteUnsealed(mrhiMetalUses* uses, uint32_t resource, const uint64_t* heaped)
{
    MRHI_ASSERT(resource != 0 && resource <= uses->counts[uses->at]);
    mrhiMetalUse* use = &uses->uses[uses->at * uses->limit + resource - 1];
    for (int lane = 0; lane < mrhiMetalLaneCount; ++lane)
    {
        Raise(&use->heaped[lane], heaped[lane]);
    }
}
