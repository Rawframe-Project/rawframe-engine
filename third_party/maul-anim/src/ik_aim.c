// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) Guillaume Blanc (ozz-animation)
//
// Aim and look-at, after ozz-animation's IKAimJob: the
// aiming bone's forward line through its offset point moved so the
// point aims at the goal (the forward replaced by the vector from the
// bone to where that line meets the sphere of the goal's distance), the
// shortest arc of it onto the goal, then a turn about the aim line
// taking the up axis's plane to the pole's (blended near the line as the
// two-bone solve's), then the twist. A chain turns root first, each bone
// its share of the aim still needed from it down, recomputed after the
// bones above it turned; the last turns what is left, so it ends aimed.
// A cone bends the goal onto its edge first.
//
// Altered from ozz-animation's IKAimJob.
// Theirs: the forward line through an offset point, and the order of the
// turns.
// Ours: the cone, the chain with its shares, and the pole's blend near the
// aim line.
// Their license is in LICENSES/MIT-ozz-animation.txt.

#include "ik_aim.h"

#include "fpenv.h"
#include "ik_frame.h"
#include "ik_lanes.h"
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

// The direction the aiming bone's forward takes from its origin so that
// its line through the offset point passes through the goal t (from the
// origin), at a length of order 1; false when the offset lies further
// from the forward line than the goal from the origin. The direction
// depends on the shape of t and the offset alone, and both are squared
// here, so they are scaled together first.
MANI_NODISCARD static bool Aimed(maniVec3 forward, maniVec3 offset, maniVec3 t, maniVec3* aimedOut)
{
    maniVec3 v[3] = {t, offset, maniVec3Make(0.0f, 0.0f, 0.0f)};
    maniIkRescale(v);
    float ao = maniVec3Dot(forward, v[1]);
    float ac2 = maniVec3Dot(v[1], v[1]) - ao * ao;
    float r2 = maniVec3Dot(v[0], v[0]);
    if (!(r2 > 0.0f) || ac2 > r2)
    {
        return false;
    }
    *aimedOut = maniVec3Add(v[1], maniVec3Scale(forward, sqrtf(r2 - ac2) - ao));
    return true;
}

// The forward, offset and up of the aiming bone's local frame in model
// space, into out: carried by the bone's whole model frame, scale and
// mirror included, the forward then made unit (the rigid rotation's
// forward where the frame flattens it); by the bone's rotation alone
// while the frame is unscaled.
static MANI_NOINLINE void Carry(const maniAimSolve* s, const maniIkFrame* aiming, maniVec3 out[3])
{
    maniQuat q = maniIkRotation(aiming);
    out[0] = maniIkQuatRotate(q, s->forward);
    if (!aiming->scaled)
    {
        out[1] = maniIkQuatRotate(q, s->offset);
        out[2] = maniIkQuatRotate(q, s->up);
        return;
    }
    const maniAffine* m = &aiming->affine;
    out[0] = maniIkNormalize(maniAffineTransformVector(m, s->forward), out[0]);
    out[1] = maniAffineTransformVector(m, s->offset);
    out[2] = maniAffineTransformVector(m, s->up);
}

// The model-space turn of the aiming bone, about its origin, that aims
// it at the goal; the identity when the goal cannot be aimed at.
static maniQuat Turn(const maniAimSolve* s, const maniIkFrame* aiming, maniVec3 goal, bool* aimed)
{
    maniVec3 carried[3];
    Carry(s, aiming, carried);
    maniVec3 t = maniVec3Sub(goal, maniIkOrigin(aiming));
    maniVec3 from;
    *aimed = Aimed(carried[0], carried[1], t, &from);
    if (!*aimed)
    {
        return maniQuatIdentity();
    }
    maniQuat turn = maniQuatBetween(from, t);
    maniVec3 u = maniVec3Scale(t, 1.0f / maniIkLength(t));
    maniVec3 up = maniIkQuatRotate(turn, carried[2]);
    turn = maniIkQuatMul(maniIkPlane(u, maniVec3Cross(u, up), s->pole), turn);
    return s->twist != 0.0f ? maniIkQuatMul(maniQuatFromAxisAngle(u, s->twist), turn) : turn;
}

// The goal bent onto the cone's edge about the aiming bone's input
// forward line, when further from it than the cone allows.
static maniVec3 Coned(const maniAimSolve* s, const maniIkFrame* aiming, bool* inside)
{
    *inside = true;
    if (s->cone == 0.0f)
    {
        return s->goal;
    }
    maniVec3 carried[3];
    Carry(s, aiming, carried);
    maniVec3 o = maniIkOrigin(aiming);
    maniVec3 t = maniVec3Sub(s->goal, o);
    maniVec3 from;
    if (!Aimed(carried[0], carried[1], t, &from))
    {
        return s->goal;
    }
    maniVec3 axis = maniVec3Cross(from, t);
    float sine = maniIkLength(axis);
    float angle = maniAtan2(sine, maniVec3Dot(from, t));
    if (angle <= s->cone || !(sine > 0.0f))
    {
        return s->goal;
    }
    *inside = false;
    maniQuat edge = maniQuatFromAxisAngle(maniVec3Scale(axis, 1.0f / sine), s->cone);
    maniVec3 d = maniIkNormalize(maniIkQuatRotate(edge, from), from);
    return maniVec3Add(o, maniVec3Scale(d, maniIkLength(t)));
}

maniResult maniAimCheck(const maniSkeleton* skeleton, const maniAimSolve* s)
{
    if (s->count > MANI_MAX_AIM_BONES)
    {
        return mani_errorLimit;
    }
    if (s->count == 0)
    {
        return mani_errorInvalid;
    }
    float total = 0.0f;
    for (uint32_t k = 0; k < s->count; ++k)
    {
        if (s->bones[k] >= skeleton->boneCount || !(s->shares[k] >= 0.0f) ||
            !isfinite(s->shares[k]) ||
            (k > 0 && !maniIkAbove(skeleton, s->bones[k - 1], s->bones[k])))
        {
            return mani_errorInvalid;
        }
        total += s->shares[k];
    }
    float length = maniIkLength(s->forward);
    bool valid = total > 0.0f && isfinite(total) && fabsf(length - 1.0f) <= 1e-3f &&
                 maniIkFiniteVec(s->goal) && maniIkFiniteVec(s->pole) &&
                 maniIkFiniteVec(s->offset) && maniIkFiniteVec(s->up) && isfinite(s->twist) &&
                 s->cone >= 0.0f && s->cone <= MANI_AIM_MAX_CONE && s->weight >= 0.0f &&
                 s->weight <= 1.0f;
    return valid ? mani_success : mani_errorInvalid;
}

void maniAimSolveUnder(maniPose* pose, const maniSkeleton* skeleton, const maniAimSolve* solve,
                       const maniIkFrame* given, bool* reachedOut)
{
    uint32_t last = solve->bones[solve->count - 1];
    maniIkFrame parent = *given;
    maniIkFrame local = maniIkLocal(pose, solve->bones[0]);
    maniIkFrame frame = maniIkMul(&parent, &local);
    maniIkFrame below = maniIkBelow(pose, skeleton, solve->bones[0], last);
    maniIkFrame aiming = maniIkMul(&frame, &below);
    bool inside = true;
    maniVec3 goal = Coned(solve, &aiming, &inside);
    float remaining = 0.0f;
    for (uint32_t k = 0; k < solve->count; ++k)
    {
        remaining += solve->shares[k];
    }
    maniTransform before[MANI_MAX_AIM_BONES];
    maniQuat corrections[MANI_MAX_AIM_BONES];
    bool aimed = false;
    for (uint32_t k = 0; k < solve->count; ++k)
    {
        uint32_t bone = solve->bones[k];
        if (k > 0)
        {
            // The parent's frame carried down from the bone above, as it
            // turned, rather than walked from the root again.
            uint32_t above = solve->bones[k - 1];
            local = maniIkLocal(pose, above);
            frame = maniIkMul(&parent, &local);
            below = maniIkBelow(pose, skeleton, above, maniSkeletonParentOf(skeleton, bone));
            parent = maniIkMul(&frame, &below);
            local = maniIkLocal(pose, bone);
            frame = maniIkMul(&parent, &local);
            below = maniIkBelow(pose, skeleton, bone, last);
            aiming = maniIkMul(&frame, &below);
        }
        maniQuat turn = Turn(solve, &aiming, goal, &aimed);
        float share = k + 1 == solve->count ? 1.0f
                      : remaining > 0.0f    ? solve->shares[k] / remaining
                                            : 0.0f;
        remaining -= solve->shares[k];
        turn = maniIkWeighted(turn, 1.0f);
        turn = share >= 1.0f ? turn : maniQuatSlerp(maniQuatIdentity(), turn, share);
        before[k] = maniPose_GetLocal(pose, bone);
        corrections[k] = maniIkInParent(turn, &parent);
        maniIkCorrect(pose, bone, corrections[k]);
    }
    if (solve->weight < 1.0f)
    {
        // Each correction weighted on the input pose.
        for (uint32_t k = 0; k < solve->count; ++k)
        {
            maniPose_SetLocal(pose, solve->bones[k], before[k]);
            maniIkCorrect(pose, solve->bones[k], maniIkWeighted(corrections[k], solve->weight));
        }
    }
    if (reachedOut != NULL)
    {
        *reachedOut = aimed && inside && solve->weight >= 1.0f;
    }
}

static MANI_NOINLINE maniResult SolveAimWork(maniPose* pose, const maniSkeleton* skeleton,
                                             const maniAimSolve* solve, bool* reachedOut)
{
    if (pose == NULL || !maniSkeletonValid(skeleton) || solve == NULL)
    {
        return mani_errorInvalid;
    }
    if (solve->count > MANI_MAX_AIM_BONES)
    {
        return mani_errorLimit;
    }
    if (!maniIkPoseUsable(pose, skeleton))
    {
        return mani_errorInvalid;
    }
    maniResult checked = maniAimCheck(skeleton, solve);
    if (checked != mani_success)
    {
        return checked;
    }
    maniIkFrame parent = maniIkParentModel(pose, skeleton, solve->bones[0]);
    maniAimSolveUnder(pose, skeleton, solve, &parent, reachedOut);
    return mani_success;
}

maniResult maniPose_SolveAim(maniPose* pose, const maniSkeleton* skeleton,
                             const maniAimSolve* solve, bool* reachedOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SolveAimWork(pose, skeleton, solve, reachedOut);
    maniFloatEnvLeave(env);
    return result;
}
