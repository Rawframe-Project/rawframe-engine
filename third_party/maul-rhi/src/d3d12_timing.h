// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The D3D12 driver's present times: each timed surface image's present
// count, kept from its frame's submission, answered from DXGI's frame
// statistics. Those describe only the latest present shown, at a
// refresh, so each swapchain keeps the last few they reported: a count
// among them was shown then; one between two reported a refresh apart
// was never shown; and one passed between two reads further apart, or
// before the first, or not reported a second after its frame finished,
// is unknown. Included by the driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_TIMING_H
#define MAUL_RHI_SRC_D3D12_TIMING_H

#include "allocator.h"
#include "d3d12_api.h"
#include "d3d12_swapchain.h"
#include "driver.h"

// The presents a swapchain's statistics are remembered for.
#define MRHI_D3D12_SHOWN 8

// A timed present: its frame's tag, and the frames submitted with it,
// which must have finished before it is answered, and when that was
// first seen, in the host's nanoseconds (0 until then); the image's slot
// in the frame plus one; its swapchain and present count; and whether
// its swapchain ended first.
typedef struct mrhiD3d12Timed
{
    uint64_t tag;
    uint64_t frame;
    uint64_t finishedNs;
    uint32_t resource;
    uint64_t swapchain;
    UINT count;
    bool ended;
} mrhiD3d12Timed;

// A present a swapchain's statistics reported shown: its count, the
// refresh it was shown at, and when, in the host's nanoseconds.
typedef struct mrhiD3d12Shown
{
    UINT count;
    UINT refresh;
    uint64_t ns;
} mrhiD3d12Shown;

// A swapchain's reported presents, oldest first.
typedef struct mrhiD3d12History
{
    mrhiD3d12Shown shown[MRHI_D3D12_SHOWN];
    uint32_t count;
} mrhiD3d12History;

// A device's timed presents, at most limit, the presentTimings budget of
// a device granted present_timing (0 otherwise), and each swapchain's
// history, by its handle less one.
typedef struct mrhiD3d12Timing
{
    const mrhiD3d12Swapchains* swapchains;
    mrhiD3d12Timed* timed;
    uint32_t count;
    uint32_t limit;
    mrhiD3d12History* histories;
    uint64_t frequency;
} mrhiD3d12Timing;

// Where the tables lie in a device's block.
typedef struct mrhiD3d12TimingRoom
{
    size_t timed;
    size_t histories;
} mrhiD3d12TimingRoom;

// Adds the tables a device needs to its layout, and sets them up in its
// block.
mrhiD3d12TimingRoom mrhiD3d12PlanTiming(mrhiLayout* layout, const mrhiDeviceBudgets* limits,
                                        bool granted);
void mrhiD3d12LayTiming(mrhiD3d12Timing* timing, unsigned char* block,
                        const mrhiD3d12TimingRoom* room, const mrhiDeviceBudgets* limits,
                        bool granted);

// Keeps the present counts of a frame's timed images, just presented, as
// the frames'th submitted.
void mrhiD3d12KeepTimed(mrhiD3d12Timing* timing, const mrhiDriverFrame* frame, uint64_t tag,
                        uint64_t frames);

// A swapchain ends: its timed presents are unknown, and its history goes.
void mrhiD3d12EndTiming(mrhiD3d12Timing* timing, uint64_t swapchain);

// Moves up to capacity answers for timed presents of the frames finished
// so far into times, and returns how many it moved.
size_t mrhiD3d12AnswerTimed(mrhiD3d12Timing* timing, uint64_t finished,
                            mrhiDriverPresentTime* times, size_t capacity);

#endif // MAUL_RHI_SRC_D3D12_TIMING_H
