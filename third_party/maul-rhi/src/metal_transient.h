// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's transients: the buffers and textures the frames
// declare, kept for the frames after them. Included by the driver's files
// only.

#ifndef MAUL_RHI_SRC_METAL_TRANSIENT_H
#define MAUL_RHI_SRC_METAL_TRANSIENT_H

#include "driver.h"
#include "transient_blocks.h"
#include "transient_shape.h"

#import <Metal/Metal.h>

typedef struct mrhiMetalTransient
{
    id object;
    mrhiTransientShape shape;
    // The memory it has of its own, 0 for a memoryless texture.
    uint64_t bytes;
    // When a frame last used it, by the host's clock.
    uint64_t usedNs;
} mrhiMetalTransient;

// The transients one frame at a time uses: a frame takes a set, and gives
// it back as it finishes.
typedef struct mrhiMetalTransients
{
    // The running frame's, and those kept, the last frame's last and in
    // its order, from next on; a frame like it finds each where it looks
    // first. Both tables have a place for each resource a frame may have.
    mrhiMetalTransient* used;
    uint32_t usedCount;
    mrhiMetalTransient* kept;
    uint32_t keptCount;
    uint32_t next;
    uint32_t limit;
    // The most bytes one of the set's last frames used, and when: what the
    // set keeps beside a frame's own takes no more.
    uint64_t mostBytes;
    uint64_t mostNs;
    // Whether a frame has it, the serial of the last that did, and when that
    // one took it.
    bool taken;
    uint64_t serial;
    uint64_t takenNs;
} mrhiMetalTransients;

// Takes a set for the frame of a serial: of the free ones, that used
// last, so that a device holds no more of them than frames overlap. There
// is one for each frame that may run.
mrhiMetalTransients* mrhiMetalTakeSet(mrhiMetalTransients* sets, uint32_t count, uint64_t serial);

// The object of a declared resource for the set's frame, a kept one of
// its shape or a new one; nil when Metal makes none. The set holds it.
id mrhiMetalTakeTransient(mrhiMetalTransients* set, id<MTLDevice> device,
                          const mrhiDriverResource* resource);

// Lets the system take the memory of a finished frame's transients back
// when it runs short. Called by the frame's last completion, on whichever
// thread Metal runs it, so that it holds for a program that stops asking,
// as one in the background does.
void mrhiMetalRestSet(const mrhiMetalTransients* set);

// Gives a set back once its frame is reported: the frame's transients are
// kept, and beside them those of the frames before, the newest first, as
// far as the bytes of one frame go. Those unused for long are released.
void mrhiMetalGiveSet(mrhiMetalTransients* set);

// Gives a set back whose frame failed, with its transients released.
void mrhiMetalDropSet(mrhiMetalTransients* set);

// Releases what the free sets hold that no frame took for long.
void mrhiMetalTrimSets(mrhiMetalTransients* sets, uint32_t count);

// Releases all a set holds, with no frame running.
void mrhiMetalCloseSet(mrhiMetalTransients* set);

#endif // MAUL_RHI_SRC_METAL_TRANSIENT_H
