// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) Guillaume Blanc (ozz-animation)
//
// Two-bone inverse kinematics, after ozz-animation's
// IKTwoBoneJob: the goal softened past a share of the chain's length,
// the middle turned about its hinge by the difference of the wanted and
// current angles (law of cosines, in cosines and sines: no acos), the
// start turned by the shortest arc of the chain onto the goal, then
// about the goal line to the pole's plane and by the twist. The pole's
// plane blends to the chain's own as the pole nears the goal line, so it
// never flips. Model frames come from the locals along the root path;
// a model-space turn T of a bone whose parent's model rotation is P
// becomes the local correction P* T P (mirrored under a mirrored
// parent).
//
// Altered from ozz-animation's IKTwoBoneJob.
// Theirs: the steps of the solve and the softened goal.
// Ours: the angles without an arc cosine, the hinge of a straight chain,
// the pole's blend near the goal line, and frames read from a pose.
// Their license is in LICENSES/MIT-ozz-animation.txt.

#include "maul-anim/ik.h"

#include "fpenv.h"
#include "ik_frame.h"
#include "ik_lanes.h"
#include "ik_two_bone.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

// The steps inlined into the single solve as well as kept for the
// batch: called through a function they cost the single solve about 90
// instructions in stores and reloads; inlined, about 12 remain, from
// the chain held in memory for the batch's sake.
#if defined(_MSC_VER) && !defined(__clang__)
#define FORCE_INLINE __forceinline
#else
#define FORCE_INLINE inline __attribute__((always_inline))
#endif

static float Larger(float a, float b)
{
    return a > b ? a : b;
}

// The goal from the start, softened as ozz's; whether it is reached.
static maniVec3 Soften(maniVec3 goal, float lengthA, float lengthB, float soften, bool* reached)
{
    float distance = maniIkLength(goal);
    float chain = lengthA + lengthB;
    float da = chain * soften;
    float ds = chain - da;
    *reached = distance <= da && distance > fabsf(lengthA - lengthB);
    if (distance > da && distance > 0.0f && ds > 0.0f)
    {
        float alpha = (distance - da) / ds;
        float op = alpha + 3.0f;
        float op2 = op * op;
        float ratio = 81.0f / (op2 * op2);
        float softened = da + ds - ds * ratio;
        return maniVec3Scale(goal, softened / distance);
    }
    return goal;
}

// The middle's opening axis in model space: the hinge given, else the
// chain's bend plane, else (straight) a perpendicular from the middle
// bone's x or z.
static maniVec3 Hinge(const maniTwoBoneSolve* solve, const maniIkFrame* middle, maniVec3 a,
                      maniVec3 b)
{
    maniVec3 zero = maniVec3Make(0.0f, 0.0f, 0.0f);
    maniQuat r = maniIkRotation(middle);
    if (maniIkNonzero(solve->hinge))
    {
        return maniIkNormalize(maniIkQuatRotate(r, solve->hinge), zero);
    }
    maniVec3 bend = maniVec3Cross(b, a);
    float scale = maniVec3Dot(a, a) * maniVec3Dot(b, b);
    if (maniVec3Dot(bend, bend) > 1e-12f * scale)
    {
        return maniIkNormalize(bend, zero);
    }
    maniVec3 u = maniIkNormalize(a, zero);
    maniVec3 axes[2] = {maniIkQuatRotate(r, maniVec3Make(1.0f, 0.0f, 0.0f)),
                        maniIkQuatRotate(r, maniVec3Make(0.0f, 0.0f, 1.0f))};
    for (int k = 0; k < 2; ++k)
    {
        maniVec3 p = maniVec3Sub(axes[k], maniVec3Scale(u, maniVec3Dot(axes[k], u)));
        if (maniVec3Dot(p, p) > 1e-6f)
        {
            return maniIkNormalize(p, zero);
        }
    }
    return zero;
}

// The middle's turn about axis h opening the angle at m from its current
// cosine to the one spanning the goal's distance; la and lb are a's and
// b's lengths.
static maniQuat Middle(maniVec3 a, maniVec3 b, float la, float lb, maniVec3 h, float goal)
{
    float lab = la * lb;
    if (!(lab > 0.0f) || maniVec3Dot(h, h) == 0.0f)
    {
        return maniQuatIdentity();
    }
    // The wanted angle's cosine and sine by the law of cosines, 1 - cos
    // and 1 + cos as products of sums and differences of the lengths so
    // a nearly straight or folded chain keeps its digits.
    float d = la - lb;
    float l = la + lb;
    float below = Larger(0.0f, (goal - d) * (goal + d));
    float above = Larger(0.0f, (l - goal) * (l + goal));
    float cw = 1.0f - below / (2.0f * lab);
    cw = goal >= l ? -1.0f : goal <= fabsf(d) ? 1.0f : cw;
    float sw = goal >= l || goal <= fabsf(d) ? 0.0f : sqrtf(below * above) / (2.0f * lab);
    // The current angle from the chain itself, negative when it bends
    // backward against the hinge.
    float cc = -maniVec3Dot(a, b) / lab;
    float sc = maniIkLength(maniVec3Cross(a, b)) / lab;
    sc = maniVec3Dot(maniVec3Cross(a, h), b) < 0.0f ? -sc : sc;
    return maniIkHalf(h, cw * cc + sw * sc, sw * cc - cw * sc);
}

bool maniTwoBoneValid(const maniPose* pose, const maniSkeleton* skeleton, const maniTwoBoneSolve* s)
{
    uint32_t n = skeleton->boneCount;
    return maniIkPoseUsable(pose, skeleton) && s->start < n && s->middle < n && s->end < n &&
           maniIkAbove(skeleton, s->start, s->middle) && maniIkAbove(skeleton, s->middle, s->end) &&
           maniIkFiniteVec(s->goal) && maniIkFiniteVec(s->pole) && maniIkFiniteVec(s->hinge) &&
           isfinite(s->twist) && s->soften >= 0.0f && s->soften <= 1.0f && s->weight >= 0.0f &&
           s->weight <= 1.0f;
}

static FORCE_INLINE void Frames(const maniPose* pose, const maniSkeleton* skeleton,
                                const maniTwoBoneSolve* solve, const maniIkFrame* startParent,
                                maniTwoBoneChain* chain)
{
    chain->startParent = startParent;
    maniIkFrame local = maniIkLocal(pose, solve->start);
    maniIkFrame start = maniIkMul(startParent, &local);
    maniIkFrame path =
        maniIkBelow(pose, skeleton, solve->start, maniSkeletonParentOf(skeleton, solve->middle));
    chain->middleParent = maniIkMul(&start, &path);
    local = maniIkLocal(pose, solve->middle);
    chain->middle = maniIkMul(&chain->middleParent, &local);
    path = maniIkBelow(pose, skeleton, solve->middle, solve->end);
    maniIkFrame end = maniIkMul(&chain->middle, &path);

    maniVec3 s = maniIkOrigin(&start);
    maniVec3 m = maniIkOrigin(&chain->middle);
    chain->v[0] = maniVec3Sub(m, s);
    chain->v[1] = maniVec3Sub(maniIkOrigin(&end), m);
    chain->v[2] = maniVec3Sub(solve->goal, s);
    // The turns depend on the chain's shape alone, and Hinge and Middle
    // multiply up to four lengths, which leave binary32's range for
    // lengths near 2^32 or 2^-32: the bones lead the scale, the goal kept
    // finite. Every square root the solve takes is of a product of an
    // even number of lengths, so it moves by a whole power of two too.
    maniIkRescale(chain->v);
}

static FORCE_INLINE void Turns(const maniTwoBoneSolve* solve, const maniTwoBoneChain* chain,
                               maniQuat* turnStartOut, maniQuat* turnMiddleOut, bool* reachedOut)
{
    maniVec3 a = chain->v[0];
    maniVec3 b = chain->v[1];
    bool reached = false;
    float la = maniIkLength(a);
    float lb = maniIkLength(b);
    maniVec3 goal = Soften(chain->v[2], la, lb, solve->soften, &reached);
    float goalLength = maniIkLength(goal);
    maniVec3 h = Hinge(solve, &chain->middle, a, b);
    maniQuat turnMiddle = Middle(a, b, la, lb, h, goalLength);
    maniVec3 reach = maniVec3Add(a, maniIkQuatRotate(turnMiddle, b));
    maniQuat turnStart = maniQuatBetween(reach, goal);
    if (goalLength > 0.0f && maniVec3Dot(reach, reach) > 0.0f)
    {
        maniVec3 u = maniVec3Scale(goal, 1.0f / goalLength);
        maniQuat plane = maniIkPlane(u, maniIkQuatRotate(turnStart, h), solve->pole);
        turnStart = maniIkQuatMul(plane, turnStart);
        if (solve->twist != 0.0f)
        {
            turnStart = maniIkQuatMul(maniQuatFromAxisAngle(u, solve->twist), turnStart);
        }
    }
    else
    {
        turnStart = maniQuatIdentity();
    }
    *turnStartOut = turnStart;
    *turnMiddleOut = turnMiddle;
    *reachedOut = reached;
}

static FORCE_INLINE void Apply(maniPose* pose, const maniTwoBoneSolve* solve,
                               const maniTwoBoneChain* chain, maniQuat turnStart,
                               maniQuat turnMiddle)
{
    maniIkCorrect(pose, solve->start,
                  maniIkWeighted(maniIkInParent(turnStart, chain->startParent), solve->weight));
    maniIkCorrect(pose, solve->middle,
                  maniIkWeighted(maniIkInParent(turnMiddle, &chain->middleParent), solve->weight));
}

void maniTwoBoneFrames(const maniPose* pose, const maniSkeleton* skeleton,
                       const maniTwoBoneSolve* solve, const maniIkFrame* startParent,
                       maniTwoBoneChain* chain)
{
    Frames(pose, skeleton, solve, startParent, chain);
}

void maniTwoBoneTurns(const maniTwoBoneSolve* solve, const maniTwoBoneChain* chain,
                      maniQuat* turnStartOut, maniQuat* turnMiddleOut, bool* reachedOut)
{
    Turns(solve, chain, turnStartOut, turnMiddleOut, reachedOut);
}

void maniTwoBoneApply(maniPose* pose, const maniTwoBoneSolve* solve, const maniTwoBoneChain* chain,
                      maniQuat turnStart, maniQuat turnMiddle)
{
    Apply(pose, solve, chain, turnStart, turnMiddle);
}

static MANI_NOINLINE maniResult SolveTwoBoneWork(maniPose* pose, const maniSkeleton* skeleton,
                                                 const maniTwoBoneSolve* solve, bool* reachedOut)
{
    if (pose == NULL || !maniSkeletonValid(skeleton) || solve == NULL ||
        !maniTwoBoneValid(pose, skeleton, solve))
    {
        return mani_errorInvalid;
    }
    maniIkFrame startParent = maniIkParentModel(pose, skeleton, solve->start);
    maniTwoBoneChain chain;
    Frames(pose, skeleton, solve, &startParent, &chain);
    maniQuat turnStart;
    maniQuat turnMiddle;
    bool reached = false;
    Turns(solve, &chain, &turnStart, &turnMiddle, &reached);
    Apply(pose, solve, &chain, turnStart, turnMiddle);
    if (reachedOut != NULL)
    {
        *reachedOut = reached && solve->weight >= 1.0f;
    }
    return mani_success;
}

maniResult maniPose_SolveTwoBone(maniPose* pose, const maniSkeleton* skeleton,
                                 const maniTwoBoneSolve* solve, bool* reachedOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SolveTwoBoneWork(pose, skeleton, solve, reachedOut);
    maniFloatEnvLeave(env);
    return result;
}
