// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Modify nodes' words (graph_file.h): a modifier read into the pose
// function's form, and a node's data words checked on open.

#ifndef MAUL_ANIM_SRC_GRAPH_MODIFY_H
#define MAUL_ANIM_SRC_GRAPH_MODIFY_H

#include "graph_file.h"

#include "maul-anim/modify.h"

#include <stdbool.h>
#include <stdint.h>

// A twist's bones and shares, held while the modifier read points at
// them.
typedef struct maniGraphHeldTwist
{
    uint32_t bones[MANI_MAX_TWIST_BONES];
    float shares[MANI_MAX_TWIST_BONES];
} maniGraphHeldTwist;

// The modifier at data word m into out with the given weight, a twist's
// bones and shares into held; flagsOk false for a flag word (model,
// box) other than 0 or 1. Its members are read as they are, for
// maniModifiersCheck to refuse.
void maniGraphModifierRead(const maniGraph* g, uint32_t m, float weight, maniModifier* out,
                           maniGraphHeldTwist* held, bool* flagsOk);

// The first wrong data word of a modify node at data word d, or
// UINT32_MAX: a count from 1 to MANI_MAX_GRAPH_MODIFIERS; each
// modifier's weight a float parameter or a number in [0, 1] and its
// members as maniPose_ApplyModifiers takes them on the skeleton's bone
// count (a wrong member gives the modifier's first word); its unused
// words, and the modifiers past the count, 0.
uint32_t maniGraphModifyValid(const maniGraph* g, uint32_t d);

#endif // MAUL_ANIM_SRC_GRAPH_MODIFY_H
