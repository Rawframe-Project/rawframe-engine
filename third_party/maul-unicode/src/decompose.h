// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Decomposition and composition of single code points, over the
// generated normalization data (see src/tables.h), with the Hangul
// syllables computed as UAX #15 section 3.12 describes.

#ifndef MAUL_UNICODE_SRC_DECOMPOSE_H
#define MAUL_UNICODE_SRC_DECOMPOSE_H

#include "maul-unicode/normalize.h"

#include <stddef.h>
#include <stdint.h>

// The canonical mapping of codePoint, one level deep: two code points,
// or one with secondOut 0; false when it has none. Hangul syllables map
// to LV + T or L + V, as HarfBuzz expects.
MUNI_NODISCARD bool muniCanonicalMapping(uint32_t codePoint, uint32_t* firstOut,
                                         uint32_t* secondOut);

// The primary composite of first and second, or 0 when there is none.
uint32_t muniComposeCanonical(uint32_t first, uint32_t second);

// Writes the full decomposition of codePoint (NFD, or NFKD with
// compatibility) into out, which holds MUNI_MAX_DECOMPOSITION code points,
// and returns its length, at least 1.
size_t muniDecomposeFully(uint32_t codePoint, bool compatibility, uint32_t* out);

// The jamo of a Hangul syllable into out, two or three, all of
// Canonical_Combining_Class 0; 0 for any other code point. Inline, since
// every code point that is not copied as it is asks first.
static inline size_t muniDecomposeHangul(uint32_t codePoint, uint32_t* out)
{
    uint32_t index = codePoint - 0xAC00u; // U+AC00, the first syllable
    if (index >= 11172u)                  // 19 L, 21 V and 28 T
    {
        return 0;
    }
    out[0] = 0x1100u + index / 588u;
    out[1] = 0x1161u + index % 588u / 28u;
    out[2] = 0x11A7u + index % 28u;
    return out[2] != 0x11A7u ? 3 : 2;
}

#endif // MAUL_UNICODE_SRC_DECOMPOSE_H
