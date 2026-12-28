// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A D3D12 device's shader-visible descriptor heaps, one of each kind: the
// regions of the program's heaps, then the places all frames share, a ring
// of views and the tables of samplers of the frames so far. Included by the
// driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_VISIBLE_H
#define MAUL_RHI_SRC_D3D12_VISIBLE_H

#include "d3d12_api.h"
#include "d3d12_samplers.h"
#include "driver.h"

// The places of each kind that the heaps keep at least beside the program's
// heaps.
#define MRHI_D3D12_VISIBLE_FLOOR 64

// The frame slots of a device: a frame starts only once the one this many
// before it has finished.
#define MRHI_D3D12_FRAMES 3

// The places of a visible heap past the program's regions: where they start,
// for the CPU to write and for lists to read, and how many there are.
typedef struct mrhiD3d12Places
{
    ID3D12DescriptorHeap* heap;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    UINT step;
    uint32_t capacity;
} mrhiD3d12Places;

// The ring of views. Its positions count on without end, and lie in the
// heap at their remainder of the capacity.
typedef struct mrhiD3d12ViewRing
{
    mrhiD3d12Places places;
    // Where the next view goes, where the frame being recorded began, and
    // the first position a running frame may still read.
    uint64_t next;
    uint64_t begun;
    uint64_t kept;
    // The frame being recorded, the oldest whose views are kept, and where
    // each running frame's end, by serial.
    uint64_t serial;
    uint64_t oldest;
    uint64_t ends[MRHI_D3D12_FRAMES];
    // The fence whose value is the last finished frame's serial.
    ID3D12Fence* fence;
    HANDLE event;
} mrhiD3d12ViewRing;

typedef struct mrhiD3d12Visible
{
    // The descriptors of the program's heaps at the front of each heap.
    uint32_t viewRegions;
    uint32_t samplerRegions;
    mrhiD3d12ViewRing views;
    // The places of samplers, and the tables written there.
    mrhiD3d12Places samplers;
    mrhiD3d12SamplerRuns samplerRuns;
} mrhiD3d12Visible;

// Whether count heaps of entries and samplers each leave the frames their
// floor.
MRHI_NODISCARD bool mrhiD3d12HeapsFit(uint32_t count, uint32_t entries, uint32_t samplers);

// The places left past regions: of views no more than wanted, and all of
// samplers.
uint32_t mrhiD3d12VisibleViews(uint64_t wanted, uint32_t regions);
uint32_t mrhiD3d12VisibleSamplers(uint32_t regions);

// Makes both heaps, with fewer places where D3D12 refuses them, which the
// capacities then say: whether it made both, and in refusal the one it did
// not. The capacities, the regions, the fence and the event are set before.
MRHI_NODISCARD bool mrhiD3d12OpenVisible(mrhiD3d12Visible* visible, ID3D12Device* device,
                                         mrhiDeviceRefusal* refusal);
void mrhiD3d12CloseVisible(mrhiD3d12Visible* visible);

// Begins a frame's views, or begins them again after a recording that is
// dropped, and ends them once the frame is submitted.
void mrhiD3d12BeginViews(mrhiD3d12ViewRing* ring, uint64_t serial);
void mrhiD3d12EndViews(mrhiD3d12ViewRing* ring);

// Takes count views in a row, waiting for the oldest frames where the ring
// is full of theirs: false when the frame's own leave too few.
MRHI_NODISCARD bool mrhiD3d12TakeViews(mrhiD3d12ViewRing* ring, uint32_t count, uint32_t* firstOut);

// Whether the frame may take count views more, each on its own.
MRHI_NODISCARD bool mrhiD3d12ViewsLeft(const mrhiD3d12ViewRing* ring, uint32_t count);

// Whether places are taken by other frames, or lost at the ring's end, that
// a frame recorded again from an empty heap would have.
MRHI_NODISCARD bool mrhiD3d12Shared(const mrhiD3d12Visible* visible);

// Empties both heaps, which no frame reads any more.
void mrhiD3d12EmptyVisible(mrhiD3d12Visible* visible);

static inline D3D12_CPU_DESCRIPTOR_HANDLE mrhiD3d12CpuPlace(const mrhiD3d12Places* places,
                                                            uint32_t index)
{
    return (D3D12_CPU_DESCRIPTOR_HANDLE){.ptr = places->cpu.ptr + (SIZE_T)places->step * index};
}

static inline D3D12_GPU_DESCRIPTOR_HANDLE mrhiD3d12GpuPlace(const mrhiD3d12Places* places,
                                                            uint32_t index)
{
    return (D3D12_GPU_DESCRIPTOR_HANDLE){.ptr = places->gpu.ptr + (UINT64)places->step * index};
}

#endif // MAUL_RHI_SRC_D3D12_VISIBLE_H
