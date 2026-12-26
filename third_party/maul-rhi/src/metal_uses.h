// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the frames a Metal device still runs used of its lasting objects
// (metal_uses.c): for each buffer and texture of the device's that a frame
// declared, the last batch of each lane that used it, and that wrote it. A
// pass waits for another lane's work of an earlier frame by them: for the
// batches that wrote what it reads, and for those that used what it writes.
// Everything a pass touches is declared but for what a heap reads sealed
// and for queries, which the lanes keep themselves (metal_lanes.h).
// Included by the lanes' files only.

#ifndef MAUL_RHI_SRC_METAL_USES_H
#define MAUL_RHI_SRC_METAL_USES_H

#include "driver.h"

// The frames a device lets run at once.
#define MRHI_METAL_FRAMES 3

// The queues a frame's passes run on.
typedef enum mrhiMetalLane
{
    mrhiMetalLaneGraphics,
    mrhiMetalLaneCompute,
    mrhiMetalLaneCount,
} mrhiMetalLane;

// An object's last uses, as the value each lane's event has once the batch
// is done, 0 for none; its driver's handle, 0 for what the frame makes
// itself, which no other frame has while it runs. What may have read it
// through a heap while it was sealed is known from the frame that takes it
// out of that state.
typedef struct mrhiMetalUse
{
    uint64_t handle;
    uint64_t used[mrhiMetalLaneCount];
    uint64_t wrote[mrhiMetalLaneCount];
    uint64_t heaped[mrhiMetalLaneCount];
} mrhiMetalUse;

typedef struct mrhiMetalUses
{
    // The uses of the last frames, by a frame's place among those that may
    // run and then by its resource's slot, limit of them a frame.
    mrhiMetalUse* uses;
    uint32_t counts[MRHI_METAL_FRAMES];
    uint32_t limit;
    // The earlier frames' objects by handle, each an index into uses plus
    // one, 0 for a free place; a power of two of places, never full.
    uint32_t* places;
    uint32_t placeCount;
    // The place of the frame recording, and, by its resource's slot, the
    // object's use before it, as an index into uses plus one, 0 for none.
    uint32_t* earlier;
    uint32_t at;
} mrhiMetalUses;

// The places for a limit of resources a frame.
uint32_t mrhiMetalUsePlaces(uint32_t limit);

// Begins the uses of the frame at a place among those that may run, whose
// last frame has finished. Where the frame may have to follow uses before
// it, it looks up what the frames before used of its objects, and otherwise
// finds none.
void mrhiMetalBeginUses(mrhiMetalUses* uses, const mrhiDriverFrame* frame, uint32_t at,
                        bool follows);

// Raises waits, by lane, to the earlier frames' work that a pass on a lane
// has to follow and Metal does not order: that on other lanes, and on any
// what may have read through a heap an object the pass writes.
void mrhiMetalFollowUses(const mrhiMetalUses* uses, const mrhiDriverPass* pass, mrhiMetalLane lane,
                         uint64_t* waits);

// Notes what a pass uses, in a lane's batch that signals a value.
void mrhiMetalNoteUses(mrhiMetalUses* uses, const mrhiDriverPass* pass, mrhiMetalLane lane,
                       uint64_t value);

// Notes that the frame takes a resource out of the sealed state, after the
// last batch of each lane that named a heap.
void mrhiMetalNoteUnsealed(mrhiMetalUses* uses, uint32_t resource, const uint64_t* heaped);

#endif // MAUL_RHI_SRC_METAL_USES_H
