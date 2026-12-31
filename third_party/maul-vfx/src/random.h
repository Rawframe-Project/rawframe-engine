// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Counter-based random numbers: a hash of four words into four. A value
// depends only on its four coordinates (a seed, an emitter and module salt,
// a particle's serial and a counter), never on the order values are drawn
// in, and it is 32-bit integer arithmetic alone, so a GPU computes the same
// bits (rhi/kernels/shared/hash_words.wgsl).
//
// The hash is the library's own. Every step can be undone, so different
// coordinates never give the same four words. Its five constants are the
// first 160 bits after the point of the golden ratio, in order: four are
// added, so that small coordinates do not start alike, and the fifth
// multiplies. Two rounds leave words that hang together and three pass
// every test it was held to. A draw takes four, for room; a place in a
// lattice takes three (docs/internals/determinism.md).

#ifndef MAUL_VFX_SRC_RANDOM_H
#define MAUL_VFX_SRC_RANDOM_H

#include <stdint.h>

// Four 32-bit words: a hash's coordinates or its outputs.
typedef struct mvfxWords4
{
    uint32_t x;
    uint32_t y;
    uint32_t z;
    uint32_t w;
} mvfxWords4;

// One round: each word's high half folded into its low half and the word
// multiplied, which carries low bits up, and then each word added to the
// next around the ring, each reading the word already updated. Of words the
// hash gave, one round draws more.
static inline mvfxWords4 mvfxMixWords(mvfxWords4 v)
{
    v.x = (v.x ^ v.x >> 16u) * 0x1082276Bu;
    v.y = (v.y ^ v.y >> 16u) * 0x1082276Bu;
    v.z = (v.z ^ v.z >> 16u) * 0x1082276Bu;
    v.w = (v.w ^ v.w >> 16u) * 0x1082276Bu;
    v.x += v.w;
    v.y += v.x;
    v.z += v.y;
    v.w += v.z;
    return v;
}

// The hash of a place in a lattice, for a noise's gradients and a neighbor
// grid's keys: three rounds, and a last fold for the low bits. A noise
// takes eight of these an octave for every particle, so there a round more
// is felt, and nothing is drawn from them that a weakness no test found
// could show in.
static inline mvfxWords4 mvfxHashPlace(mvfxWords4 v)
{
    v.x += 0x9E3779B9u;
    v.y += 0x7F4A7C15u;
    v.z += 0xF39CC060u;
    v.w += 0x5CEDC834u;
    v = mvfxMixWords(mvfxMixWords(mvfxMixWords(v)));
    v.x ^= v.x >> 15u;
    v.y ^= v.y >> 15u;
    v.z ^= v.z >> 15u;
    v.w ^= v.w >> 15u;
    return v;
}

// The hash every random draw comes from: four rounds, and the same last
// fold.
static inline mvfxWords4 mvfxHashWords(mvfxWords4 v)
{
    v.x += 0x9E3779B9u;
    v.y += 0x7F4A7C15u;
    v.z += 0xF39CC060u;
    v.w += 0x5CEDC834u;
    v = mvfxMixWords(mvfxMixWords(mvfxMixWords(mvfxMixWords(v))));
    v.x ^= v.x >> 15u;
    v.y ^= v.y >> 15u;
    v.z ^= v.z >> 15u;
    v.w ^= v.w >> 15u;
    return v;
}

// A word as a float in [0, 1): its top 24 bits times 2^-24, exact in
// binary32, so every value is a multiple of 2^-24 and 1 is never reached.
static inline float mvfxUnitFloat(uint32_t word)
{
    return (float)(word >> 8u) * 0x1p-24f;
}

#endif
