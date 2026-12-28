// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The sampler tables D3D12 frames have written to the shader-visible heap,
// which later tables of the same samplers take again. Included by the
// driver's files only.

#ifndef MAUL_RHI_SRC_D3D12_SAMPLERS_H
#define MAUL_RHI_SRC_D3D12_SAMPLERS_H

#include "maul-rhi/base.h"

// A table written: its first descriptor and how many it has, 0 for none.
typedef struct mrhiD3d12SamplerRun
{
    uint16_t first;
    uint16_t count;
} mrhiD3d12SamplerRun;

typedef struct mrhiD3d12SamplerRuns
{
    // What each descriptor of the heap's ring holds: the number of its
    // sampler's settings (d3d12_resource.h).
    uint64_t* numbers;
    // The tables written, found by a hash of their numbers; a power of two
    // of places, more than there can be tables.
    mrhiD3d12SamplerRun* places;
    uint32_t placeCount;
    // The ring's descriptors, and those written.
    uint32_t capacity;
    uint32_t taken;
    // The last table given.
    mrhiD3d12SamplerRun last;
} mrhiD3d12SamplerRuns;

// The places of a ring of that many descriptors.
uint32_t mrhiD3d12SamplerPlaces(uint32_t capacity);

// Forgets every table: the ring holds nothing, and no frame reads it.
void mrhiD3d12ForgetSamplers(mrhiD3d12SamplerRuns* runs);

// What became of a table.
typedef enum mrhiD3d12Samplers
{
    // It lies in the ring.
    mrhiD3d12SamplersFound,
    // The caller writes it to the ring.
    mrhiD3d12SamplersNew,
    // The ring has too few descriptors left.
    mrhiD3d12SamplersFull,
} mrhiD3d12Samplers;

// Finds a table by its samplers' numbers, at least one, or takes the ring's
// next descriptors for it: where it starts, unless the ring is full.
mrhiD3d12Samplers mrhiD3d12TakeSamplers(mrhiD3d12SamplerRuns* runs, const uint64_t* numbers,
                                        uint32_t count, uint32_t* firstOut);

#endif // MAUL_RHI_SRC_D3D12_SAMPLERS_H
