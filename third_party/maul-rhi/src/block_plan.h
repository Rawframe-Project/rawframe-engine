// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What a reservation does to the blocks a driver places buffers and
// textures in (docs/internals/memory.md): a sum over counts, settled for
// both kinds before a driver gives back or makes a block.

#ifndef MAUL_RHI_SRC_BLOCK_PLAN_H
#define MAUL_RHI_SRC_BLOCK_PLAN_H

#include "maul-rhi/base.h"

#include <stdbool.h>
#include <stdint.h>

// The kinds of blocks: those for buffers and those for textures.
#define MRHI_BLOCK_KINDS 2

// A kind's blocks: those there are, those with a resource in them, those
// it keeps though they are empty by the reservation before, and those
// asked for now. Of the blocks past the kept and the used ones at most one
// is there, the spare.
typedef struct mrhiBlockCount
{
    uint32_t held;
    uint32_t used;
    uint32_t kept;
    uint32_t asked;
} mrhiBlockCount;

// What to do for a kind: give back so many empty blocks, then make so
// many, and keep so many from then on.
typedef struct mrhiBlockStep
{
    uint32_t give;
    uint32_t make;
    uint32_t keep;
} mrhiBlockStep;

// The blocks of a size that hold some bytes.
uint32_t mrhiBlocksOf(uint64_t bytes, uint64_t blockBytes);

// The blocks of a size that fit between what is used of a budget and its
// end, or, below 0, those that have to go before one fits again; a budget
// of 0 is none.
int64_t mrhiBlockRoom(uint64_t budget, uint64_t used, uint64_t blockBytes);

// Whether more blocks are asked for than a table can keep, however much
// memory there is.
MRHI_NODISCARD bool mrhiBlocksPast(const mrhiBlockCount counts[MRHI_BLOCK_KINDS], uint32_t table);

// Settles a reservation. Both kinds together keep at most table blocks,
// and make no more than room has with what is given back; apart says that
// each kind has a room of its own, else both share the first. A kind keeps
// what it has of what is asked, then buffers are made before textures. A
// kind asked for less than it kept gives back every empty block past that;
// any other gives back its spare alone, and only where the other can make
// a block for it.
void mrhiPlanBlocks(const mrhiBlockCount counts[MRHI_BLOCK_KINDS], uint32_t table,
                    const int64_t room[MRHI_BLOCK_KINDS], bool apart,
                    mrhiBlockStep stepsOut[MRHI_BLOCK_KINDS]);

#endif // MAUL_RHI_SRC_BLOCK_PLAN_H
