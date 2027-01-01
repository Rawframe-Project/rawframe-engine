// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "graph_body_check.h"

#include "body_ik.h"
#include "graph_file.h"
#include "ik_feet.h"
#include "modify.h"

#include "maul-anim/base.h"
#include "maul-anim/bodyik.h"
#include "maul-anim/build.h"
#include "maul-anim/graph.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/ik.h"
#include "maul-anim/modify.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

static maniBuildResult Refuse(maniBuildReason reason, uint32_t item, uint32_t other)
{
    return (maniBuildResult){mani_errorInvalid, reason, item, other};
}

static maniBuildResult PastLimit(maniBuildReason reason, uint32_t item, uint32_t other)
{
    return (maniBuildResult){mani_errorLimit, reason, item, other};
}

static const maniBuildResult kOk = {mani_success, maniBuildReasonNone, 0, 0};

MANI_NODISCARD static bool ParameterIs(const maniGraphSource* source, uint32_t parameter,
                                       maniGraphParameterType type)
{
    return parameter < source->parameterCount && source->parameters[parameter].type == type;
}

// A float parameter, or a number in [0, 1].
MANI_NODISCARD static bool WeightValid(const maniGraphSource* source, maniGraphScalar s)
{
    return s.parameter == MANI_NO_PARAMETER
               ? s.value >= 0.0f && s.value <= 1.0f
               : ParameterIs(source, s.parameter, maniGraphParameterFloat);
}

// Effector e's parameters and weights; its goals placeholders in out.
static maniBuildResult CheckEffector(const maniGraphSource* source,
                                     const maniGraphEffectorSource* f, uint32_t node, uint32_t e,
                                     maniBodyEffector* out)
{
    bool none = f->rotation == MANI_NO_PARAMETER;
    bool ok = ParameterIs(source, f->position, maniGraphParameterVec3) &&
              (none || ParameterIs(source, f->rotation, maniGraphParameterQuat));
    *out = (maniBodyEffector){.bone = f->bone,
                              .rotation = {0.0f, 0.0f, 0.0f, 1.0f},
                              .positionWeight = 1.0f,
                              .rotationWeight = 1.0f,
                              .strength = f->strength,
                              .pullChain = f->pullChain};
    if (!ok)
    {
        return Refuse(maniBuildReasonNode, node, 0);
    }
    if (!WeightValid(source, f->positionWeight))
    {
        return Refuse(maniBuildReasonScalar, node, 2 * e);
    }
    bool zero = f->rotationWeight.parameter == MANI_NO_PARAMETER && f->rotationWeight.value == 0.0f;
    return WeightValid(source, f->rotationWeight) && (!none || zero)
               ? kOk
               : Refuse(maniBuildReasonScalar, node, 2 * e + 1);
}

// A float parameter, or a finite number from low to high.
MANI_NODISCARD static bool ScalarIn(const maniGraphSource* source, maniGraphScalar s, float low,
                                    float high)
{
    return s.parameter == MANI_NO_PARAMETER
               ? isfinite(s.value) && s.value >= low && s.value <= high
               : ParameterIs(source, s.parameter, maniGraphParameterFloat);
}

MANI_NODISCARD static bool FiniteVector(maniVec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

// A vec3 parameter, or none when optional.
MANI_NODISCARD static bool VectorIs(const maniGraphSource* source, uint32_t parameter,
                                    bool optional)
{
    return (optional && parameter == MANI_NO_PARAMETER) ||
           ParameterIs(source, parameter, maniGraphParameterVec3);
}

// A foot placement node: 1 to MANI_MAX_FEET feet, each a vec3 ground, a
// vec3 normal or none, a vec3 pole or none and a finite hinge, their
// bones and the pelvis and up as a placement on the skeleton takes them;
// its scalars refused by place: foot k's weight k, then the drop, tilt
// and soften.
static maniBuildResult CheckFeet(const maniGraphSource* source, const maniGraphNodeSource* n,
                                 uint32_t node)
{
    const maniGraphFeetNodeSource* s = &n->feet;
    if (s->count > MANI_MAX_FEET)
    {
        return PastLimit(maniBuildReasonNode, node, 0);
    }
    maniFootSolve feet[MANI_MAX_FEET];
    bool ok = s->feet != NULL;
    for (uint32_t k = 0; ok && k < s->count; ++k)
    {
        const maniGraphFootSource* f = &s->feet[k];
        ok = VectorIs(source, f->ground, false) && VectorIs(source, f->normal, true) &&
             VectorIs(source, f->pole, true) && FiniteVector(f->hinge);
        feet[k] = (maniFootSolve){.hip = f->hip, .knee = f->knee, .ankle = f->ankle};
    }
    if (!ok || !maniFeetShapeValid(source->skeleton, s->pelvis, s->up, feet, s->count))
    {
        return Refuse(maniBuildReasonNode, node, 0);
    }
    for (uint32_t k = 0; k < s->count; ++k)
    {
        if (!WeightValid(source, s->feet[k].weight))
        {
            return Refuse(maniBuildReasonScalar, node, k);
        }
    }
    const maniGraphScalar scalars[3] = {s->drop, s->tilt, s->soften};
    const float high[3] = {HUGE_VALF, MANI_FEET_MAX_TILT, 1.0f};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (!ScalarIn(source, scalars[k], 0.0f, high[k]))
        {
            return Refuse(maniBuildReasonScalar, node, s->count + k);
        }
    }
    return kOk;
}

// A modify node: 1 to MANI_MAX_GRAPH_MODIFIERS modifiers, each as
// maniPose_ApplyModifiers takes it on the skeleton (refused with the
// node and its index); its weights refused by place.
static maniBuildResult CheckModify(const maniGraphSource* source, const maniGraphNodeSource* n,
                                   uint32_t node)
{
    const maniGraphModifyNodeSource* s = &n->modify;
    if (s->count > MANI_MAX_GRAPH_MODIFIERS)
    {
        return PastLimit(maniBuildReasonNode, node, 0);
    }
    if (s->modifiers == NULL || s->count == 0)
    {
        return Refuse(maniBuildReasonNode, node, 0);
    }
    uint32_t bones = maniSkeleton_GetBoneCount(source->skeleton);
    for (uint32_t k = 0; k < s->count; ++k)
    {
        const maniGraphModifierSource* g = &s->modifiers[k];
        maniModifier m = {.kind = g->kind, .weight = 1.0f};
        if (g->kind == maniModifierCopy)
        {
            m.copy = g->copy;
        }
        else if (g->kind == maniModifierTwist)
        {
            m.twist = (maniTwistModifier){g->twist.source, g->twist.axis, g->twist.bones,
                                          g->twist.shares, g->twist.count};
        }
        else if (g->kind == maniModifierLimit)
        {
            m.limit = g->limit;
        }
        uint32_t wrong = 0;
        maniResult r = maniModifiersCheck(bones, &m, 1, &wrong);
        if (r != mani_success)
        {
            return r == mani_errorLimit ? PastLimit(maniBuildReasonNode, node, k)
                                        : Refuse(maniBuildReasonNode, node, k);
        }
    }
    for (uint32_t k = 0; k < s->count; ++k)
    {
        if (!WeightValid(source, s->modifiers[k].weight))
        {
            return Refuse(maniBuildReasonScalar, node, k);
        }
    }
    return kOk;
}

// Whether a skeleton's bone a is a strict ancestor of bone b.
MANI_NODISCARD static bool Above(const maniSkeleton* skeleton, uint32_t a, uint32_t b)
{
    uint32_t n = maniSkeleton_GetBoneCount(skeleton);
    if (a >= n || b >= n)
    {
        return false;
    }
    uint32_t at = maniSkeleton_GetParent(skeleton, b);
    while (at != MANI_NO_BONE && at != a)
    {
        at = maniSkeleton_GetParent(skeleton, at);
    }
    return at == a;
}

// A parameter of the type, or none.
MANI_NODISCARD static bool OptionalIs(const maniGraphSource* source, uint32_t parameter,
                                      maniGraphParameterType type)
{
    return parameter == MANI_NO_PARAMETER || ParameterIs(source, parameter, type);
}

// A foot lock node: 1 to MANI_MAX_FEET feet, each a leg of the skeleton
// (hip above knee above ankle), a float planted, a vec3 pole or none and
// a finite hinge (refused with its index); a reset trigger, a vec3
// position and a quat rotation, each or none; its release, scalar 0.
static maniBuildResult CheckFootLock(const maniGraphSource* source, const maniGraphNodeSource* n,
                                     uint32_t node)
{
    const maniGraphFootLockNodeSource* s = &n->footLock;
    if (s->count > MANI_MAX_FEET)
    {
        return PastLimit(maniBuildReasonNode, node, 0);
    }
    if (s->feet == NULL || s->count == 0 ||
        !OptionalIs(source, s->reset, maniGraphParameterTrigger) ||
        !OptionalIs(source, s->position, maniGraphParameterVec3) ||
        !OptionalIs(source, s->rotation, maniGraphParameterQuat))
    {
        return Refuse(maniBuildReasonNode, node, 0);
    }
    for (uint32_t k = 0; k < s->count; ++k)
    {
        const maniGraphLockedFootSource* f = &s->feet[k];
        if (!Above(source->skeleton, f->hip, f->knee) ||
            !Above(source->skeleton, f->knee, f->ankle) ||
            !ParameterIs(source, f->planted, maniGraphParameterFloat) ||
            !OptionalIs(source, f->pole, maniGraphParameterVec3) || !FiniteVector(f->hinge))
        {
            return Refuse(maniBuildReasonNode, node, k);
        }
    }
    return ScalarIn(source, s->release, 0.0f, HUGE_VALF) ? kOk
                                                         : Refuse(maniBuildReasonScalar, node, 0);
}

maniBuildResult maniCheckGraphBody(const maniGraphSource* source, const maniGraphNodeSource* n,
                                   uint32_t node)
{
    if (n->kind == maniGraphNodeFeet)
    {
        return CheckFeet(source, n, node);
    }
    if (n->kind == maniGraphNodeModify)
    {
        return CheckModify(source, n, node);
    }
    if (n->kind == maniGraphNodeFootLock)
    {
        return CheckFootLock(source, n, node);
    }
    const maniGraphBodyNodeSource* s = &n->body;
    if (s->effectorCount > MANI_MAX_BODY_IK_EFFECTORS)
    {
        return PastLimit(maniBuildReasonNode, node, 0);
    }
    if (s->effectors == NULL || s->effectorCount < 1 ||
        (s->stretch && n->kind != maniGraphNodeBodyXpbd))
    {
        return Refuse(maniBuildReasonNode, node, 0);
    }
    maniBodyEffector effectors[MANI_MAX_BODY_IK_EFFECTORS];
    for (uint32_t e = 0; e < s->effectorCount; ++e)
    {
        maniBuildResult r = CheckEffector(source, &s->effectors[e], node, e, &effectors[e]);
        if (r.result != mani_success)
        {
            return r;
        }
    }
    const maniBodySolve solve = {.top = s->top,
                                 .topMode = s->topMode,
                                 .effectors = effectors,
                                 .bones = s->bones,
                                 .effectorCount = s->effectorCount,
                                 .boneCount = s->boneCount,
                                 .iterations = s->iterations,
                                 .stretch = s->stretch,
                                 .tolerance = s->tolerance,
                                 .weight = 1.0f};
    bool past = false;
    if (maniBodyPartShape(source->skeleton, &solve, &past) == 0)
    {
        return past ? PastLimit(maniBuildReasonNode, node, 0)
                    : Refuse(maniBuildReasonNode, node, 0);
    }
    return WeightValid(source, s->weight)
               ? kOk
               : Refuse(maniBuildReasonScalar, node, 2 * s->effectorCount);
}

uint32_t maniGraphBodySourceWords(const maniGraphNodeSource* n)
{
    return MANI_GRAPH_BODY_WORDS + MANI_GRAPH_EFFECTOR_WORDS * n->body.effectorCount +
           MANI_GRAPH_SETTING_WORDS * n->body.boneCount;
}
