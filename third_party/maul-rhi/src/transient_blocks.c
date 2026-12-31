// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A frame slot's blocks of memory (transient_blocks.h). A program's frames
// grow by small steps, as when a view turns to more of a scene, and a new
// block for all of a frame makes each of its transients again, which costs
// a game's frame milliseconds. So a block has some room, and what does not
// fit takes a further one. Where many blocks are to become one, or large ones
// a small one, the new block lies beside them and each frame makes a few of
// its transients again there, never all at once.

#include "transient_blocks.h"

#include "invariant.h"

// Blocks begin at a multiple of this, the largest alignment a transient
// has: a multisampled texture's on Direct3D 12.
#define BASE_ALIGNMENT ((uint64_t)4 << 20)

// And their bytes are a multiple of this, Direct3D 12's alignment of
// everything else.
#define SIZE_ALIGNMENT ((uint64_t)64 << 10)

// The part of a frame's bytes a block has more than it needs: little as a
// rule, as most programs' frames stay as they are, and more where a frame
// grew so far that its blocks are joined.
#define ROOM        16
#define JOINED_ROOM 4

// What a slot holds at most, in frames as large as its largest of late,
// while it has blocks that its frames leave unused.
#define HELD_FRAMES 2

// The part of what a slot holds that a further block has at the least.
#define FURTHER_PART 4

static uint64_t Rounded(uint64_t bytes)
{
    return (bytes + SIZE_ALIGNMENT - 1) & ~(SIZE_ALIGNMENT - 1);
}

// The bytes of the blocks, of those not being left alone or of all.
static uint64_t HeldBytes(const mrhiFrameBlocks* blocks, bool all)
{
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        bytes += all || !blocks->at[i].leaving ? blocks->at[i].bytes : 0;
    }
    return bytes;
}

// Takes every block away, and gives their bits.
static uint32_t ReleaseAll(mrhiFrameBlocks* blocks)
{
    uint32_t released = 0;
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        released |= blocks->at[i].bytes != 0 ? 1u << i : 0u;
        blocks->at[i] = (mrhiFrameBlock){0};
    }
    return released;
}

// Takes the blocks away that nothing lies in: with left, those being left
// that had none of the last frame's transients, else those that rested long
// enough. Gives their bits.
static uint32_t ReleaseUnused(mrhiFrameBlocks* blocks, bool left)
{
    uint32_t released = 0;
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        const mrhiFrameBlock* block = &blocks->at[i];
        bool unused =
            left ? block->usedFrame != blocks->frame : mrhiHasRested(block->usedNs, blocks->nowNs);
        if (block->bytes != 0 && block->leaving == left && unused)
        {
            released |= 1u << i;
            blocks->at[i] = (mrhiFrameBlock){0};
        }
    }
    return released;
}

void mrhiLeaveBlocks(mrhiFrameBlocks* blocks)
{
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        blocks->at[i].leaving = blocks->at[i].bytes != 0;
    }
    blocks->loose = false;
}

bool mrhiStaysInBlock(mrhiFrameBlocks* blocks, uint32_t block)
{
    MRHI_ASSERT(block < MRHI_FRAME_BLOCKS && blocks->at[block].bytes != 0);
    if (blocks->at[block].leaving && blocks->moves > 0)
    {
        --blocks->moves;
        return false;
    }
    blocks->at[block].usedNs = blocks->nowNs;
    blocks->at[block].usedFrame = blocks->frame;
    return true;
}

bool mrhiHasRested(uint64_t usedNs, uint64_t nowNs)
{
    return nowNs > usedNs && nowNs - usedNs >= MRHI_REST_NS;
}

bool mrhiIsPlaced(const mrhiDriverResource* resource)
{
    return resource->needed && resource->memoryBytes > 0 &&
           (resource->kind == mrhiDriverTransientTexture ||
            resource->kind == mrhiDriverTransientBuffer);
}

uint32_t mrhiFindBlock(const mrhiFrameBlocks* blocks, uint64_t offset, uint64_t bytes)
{
    for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
    {
        const mrhiFrameBlock* block = &blocks->at[i];
        if (!block->leaving && bytes <= block->bytes && offset >= block->base &&
            offset - block->base <= block->bytes - bytes)
        {
            return i;
        }
    }
    return MRHI_NO_BLOCK;
}

// The range of what lies in no block of a frame, empty where all fits. The
// blocks that hold the others are in use.
static void FindMissing(mrhiFrameBlocks* blocks, const mrhiDriverFrame* frame, uint64_t* baseOut,
                        uint64_t* endOut)
{
    *baseOut = UINT64_MAX;
    *endOut = 0;
    for (uint32_t i = 0; i < frame->resourceCount; ++i)
    {
        const mrhiDriverResource* resource = &frame->resources[i];
        if (!mrhiIsPlaced(resource))
        {
            continue;
        }
        uint32_t at = mrhiFindBlock(blocks, resource->memoryOffset, resource->memoryBytes);
        if (at != MRHI_NO_BLOCK)
        {
            blocks->at[at].usedNs = blocks->nowNs;
            blocks->at[at].usedFrame = blocks->frame;
            continue;
        }
        uint64_t end = resource->memoryOffset + resource->memoryBytes;
        *baseOut = resource->memoryOffset < *baseOut ? resource->memoryOffset : *baseOut;
        *endOut = end > *endOut ? end : *endOut;
    }
}

// Takes those blocks away that neither this frame nor the last one uses,
// the one used last longest ago first, until there is room for so many
// bytes more, and gives their bits: a frame that grows on and on leaves one
// behind at each step.
static uint32_t MakeRoom(mrhiFrameBlocks* blocks, uint64_t bytes)
{
    uint32_t released = 0;
    while (HeldBytes(blocks, true) + bytes > HELD_FRAMES * blocks->mostBytes)
    {
        uint32_t oldest = MRHI_NO_BLOCK;
        for (uint32_t i = 0; i < MRHI_FRAME_BLOCKS; ++i)
        {
            const mrhiFrameBlock* block = &blocks->at[i];
            if (block->bytes != 0 && block->usedFrame + 1 < blocks->frame &&
                (oldest == MRHI_NO_BLOCK || block->usedFrame < blocks->at[oldest].usedFrame))
            {
                oldest = i;
            }
        }
        if (oldest == MRHI_NO_BLOCK)
        {
            break;
        }
        released |= 1u << oldest;
        blocks->at[oldest] = (mrhiFrameBlock){0};
    }
    return released;
}

// The first place for a block, or MRHI_FRAME_BLOCKS, and how many blocks
// there are that are not being left.
static uint32_t FreePlace(const mrhiFrameBlocks* blocks, uint32_t* stayingOut)
{
    uint32_t place = MRHI_FRAME_BLOCKS;
    *stayingOut = 0;
    for (uint32_t i = MRHI_FRAME_BLOCKS; i > 0; --i)
    {
        const mrhiFrameBlock* block = &blocks->at[i - 1];
        place = block->bytes == 0 ? i - 1 : place;
        *stayingOut += block->bytes != 0 && !block->leaving ? 1 : 0;
    }
    return place;
}

mrhiBlockChange mrhiFitBlocks(mrhiFrameBlocks* blocks, const mrhiDriverFrame* frame, uint64_t nowNs)
{
    mrhiBlockChange change = {.made = MRHI_NO_BLOCK};
    const uint64_t needed = frame->memoryBytes;
    bool loose = HeldBytes(blocks, false) / 2 > Rounded(needed + needed / ROOM);
    blocks->looseNs = blocks->loose ? blocks->looseNs : nowNs;
    blocks->loose = loose;
    blocks->neededBytes = needed;
    if (needed >= blocks->mostBytes || mrhiHasRested(blocks->mostNs, nowNs))
    {
        blocks->mostBytes = needed;
        blocks->mostNs = nowNs;
    }
    blocks->nowNs = nowNs;
    blocks->moves = MRHI_MOVED_A_FRAME;
    change.released = ReleaseUnused(blocks, true);
    ++blocks->frame;
    if (loose && mrhiHasRested(blocks->looseNs, nowNs))
    {
        mrhiLeaveBlocks(blocks);
    }
    uint64_t base = 0;
    uint64_t end = 0;
    FindMissing(blocks, frame, &base, &end);
    // After what the frame needs is known to be in use.
    change.released |= ReleaseUnused(blocks, false);
    if (end == 0)
    {
        return change;
    }
    change.released |= MakeRoom(blocks, end - base);
    uint32_t staying = 0;
    uint32_t place = FreePlace(blocks, &staying);
    bool joined = staying >= MRHI_JOIN_BLOCKS;
    if (joined)
    {
        mrhiLeaveBlocks(blocks);
        FindMissing(blocks, frame, &base, &end);
    }
    if (place == MRHI_FRAME_BLOCKS)
    {
        change.released |= ReleaseAll(blocks);
        FindMissing(blocks, frame, &base, &end);
        place = 0;
    }
    base &= ~(BASE_ALIGNMENT - 1);
    uint64_t bytes = end - base + needed / (joined ? JOINED_ROOM : ROOM);
    uint64_t least = HeldBytes(blocks, false) / FURTHER_PART;
    bytes = Rounded(bytes > least ? bytes : least);
    change.made = place;
    change.leastBytes = Rounded(end - base);
    blocks->at[place] =
        (mrhiFrameBlock){.base = base, .bytes = bytes, .usedNs = nowNs, .usedFrame = blocks->frame};
    MRHI_ASSERT(bytes >= change.leastBytes);
    return change;
}

void mrhiCountBlocks(const mrhiFrameBlocks* blocks, mrhiDeviceMemory* memoryOut)
{
    uint64_t held = HeldBytes(blocks, true);
    memoryOut->textureBlockBytes += held;
    memoryOut->textureUsedBytes += blocks->neededBytes < held ? blocks->neededBytes : held;
}
