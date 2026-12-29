// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A container's sampled pairs (container_pairs.h). Nothing of them is kept:
// what WebGPU asks of a pair, the bindings' own kinds answer as the shader is
// made.

#include "container_pairs.h"

#include "bytes.h"

#define PAIR_BYTES 8

// Whether an entry of a stage may read a texture through a sampler, given
// both bindings' records: both of its stage, and of kinds WebGPU lets stand
// together. A filtering sampler may be linear, and a device filters no other
// sample type than float for sure; a comparison sampler compares depths.
MRHI_NODISCARD static bool MaySample(uint32_t stage, const uint8_t* texture, const uint8_t* sampler)
{
    if (texture[1] != mrhi_bindingSampledTexture || sampler[1] != mrhi_bindingSampler ||
        (mrhiRead32(texture + 4) & stage) == 0 || (mrhiRead32(sampler + 4) & stage) == 0)
    {
        return false;
    }
    const uint8_t sampleType = texture[9];
    switch (sampler[8])
    {
    case mrhi_samplerFiltering:
        return sampleType == mrhi_sampleFloat;
    case mrhi_samplerComparison:
        return sampleType == mrhi_sampleDepth;
    default:
        return true;
    }
}

bool mrhiAreSampledPairsValid(const uint8_t* pairs, uint64_t bytes, const uint8_t* entries,
                              uint32_t entryCount, const uint8_t* bindings, uint32_t bindingCount)
{
    if (bytes % PAIR_BYTES != 0)
    {
        return false;
    }
    // A record's entry, texture and sampler as one number, which only rises: so
    // no pair stands twice, and a container has one encoding. Each record is
    // looked at once, however many the section claims.
    uint64_t after = 0;
    for (uint64_t at = 0; at < bytes; at += PAIR_BYTES)
    {
        const uint32_t entry = mrhiRead16(pairs + at);
        const uint32_t texture = mrhiRead16(pairs + at + 2);
        const uint32_t sampler = mrhiRead16(pairs + at + 4);
        const uint64_t place = (uint64_t)entry << 32 | (uint64_t)texture << 16 | sampler;
        if (mrhiRead16(pairs + at + 6) != 0 || entry >= entryCount || texture >= bindingCount ||
            sampler >= bindingCount || place < after ||
            !MaySample(mrhiRead32(entries + (size_t)entry * MRHI_ENTRY_BYTES),
                       bindings + (size_t)texture * MRHI_BINDING_BYTES,
                       bindings + (size_t)sampler * MRHI_BINDING_BYTES))
        {
            return false;
        }
        after = place + 1;
    }
    return true;
}
