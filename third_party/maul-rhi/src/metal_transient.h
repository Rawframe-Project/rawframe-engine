// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The Metal driver's transients: the buffers and textures the frames
// declare, kept for the frames after them. Included by the driver's files
// only.

#ifndef MAUL_RHI_SRC_METAL_TRANSIENT_H
#define MAUL_RHI_SRC_METAL_TRANSIENT_H

#include "driver.h"
#include "transient_shape.h"

#import <Metal/Metal.h>

// The frames in a row that leave a kept transient, or a whole set,
// unused before it is released.
#define MRHI_METAL_IDLE_FRAMES 8

typedef struct mrhiMetalTransient
{
    id object;
    mrhiTransientShape shape;
    // The memory it has of its own, 0 for a memoryless texture.
    uint64_t bytes;
    // The set's frames since one used it.
    uint32_t idle;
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
    // The most bytes one of the set's last frames used, and the frames
    // since: what the set keeps beside a frame's own takes no more.
    uint64_t mostBytes;
    uint32_t mostIdle;
    // Whether a frame has it, and the serial of the last that did.
    bool taken;
    uint64_t serial;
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

// Releases the free sets that no frame up to a serial used for long.
void mrhiMetalTrimSets(mrhiMetalTransients* sets, uint32_t count, uint64_t serial);

// Releases all a set holds, with no frame running.
void mrhiMetalCloseSet(mrhiMetalTransients* set);

#endif // MAUL_RHI_SRC_METAL_TRANSIENT_H
