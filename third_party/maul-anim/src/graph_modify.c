// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Modify nodes' words: their modifiers read into the pose function's
// form and checked as it checks them.

#include "graph_modify.h"

#include "bytes.h"
#include "graph_chain.h"
#include "graph_file.h"
#include "modify.h"

#include "maul-anim/base.h"
#include "maul-anim/graph.h"
#include "maul-anim/ik.h"
#include "maul-anim/modify.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static float Float(const maniGraph* g, uint32_t at)
{
    uint32_t bits = maniGraphWord(g, at);
    float value = 0.0f;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static maniVec3 Vec(const maniGraph* g, uint32_t at)
{
    return (maniVec3){Float(g, at), Float(g, at + 1), Float(g, at + 2)};
}

// The words a kind's members take after the weight; 0 for an unknown
// kind.
static uint32_t MemberWords(uint32_t kind)
{
    return kind == maniModifierCopy    ? maniGraphCopyWords
           : kind == maniModifierTwist ? maniGraphTwistWords
           : kind == maniModifierLimit ? maniGraphLimitWords
                                       : 0u;
}

void maniGraphModifierRead(const maniGraph* g, uint32_t m, float weight, maniModifier* out,
                           maniGraphHeldTwist* held, bool* flagsOk)
{
    uint32_t a = m + maniGraphModifierMembers;
    memset(out, 0, sizeof *out);
    out->kind = (maniModifierKind)maniGraphWord(g, m);
    out->weight = weight;
    *flagsOk = true;
    if (out->kind == maniModifierCopy)
    {
        uint32_t model = maniGraphWord(g, a + 3);
        *flagsOk = model <= 1u;
        out->copy = (maniCopyModifier){
            maniGraphWord(g, a),
            maniGraphWord(g, a + 1),
            maniGraphWord(g, a + 2),
            model != 0,
            {Vec(g, a + 4),
             {Float(g, a + 7), Float(g, a + 8), Float(g, a + 9), Float(g, a + 10)},
             Vec(g, a + 11)}};
    }
    else if (out->kind == maniModifierTwist)
    {
        uint32_t count = maniGraphWord(g, a + 4);
        for (uint32_t k = 0; k < MANI_MAX_TWIST_BONES; ++k)
        {
            held->bones[k] = maniGraphWord(g, a + 5 + k);
            held->shares[k] = Float(g, a + 5 + MANI_MAX_TWIST_BONES + k);
        }
        out->twist = (maniTwistModifier){maniGraphWord(g, a), Vec(g, a + 1), held->bones,
                                         held->shares, count};
    }
    else if (out->kind == maniModifierLimit)
    {
        uint32_t box = maniGraphWord(g, a + 13);
        *flagsOk = box <= 1u;
        out->limit = (maniLimitModifier){
            maniGraphWord(g, a), Vec(g, a + 1), maniGraphLimitAt(g, a + 4), box != 0,
            Vec(g, a + 14),      Vec(g, a + 17)};
    }
}

// A scalar at data word at: a float parameter with a literal of 0 bits,
// or a finite literal in [0, 1].
MANI_NODISCARD static bool WeightValid(const maniGraph* g, uint32_t at)
{
    uint32_t parameter = maniGraphWord(g, at);
    if (parameter != MANI_NO_PARAMETER)
    {
        return parameter < g->parameterCount &&
               maniLoadU32(g->parameters + (size_t)parameter * MANI_GRAPH_PARAMETER_SIZE) ==
                   maniGraphParameterFloat &&
               maniGraphWord(g, at + 1) == 0;
    }
    float value = Float(g, at + 1);
    return isfinite(value) && value >= 0.0f && value <= 1.0f;
}

// The first nonzero of count words from at, or UINT32_MAX.
static uint32_t Zeros(const maniGraph* g, uint32_t at, uint32_t count)
{
    for (uint32_t k = 0; k < count; ++k)
    {
        if (maniGraphWord(g, at + k) != 0)
        {
            return at + k;
        }
    }
    return UINT32_MAX;
}

// The first wrong word of a used modifier at m, or UINT32_MAX.
static uint32_t ModifierValid(const maniGraph* g, uint32_t m)
{
    uint32_t used = MemberWords(maniGraphWord(g, m));
    if (used == 0)
    {
        return m;
    }
    if (!WeightValid(g, m + maniGraphModifierWeight))
    {
        return m + maniGraphModifierWeight;
    }
    uint32_t a = m + maniGraphModifierMembers;
    uint32_t wrong =
        Zeros(g, a + used, MANI_GRAPH_MODIFIER_WORDS - maniGraphModifierMembers - used);
    if (wrong != UINT32_MAX)
    {
        return wrong;
    }
    maniModifier modifier;
    maniGraphHeldTwist held;
    bool flagsOk = true;
    maniGraphModifierRead(g, m, 1.0f, &modifier, &held, &flagsOk);
    uint32_t index = 0;
    if (!flagsOk || maniModifiersCheck(g->skeletonBoneCount, &modifier, 1, &index) != mani_success)
    {
        return m;
    }
    if (modifier.kind == maniModifierLimit)
    {
        return maniGraphLimitValid(g, a + 4);
    }
    if (modifier.kind != maniModifierTwist)
    {
        return UINT32_MAX;
    }
    // The bones and shares past the count 0.
    uint32_t n = modifier.twist.count;
    wrong = Zeros(g, a + 5 + n, MANI_MAX_TWIST_BONES - n);
    return wrong != UINT32_MAX
               ? wrong
               : Zeros(g, a + 5 + MANI_MAX_TWIST_BONES + n, MANI_MAX_TWIST_BONES - n);
}

uint32_t maniGraphModifyValid(const maniGraph* g, uint32_t d)
{
    uint32_t count = maniGraphWord(g, d);
    if (count == 0 || count > MANI_MAX_GRAPH_MODIFIERS)
    {
        return d;
    }
    for (uint32_t k = 0; k < MANI_MAX_GRAPH_MODIFIERS; ++k)
    {
        uint32_t m = d + 1 + k * MANI_GRAPH_MODIFIER_WORDS;
        uint32_t wrong = k < count ? ModifierValid(g, m) : Zeros(g, m, MANI_GRAPH_MODIFIER_WORDS);
        if (wrong != UINT32_MAX)
        {
            return wrong;
        }
    }
    return UINT32_MAX;
}
