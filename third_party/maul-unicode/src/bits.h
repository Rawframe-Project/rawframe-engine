// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Bit counting on 64-bit words, and the rank indexes built on it, through
// the compiler builtins GCC and Clang (clang-cl included) provide:
// <stdbit.h> comes from the C library and is missing on some targets.

#ifndef MAUL_UNICODE_SRC_BITS_H
#define MAUL_UNICODE_SRC_BITS_H

#include "invariant.h"

#include <stdint.h>

// The builtin is one instruction where the target has POPCNT, and
// otherwise a call into the compiler's runtime, which the rank lookups of
// normalization pay for each code point they decompose; the parallel sum
// below takes a dozen instructions inline instead.
static inline unsigned muniCountOnes(uint64_t bits)
{
#if defined(__POPCNT__)
    return (unsigned)__builtin_popcountll(bits);
#else
    bits -= (bits >> 1) & 0x5555555555555555u;
    bits = (bits & 0x3333333333333333u) + ((bits >> 2) & 0x3333333333333333u);
    bits = (bits + (bits >> 4)) & 0x0F0F0F0F0F0F0F0Fu;
    return (unsigned)((bits * 0x0101010101010101u) >> 56);
#endif
}

// The index of the lowest set bit; bits must not be 0.
static inline unsigned muniLowestBit(uint64_t bits)
{
    MUNI_ASSERT(bits != 0);
    return (unsigned)__builtin_ctzll(bits);
}

// The position of codePoint in a rank index (see src/tables.h): block is
// 1 plus the number of its 64-code-point block, or 0 for none. Returns -1
// when the index leaves codePoint out.
static inline int32_t muniRank(uint32_t block, uint32_t codePoint, const uint64_t* bits,
                               const uint16_t* ranks)
{
    if (block == 0)
    {
        return -1;
    }
    uint64_t map = bits[block - 1];
    unsigned bit = codePoint & 63;
    if ((map >> bit & 1) == 0)
    {
        return -1;
    }
    uint64_t below = bit == 0 ? 0 : map & (((uint64_t)1 << bit) - 1);
    return (int32_t)(ranks[block - 1] + muniCountOnes(below));
}

#endif // MAUL_UNICODE_SRC_BITS_H
