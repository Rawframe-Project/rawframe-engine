// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Generation-checked ids over a fixed number of slots: a free list,
// and a generation per slot that a release bumps, so that an id kept
// past its object's end is refused. The arrays come from the owner's
// block; the pool never allocates.

#ifndef MAUL_RHI_SRC_POOL_H
#define MAUL_RHI_SRC_POOL_H

#include "maul-rhi/base.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct mrhiPool
{
    uint32_t capacity;
    uint32_t used;
    // The first free slot's index plus one, or 0 when none is free.
    uint32_t freeHead;
    // Per slot: its generation, and the next free slot's index plus one.
    uint32_t* generations;
    uint32_t* nextFree;
} mrhiPool;

// Starts a pool over two arrays of capacity entries each.
void mrhiPoolInit(mrhiPool* pool, uint32_t capacity, uint32_t* generations, uint32_t* nextFree);

// Takes a free slot: true with its index1 and generation, false when
// every slot is used.
MRHI_NODISCARD bool mrhiPoolAcquire(mrhiPool* pool, uint32_t* index1Out, uint32_t* generationOut);

// Whether an id names a slot in use. Here, since every recorded call asks
// it of each object it names.
MRHI_NODISCARD static inline bool mrhiPoolIsLive(const mrhiPool* pool, uint32_t index1,
                                                 uint32_t generation)
{
    return index1 != 0 && index1 <= pool->capacity && (generation & 1u) == 1u &&
           pool->generations[index1 - 1] == generation;
}

// Frees a live slot and ends its ids.
void mrhiPoolRelease(mrhiPool* pool, uint32_t index1);

// The two halves of a release: the id goes stale, and later the slot is
// free to take.
void mrhiPoolRetire(mrhiPool* pool, uint32_t index1);
void mrhiPoolFree(mrhiPool* pool, uint32_t index1);

// Gives back the slot the last acquire took, as if it had never been
// taken: its generation and the free list as they were, so the next
// acquire hands out the same id.
void mrhiPoolUnacquire(mrhiPool* pool, uint32_t index1);

#endif // MAUL_RHI_SRC_POOL_H
