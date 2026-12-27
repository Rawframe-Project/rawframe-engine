// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Sets of properties across every group: one 64-bit word per group, as the
// public masks are, so a group's mask is a word.

#ifndef MAUL_UI_SRC_PROPERTY_BITS_H
#define MAUL_UI_SRC_PROPERTY_BITS_H

#include "outline.h"

#include "maul-ui/style.h"

#include <stdbool.h>
#include <stdint.h>

enum
{
    // Groups of 64 ids, and so words.
    MUI_PROPERTY_GROUPS = 4,
    // The first id past every group.
    MUI_PROPERTY_LIMIT = 64 * MUI_PROPERTY_GROUPS,
};

// The index of the lowest bit of a word that is not 0.
static inline uint32_t muiLowestBit(uint64_t word)
{
    return (uint32_t)__builtin_ctzll(word);
}

typedef struct muiPropertyBits
{
    uint64_t words[MUI_PROPERTY_GROUPS];
} muiPropertyBits;

static inline MUI_SIZE_OUTLINE muiPropertyBits muiPropertiesOf(muiPropertyGroup group,
                                                               muiPropertyMask mask)
{
    muiPropertyBits bits = {0};
    bits.words[group] = mask;
    return bits;
}

static inline muiPropertyBits muiPropertyOf(muiProperty property)
{
    return muiPropertiesOf(MUI_PROPERTY_GROUP(property), MUI_PROPERTY_BIT(property));
}

MUI_NODISCARD static inline bool muiHasProperty(muiPropertyBits bits, muiProperty property)
{
    return (bits.words[MUI_PROPERTY_GROUP(property)] & MUI_PROPERTY_BIT(property)) != 0;
}

MUI_NODISCARD static inline MUI_SIZE_OUTLINE bool muiAnyProperty(muiPropertyBits bits)
{
    uint64_t any = 0;
    for (uint32_t i = 0; i < MUI_PROPERTY_GROUPS; i++)
    {
        any |= bits.words[i];
    }
    return any != 0;
}

static inline MUI_SIZE_OUTLINE muiPropertyBits muiUnion(muiPropertyBits a, muiPropertyBits b)
{
    for (uint32_t i = 0; i < MUI_PROPERTY_GROUPS; i++)
    {
        a.words[i] |= b.words[i];
    }
    return a;
}

static inline MUI_SIZE_OUTLINE muiPropertyBits muiIntersection(muiPropertyBits a, muiPropertyBits b)
{
    for (uint32_t i = 0; i < MUI_PROPERTY_GROUPS; i++)
    {
        a.words[i] &= b.words[i];
    }
    return a;
}

// a without b's properties.
static inline MUI_SIZE_OUTLINE muiPropertyBits muiWithout(muiPropertyBits a, muiPropertyBits b)
{
    for (uint32_t i = 0; i < MUI_PROPERTY_GROUPS; i++)
    {
        a.words[i] &= ~b.words[i];
    }
    return a;
}

MUI_NODISCARD static inline MUI_SIZE_OUTLINE bool muiIntersects(muiPropertyBits a,
                                                                muiPropertyBits b)
{
    return muiAnyProperty(muiIntersection(a, b));
}

// The lowest property of a set that is not empty, taken out of it.
static inline MUI_SIZE_OUTLINE muiProperty muiTakeProperty(muiPropertyBits* bits)
{
    uint32_t group = 0;
    while (bits->words[group] == 0)
    {
        group++;
    }
    uint64_t word = bits->words[group];
    bits->words[group] = word & (word - 1);
    return (muiProperty)(group * 64 + muiLowestBit(word));
}

#endif // MAUL_UI_SRC_PROPERTY_BITS_H
