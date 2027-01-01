// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The learned model view checked: maniLearnedModelValid for every call
// that takes a model, and its sections for the modules that read them.
// A network's layer counts and widths and a name's span, read from the
// bytes, are bounded where they are used, since the bytes may have
// changed since the open.

#ifndef MAUL_ANIM_SRC_LEARNED_VIEW_H
#define MAUL_ANIM_SRC_LEARNED_VIEW_H

#include "learned_file.h"
#include "view.h"

#include "maul-anim/learned.h"

#include <stdbool.h>
#include <stdint.h>

// The sections, by their index in maniLearnedModel.sections: each one's
// tag less 2.
enum
{
    maniLearnedChannelSection,
    maniLearnedTimeSection,
    maniLearnedNormalizationSection,
    maniLearnedBoneSection,
    maniLearnedNetworkSection,
    maniLearnedLayerSection,
    maniLearnedValueSection,
    maniLearnedWeightSection,
    maniLearnedNameSection,
    maniLearnedNameByteSection,
};

// Whether a view is one an open wrote: its cookie, its counts, widths,
// weight format and rate in range and every section within the file it
// names.
MANI_NODISCARD bool maniLearnedModelValid(const maniLearnedModel* model);

// What network n takes and gives in its role: the Decompressor and the
// Stepper a state, a Projector the features; the Decompressor gives the
// outputs, the others a state.
static inline void maniLearnedRole(const maniLearnedModel* m, uint32_t n, uint32_t* in,
                                   uint32_t* out)
{
    uint32_t state = m->featureCount + m->latentCount;
    *in = n < MANI_LEARNED_PROJECTORS ? state : m->featureCount;
    *out = n == MANI_LEARNED_DECOMPRESSOR ? m->outputCount : state;
}

// A section's bytes; the view checked.
static inline const uint8_t* maniLearnedSection(const maniLearnedModel* m, uint32_t section)
{
    return m->base + m->sections[section];
}

#endif // MAUL_ANIM_SRC_LEARNED_VIEW_H
