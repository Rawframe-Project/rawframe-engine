// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The sampler tables of a D3D12 device's frames (d3d12_samplers.h). A list
// sees 2,048 samplers at most, and frames that go from material to material
// and back name the same few tables again and again, so each is written once
// and stays for the frames after.
// A table is found by a hash and then compared in full: two tables may
// share a hash, and a draw must never read another's samplers. The ring
// itself is what they are compared with, by the numbers of what it holds.

#include "d3d12_samplers.h"

#include "invariant.h"

#include <string.h>

uint32_t mrhiD3d12SamplerPlaces(uint32_t capacity)
{
    // A table has a sampler at least, so half of the places stay free.
    uint32_t count = 2;
    while (count < 2 * (uint64_t)capacity)
    {
        count *= 2;
    }
    return count;
}

void mrhiD3d12ForgetSamplers(mrhiD3d12SamplerRuns* runs)
{
    memset(runs->places, 0, runs->placeCount * sizeof(*runs->places));
    runs->taken = 0;
    runs->last = (mrhiD3d12SamplerRun){0};
}

static uint32_t HashOf(const uint64_t* numbers, uint32_t count)
{
    uint64_t hash = count;
    for (uint32_t i = 0; i < count; ++i)
    {
        hash = (hash ^ numbers[i]) * UINT64_C(0x9E3779B97F4A7C15);
        hash ^= hash >> 32;
    }
    return (uint32_t)hash;
}

MRHI_NODISCARD static bool IsRun(const mrhiD3d12SamplerRuns* runs, mrhiD3d12SamplerRun run,
                                 const uint64_t* numbers, uint32_t count)
{
    return run.count == count &&
           memcmp(&runs->numbers[run.first], numbers, count * sizeof(*numbers)) == 0;
}

mrhiD3d12Samplers mrhiD3d12TakeSamplers(mrhiD3d12SamplerRuns* runs, const uint64_t* numbers,
                                        uint32_t count, uint32_t* firstOut)
{
    MRHI_ASSERT(count > 0 && runs->capacity <= UINT16_MAX);
    // Most tables name the samplers of the one before.
    if (IsRun(runs, runs->last, numbers, count))
    {
        *firstOut = runs->last.first;
        return mrhiD3d12SamplersFound;
    }
    uint32_t mask = runs->placeCount - 1;
    uint32_t at = HashOf(numbers, count) & mask;
    while (runs->places[at].count != 0)
    {
        if (IsRun(runs, runs->places[at], numbers, count))
        {
            runs->last = runs->places[at];
            *firstOut = runs->last.first;
            return mrhiD3d12SamplersFound;
        }
        at = (at + 1) & mask;
    }
    if (runs->capacity - runs->taken < count)
    {
        return mrhiD3d12SamplersFull;
    }
    memcpy(&runs->numbers[runs->taken], numbers, count * sizeof(*numbers));
    runs->last = (mrhiD3d12SamplerRun){(uint16_t)runs->taken, (uint16_t)count};
    runs->places[at] = runs->last;
    runs->taken += count;
    *firstOut = runs->last.first;
    return mrhiD3d12SamplersNew;
}
