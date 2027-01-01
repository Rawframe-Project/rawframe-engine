// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Feet placed on uneven ground: each foot raised or lowered by the
// ground's height below it, the pelvis dropped so the lowest can reach,
// each leg bent onto its foot's place by the two-bone solve's steps, then
// each foot turned toward its ground's normal about its ankle. Every
// height is read from the input pose before anything is written, and
// each foot's steps change no other foot's chain (checked), so the
// result does not depend on the feet's order beyond the order of the
// arithmetic.

#include "ik_feet.h"

#include "fpenv.h"
#include "ik_frame.h"
#include "ik_two_bone.h"
#include "scalar.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

// Whether bone is a or an ancestor of it.
MANI_NODISCARD static bool AtOrAbove(const maniSkeleton* skeleton, uint32_t bone, uint32_t a)
{
    return bone == a || maniIkAbove(skeleton, bone, a);
}

MANI_NODISCARD static bool Long(maniVec3 v)
{
    return maniIkFiniteVec(v) && maniIkLength(v) > 0.0f;
}

// A foot's vectors and weight.
MANI_NODISCARD static bool FootValid(const maniFootSolve* f)
{
    return maniIkFiniteVec(f->ground) && Long(f->normal) && maniIkFiniteVec(f->pole) &&
           maniIkFiniteVec(f->hinge) && f->weight >= 0.0f && f->weight <= 1.0f;
}

bool maniFeetShapeValid(const maniSkeleton* skeleton, uint32_t pelvis, maniVec3 up,
                        const maniFootSolve* feet, uint32_t count)
{
    uint32_t n = skeleton->boneCount;
    if (count == 0 || count > MANI_MAX_FEET || feet == NULL || pelvis >= n || !Long(up))
    {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        const maniFootSolve* f = &feet[i];
        if (f->hip >= n || f->knee >= n || f->ankle >= n ||
            !maniIkAbove(skeleton, pelvis, f->hip) || !maniIkAbove(skeleton, f->hip, f->knee) ||
            !maniIkAbove(skeleton, f->knee, f->ankle))
        {
            return false;
        }
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        const maniFootSolve* a = &feet[i];
        for (uint32_t j = 0; j < count; ++j)
        {
            uint32_t hip = feet[j].hip;
            if (j != i && (AtOrAbove(skeleton, a->hip, hip) || AtOrAbove(skeleton, a->knee, hip) ||
                           AtOrAbove(skeleton, a->ankle, hip)))
            {
                return false;
            }
        }
    }
    return true;
}

MANI_NODISCARD static bool Valid(const maniPose* pose, const maniSkeleton* skeleton,
                                 const maniFeetSolve* s)
{
    if (pose == NULL || !maniSkeletonValid(skeleton) || s == NULL ||
        !maniIkPoseUsable(pose, skeleton) ||
        !maniFeetShapeValid(skeleton, s->pelvis, s->up, s->feet, s->count) || !(s->drop >= 0.0f) ||
        !isfinite(s->drop) || !(s->tilt >= 0.0f && s->tilt <= MANI_FEET_MAX_TILT) ||
        !(s->soften >= 0.0f && s->soften <= 1.0f))
    {
        return false;
    }
    for (uint32_t i = 0; i < s->count; ++i)
    {
        if (!FootValid(&s->feet[i]))
        {
            return false;
        }
    }
    return true;
}

static maniIkFrame AnkleFrame(const maniPose* pose, const maniSkeleton* skeleton, uint32_t ankle)
{
    maniIkFrame parent = maniIkParentModel(pose, skeleton, ankle);
    maniIkFrame local = maniIkLocal(pose, ankle);
    return maniIkMul(&parent, &local);
}

// A model-space vector in a frame's space (its linear part undone);
// false for a frame without an inverse.
MANI_NODISCARD static bool InFrame(const maniIkFrame* frame, maniVec3 v, maniVec3* out)
{
    if (!frame->scaled)
    {
        *out = maniQuatRotate(maniQuatConjugate(frame->rotation), v);
        return true;
    }
    maniAffine inverse;
    if (!maniAffineInverse(&frame->affine, &inverse))
    {
        return false;
    }
    *out = maniAffineTransformVector(&inverse, v);
    return maniIkFiniteVec(*out);
}

// The pelvis moved by a model-space step; false, nothing written, when
// its parent's frame has no inverse.
MANI_NODISCARD static bool Lower(maniPose* pose, const maniSkeleton* skeleton, uint32_t pelvis,
                                 maniVec3 step)
{
    maniIkFrame parent = maniIkParentModel(pose, skeleton, pelvis);
    maniVec3 local;
    if (!InFrame(&parent, step, &local))
    {
        return false;
    }
    maniTransform t = maniPose_GetLocal(pose, pelvis);
    t.translation = maniVec3Add(t.translation, local);
    maniPose_SetLocal(pose, pelvis, t);
    return true;
}

// The ankle given its model rotation before the leg bent, turned about
// its origin toward the normal: the angle from up to it, at most the
// tilt, times the weight.
static void Tilt(maniPose* pose, const maniSkeleton* skeleton, const maniFootSolve* f, maniVec3 up,
                 float tilt, maniQuat before)
{
    maniVec3 normal = maniIkNormalize(f->normal, up);
    maniVec3 axis = maniVec3Cross(up, normal);
    float sine = maniIkLength(axis);
    maniQuat goal = before;
    if (sine > 0.0f && f->weight != 0.0f)
    {
        float angle = maniAtan2(sine, maniVec3Dot(up, normal));
        angle = (angle < tilt ? angle : tilt) * f->weight;
        goal = maniQuatMul(maniQuatFromAxisAngle(maniVec3Scale(axis, 1.0f / sine), angle), before);
    }
    maniIkFrame frame = AnkleFrame(pose, skeleton, f->ankle);
    maniQuat turn = maniQuatNormalize(maniQuatMul(goal, maniQuatConjugate(maniIkRotation(&frame))));
    maniIkFrame parent = maniIkParentModel(pose, skeleton, f->ankle);
    maniIkCorrect(pose, f->ankle, maniIkInParent(turn, &parent));
}

static MANI_NOINLINE maniResult PlaceFeetWork(maniPose* pose, const maniSkeleton* skeleton,
                                              const maniFeetSolve* solve, bool* reachedOut,
                                              float* dropOut)
{
    if (!Valid(pose, skeleton, solve))
    {
        return mani_errorInvalid;
    }
    maniVec3 up = maniIkNormalize(solve->up, maniVec3Make(0.0f, 1.0f, 0.0f));
    maniVec3 goals[MANI_MAX_FEET];
    maniQuat rotations[MANI_MAX_FEET];
    float lowest = 0.0f;
    for (uint32_t i = 0; i < solve->count; ++i)
    {
        const maniFootSolve* f = &solve->feet[i];
        float height = f->weight * maniVec3Dot(f->ground, up);
        lowest = height < lowest ? height : lowest;
        maniIkFrame ankle = AnkleFrame(pose, skeleton, f->ankle);
        goals[i] = maniVec3Add(maniIkOrigin(&ankle), maniVec3Scale(up, height));
        rotations[i] = maniIkRotation(&ankle);
    }
    float drop = 0.0f - lowest < solve->drop ? 0.0f - lowest : solve->drop;
    if (drop > 0.0f && !Lower(pose, skeleton, solve->pelvis, maniVec3Scale(up, -drop)))
    {
        drop = 0.0f;
    }
    for (uint32_t i = 0; i < solve->count; ++i)
    {
        const maniFootSolve* f = &solve->feet[i];
        // A foot of weight 0 stays where the pose had it: untouched with
        // the pelvis kept, and its leg unsoftened when the pelvis drops.
        bool kept = f->weight == 0.0f;
        if (kept && drop == 0.0f)
        {
            if (reachedOut != NULL)
            {
                reachedOut[i] = true;
            }
            continue;
        }
        maniTwoBoneSolve leg = {f->hip,  f->knee,  f->ankle, goals[i],
                                f->pole, f->hinge, 0.0f,     kept ? 1.0f : solve->soften,
                                1.0f};
        maniIkFrame hipParent = maniIkParentModel(pose, skeleton, f->hip);
        maniTwoBoneChain chain;
        maniTwoBoneFrames(pose, skeleton, &leg, &hipParent, &chain);
        maniQuat turnHip;
        maniQuat turnKnee;
        bool reached = false;
        maniTwoBoneTurns(&leg, &chain, &turnHip, &turnKnee, &reached);
        maniTwoBoneApply(pose, &leg, &chain, turnHip, turnKnee);
        if (reachedOut != NULL)
        {
            reachedOut[i] = reached;
        }
    }
    for (uint32_t i = 0; i < solve->count; ++i)
    {
        if (solve->feet[i].weight != 0.0f || drop != 0.0f)
        {
            Tilt(pose, skeleton, &solve->feet[i], up, solve->tilt, rotations[i]);
        }
    }
    if (dropOut != NULL)
    {
        *dropOut = drop;
    }
    return mani_success;
}

maniResult maniPose_PlaceFeet(maniPose* pose, const maniSkeleton* skeleton,
                              const maniFeetSolve* solve, bool* reachedOut, float* dropOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = PlaceFeetWork(pose, skeleton, solve, reachedOut, dropOut);
    maniFloatEnvLeave(env);
    return result;
}
