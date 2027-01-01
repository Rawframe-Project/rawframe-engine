// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) Guillaume Blanc (ozz-animation)
//
// Two-bone solves of one pose, four chains at a time. Each chain's
// frames come from the scalar steps (src/ik_two_bone.h), the root path's
// frames shared with the chain before it as far as their paths agree;
// the turns are taken for four chains at once, one per lane, every
// operation the scalar's in its order (src/ik_soa.h); the corrections
// are written by the scalar step. So each chain gets the single solve's
// bits. A lane whose length the lanes cannot serve (a sum of squares out
// of range), the binary64 shortest arc and the twist are each taken by
// the scalar code for that lane alone. Chains are independent (no
// written bone lies on another chain's root path), so the order of the
// solves never matters and none sees another's corrections.
//
// Runs the steps of ik.c, which are altered from ozz-animation's
// IKTwoBoneJob.
// Theirs: the steps of the solve and the softened goal.
// Ours: what ik.c says is ours, and the four lanes.
// Their license is in LICENSES/MIT-ozz-animation.txt.

#include "fpenv.h"
#include "ik_frame.h"
#include "ik_lanes.h"
#include "ik_soa.h"
#include "ik_two_bone.h"
#include "pose_memory.h"
#include "simd.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LANES 4

typedef struct FrameLanes
{
    float rotation[4][LANES];
    float origin[3][LANES];
} FrameLanes;

// A group of up to four chains on four lanes, from their frames to their
// corrections. A chain with a scaled frame takes the scalar steps
// throughout, in chains; the lanes it and the lanes past count leave
// repeat a served lane and are dropped.
typedef struct Group
{
    int count;
    int first;
    const maniTwoBoneSolve* solves[LANES];
    maniIkFrame startParents[LANES];
    bool scalar[LANES];
    maniTwoBoneChain chains[LANES];
    float a[3][LANES];
    float b[3][LANES];
    float goal[3][LANES];
    float hinge[3][LANES];
    float pole[3][LANES];
    float middle[4][LANES];
    float startParent[4][LANES];
    float middleParent[4][LANES];
    // The start's and middle's locals as read, each of scale 1.
    FrameLanes locals[2];
    float soften[LANES];
    float weight[LANES];
    float turnStart[4][LANES];
    float turnMiddle[4][LANES];
    bool reached[LANES];
} Group;

static void PutFrame(FrameLanes* to, int k, const maniIkFrame* f)
{
    maniIkPutQuat(to->rotation, k, f->rotation);
    maniIkPutVec(to->origin, k, f->origin);
}

// maniIkMul of frames without a scale, four at once: the rotations'
// product, a's origin plus b's turned by a's rotation.
static void MulLanes(maniIkQ4* rotation, maniIkV4* origin, maniIkQ4 ar, maniIkV4 ao, maniIkQ4 br,
                     maniIkV4 bo)
{
    *origin = maniIkV4Add(ao, maniIkQ4Rotate(ar, bo));
    *rotation = maniIkQ4Mul(ar, br);
}

// A served lane's chain for the scalar steps: the frames' rotations
// (an unscaled frame's origin is not read by the turns or corrections)
// and the shape.
static void ChainOf(const Group* g, int k, maniTwoBoneChain* chain)
{
    chain->startParent = &g->startParents[k];
    chain->middleParent = (maniIkFrame){.rotation = maniIkQuatAt(g->middleParent, k)};
    chain->middle = (maniIkFrame){.rotation = maniIkQuatAt(g->middle, k)};
    chain->v[0] = maniIkVecAt(g->a, k);
    chain->v[1] = maniIkVecAt(g->b, k);
    chain->v[2] = maniIkVecAt(g->goal, k);
}

// A group's chains read chain by chain into the lanes' inputs: the
// start's parent's frame, the start's local, the path to the middle's
// parent, the middle's local and the path to the end. A chain with a
// scaled frame takes the scalar step. The first served lane, or -1.
static int Gather(const maniPose* pose, const maniSkeleton* skeleton, Group* g, FrameLanes in[5],
                  float goals[3][LANES])
{
    static const maniIkFrame kNone = {.rotation = {0.0f, 0.0f, 0.0f, 1.0f}};
    const float* locals = maniPoseLocalsRead(pose);
    int first = -1;
    for (int k = 0; k < g->count; ++k)
    {
        const maniTwoBoneSolve* s = g->solves[k];
        // maniIkBelow's frames, read from the slots when a path is no bone
        // or one, as it is for most chains.
        uint32_t aboveMiddle = maniSkeletonParentInline(skeleton, s->middle);
        uint32_t aboveEnd = maniSkeletonParentInline(skeleton, s->end);
        maniIkFrame f[5] = {
            g->startParents[k],
            maniIkLocalAt(locals, s->start),
            aboveMiddle == s->start ? kNone : maniIkBelow(pose, skeleton, s->start, aboveMiddle),
            maniIkLocalAt(locals, s->middle),
            aboveEnd == s->middle ? maniIkLocalAt(locals, s->end)
                                  : maniIkBelow(pose, skeleton, s->middle, s->end),
        };
        g->scalar[k] = f[0].scaled || f[1].scaled || f[2].scaled || f[3].scaled || f[4].scaled;
        if (g->scalar[k])
        {
            maniTwoBoneFrames(pose, skeleton, s, &g->startParents[k], &g->chains[k]);
            continue;
        }
        first = first < 0 ? k : first;
        for (int j = 0; j < 5; ++j)
        {
            PutFrame(&in[j], k, &f[j]);
        }
        maniIkPutVec(goals, k, s->goal);
        maniIkPutVec(g->hinge, k, s->hinge);
        maniIkPutVec(g->pole, k, s->pole);
        g->soften[k] = s->soften;
        g->weight[k] = s->weight;
    }
    return first;
}

// The lanes no served chain fills repeat the first served lane.
static void Pad(Group* g, FrameLanes in[5], float goals[3][LANES])
{
    int first = g->first;
    for (int k = 0; k < LANES; ++k)
    {
        if (k < g->count && !g->scalar[k])
        {
            continue;
        }
        for (int j = 0; j < 5; ++j)
        {
            for (int c = 0; c < 4; ++c)
            {
                maniIkCopyLane(in[j].rotation[c], k, first);
            }
            for (int c = 0; c < 3; ++c)
            {
                maniIkCopyLane(in[j].origin[c], k, first);
            }
        }
        for (int c = 0; c < 3; ++c)
        {
            maniIkCopyLane(goals[c], k, first);
            maniIkCopyLane(g->hinge[c], k, first);
            maniIkCopyLane(g->pole[c], k, first);
        }
        maniIkCopyLane(g->soften, k, first);
        maniIkCopyLane(g->weight, k, first);
    }
}

// The four frame products on four lanes and the chain's shape, rescaled
// chain by chain.
static void Shape(Group* g, const FrameLanes in[5], const float goals[3][LANES])
{
    maniIkQ4 r[5];
    maniIkV4 o[5];
    for (int j = 0; j < 5; ++j)
    {
        r[j] = maniIkLoadQuat(in[j].rotation);
        o[j] = maniIkLoadVec(in[j].origin);
    }
    maniIkQ4 startR;
    maniIkV4 startO;
    maniIkQ4 parentR;
    maniIkV4 parentO;
    maniIkQ4 middleR;
    maniIkV4 middleO;
    maniIkQ4 endR;
    maniIkV4 endO;
    MulLanes(&startR, &startO, r[0], o[0], r[1], o[1]);
    MulLanes(&parentR, &parentO, startR, startO, r[2], o[2]);
    MulLanes(&middleR, &middleO, parentR, parentO, r[3], o[3]);
    MulLanes(&endR, &endO, middleR, middleO, r[4], o[4]);
    (void)endR;
    maniIkStoreQuat(g->startParent, r[0]);
    g->locals[0] = in[1];
    g->locals[1] = in[3];
    maniIkStoreQuat(g->middleParent, parentR);
    maniIkStoreQuat(g->middle, middleR);
    maniIkStoreVec(g->a, maniIkV4Sub(middleO, startO));
    maniIkStoreVec(g->b, maniIkV4Sub(endO, middleO));
    maniIkStoreVec(g->goal, maniIkV4Sub(maniIkLoadVec(goals), startO));
    // maniIkRescale changes only a shape whose bones' largest component is
    // past 2^24 or below 2^-24 and not 0; a lane with every component
    // finite and its largest in range keeps its bits and skips the call.
    float alone[LANES];
    maniF4Store(alone, maniIkOrdinary(maniIkLoadVec(g->a), maniIkLoadVec(g->b)));
    for (int k = 0; k < g->count; ++k)
    {
        uint32_t bits;
        memcpy(&bits, &alone[k], sizeof bits);
        if (g->scalar[k] || bits != 0)
        {
            continue;
        }
        maniVec3 v[3] = {maniIkVecAt(g->a, k), maniIkVecAt(g->b, k), maniIkVecAt(g->goal, k)};
        maniIkRescale(v);
        maniIkPutVec(g->a, k, v[0]);
        maniIkPutVec(g->b, k, v[1]);
        maniIkPutVec(g->goal, k, v[2]);
    }
}

// maniTwoBoneFrames for a group: the locals and the paths between each
// chain's bones read chain by chain, the four frame products on four
// lanes while every frame is without a scale, the shape rescaled chain
// by chain. Whether any lane is served.
MANI_NODISCARD static bool Frames(const maniPose* pose, const maniSkeleton* skeleton, Group* g)
{
    FrameLanes in[5];
    float goals[3][LANES];
    g->first = Gather(pose, skeleton, g, in, goals);
    if (g->first < 0)
    {
        return false;
    }
    Pad(g, in, goals);
    Shape(g, in, goals);
    return true;
}

// ik.c's Hinge on four lanes.
static maniIkV4 Hinge(maniIkQ4 r, maniIkV4 hinge, maniIkV4 a, maniIkV4 b, manif4* bad)
{
    manif4 zero = maniF4Zero();
    maniIkV4 none = maniIkV4Set(0.0f, 0.0f, 0.0f);
    manif4 hingeLength;
    *bad = maniIkOr(*bad, maniIkLengthBad(hinge, &hingeLength));
    manif4 given = maniF4GT(hingeLength, zero);
    manif4 site;
    maniIkV4 fromHinge = maniIkNormalizeBad(maniIkQ4Rotate(r, hinge), none, &site);
    *bad = maniIkGain(*bad, given, site);

    maniIkV4 bend = maniIkV4Cross(b, a);
    manif4 scale = maniF4Mul(maniIkV4Dot(a, a), maniIkV4Dot(b, b));
    manif4 bent = maniF4And(
        maniIkNot(given), maniF4GT(maniIkV4Dot(bend, bend), maniF4Mul(maniF4Set1(1e-12f), scale)));
    maniIkV4 fromBend = maniIkNormalizeBad(bend, none, &site);
    *bad = maniIkGain(*bad, bent, site);

    manif4 straight = maniF4And(maniIkNot(given), maniIkNot(bent));
    maniIkV4 u = maniIkNormalizeBad(a, none, &site);
    *bad = maniIkGain(*bad, straight, site);
    maniIkV4 axes[2] = {maniIkQ4Rotate(r, maniIkV4Set(1.0f, 0.0f, 0.0f)),
                        maniIkQ4Rotate(r, maniIkV4Set(0.0f, 0.0f, 1.0f))};
    maniIkV4 fromAxes = none;
    manif4 open = straight;
    for (int k = 0; k < 2; ++k)
    {
        maniIkV4 p = maniIkV4Sub(axes[k], maniIkV4Scale(u, maniIkV4Dot(axes[k], u)));
        manif4 fits = maniF4And(open, maniF4GT(maniIkV4Dot(p, p), maniF4Set1(1e-6f)));
        maniIkV4 n = maniIkNormalizeBad(p, none, &site);
        *bad = maniIkGain(*bad, fits, site);
        fromAxes = maniIkV4Select(fits, n, fromAxes);
        open = maniF4And(open, maniIkNot(fits));
    }
    return maniIkV4Select(given, fromHinge, maniIkV4Select(bent, fromBend, fromAxes));
}

// ik.c's Middle on four lanes.
static maniIkQ4 Middle(maniIkV4 a, maniIkV4 b, manif4 la, manif4 lb, maniIkV4 h, manif4 goal,
                       manif4* bad)
{
    manif4 zero = maniF4Zero();
    manif4 one = maniF4Set1(1.0f);
    manif4 lab = maniF4Mul(la, lb);
    manif4 turns = maniF4And(maniF4GT(lab, zero), maniIkNot(maniF4EQ(maniIkV4Dot(h, h), zero)));
    manif4 d = maniF4Sub(la, lb);
    manif4 l = maniF4Add(la, lb);
    manif4 below = maniF4Max(zero, maniF4Mul(maniF4Sub(goal, d), maniF4Add(goal, d)));
    manif4 above = maniF4Max(zero, maniF4Mul(maniF4Sub(l, goal), maniF4Add(l, goal)));
    manif4 twice = maniF4Mul(maniF4Set1(2.0f), lab);
    manif4 far = maniIkGE(goal, l);
    manif4 near = maniIkLE(goal, maniIkAbs(d));
    manif4 cw = maniF4Sub(one, maniF4Div(below, twice));
    cw = maniF4Select(far, maniF4Set1(-1.0f), maniF4Select(near, one, cw));
    manif4 sw = maniF4Select(maniIkOr(far, near), zero,
                             maniF4Div(maniF4Sqrt(maniF4Mul(below, above)), twice));
    manif4 cc = maniF4Div(maniF4Neg(maniIkV4Dot(a, b)), lab);
    manif4 crossLength;
    *bad = maniIkGain(*bad, turns, maniIkLengthBad(maniIkV4Cross(a, b), &crossLength));
    manif4 sc = maniF4Div(crossLength, lab);
    sc = maniF4Select(maniF4LT(maniIkV4Dot(maniIkV4Cross(a, h), b), zero), maniF4Neg(sc), sc);
    maniIkQ4 q = maniIkQ4Half(h, maniF4Add(maniF4Mul(cw, cc), maniF4Mul(sw, sc)),
                              maniF4Sub(maniF4Mul(sw, cc), maniF4Mul(cw, sc)));
    return maniIkQ4Select(turns, q, maniIkQ4Identity());
}

// ik.c's Soften on four lanes: the goal from the start softened, and the
// lanes within reach.
static maniIkV4 Soften(maniIkV4 target, manif4 la, manif4 lb, manif4 soften, manif4* within,
                       manif4* bad)
{
    manif4 zero = maniF4Zero();
    manif4 distance = maniIkV4Length(target, bad);
    manif4 chain = maniF4Add(la, lb);
    manif4 da = maniF4Mul(chain, soften);
    manif4 ds = maniF4Sub(chain, da);
    *within = maniF4And(maniIkLE(distance, da), maniF4GT(distance, maniIkAbs(maniF4Sub(la, lb))));
    manif4 alpha = maniF4Div(maniF4Sub(distance, da), ds);
    manif4 op = maniF4Add(alpha, maniF4Set1(3.0f));
    manif4 op2 = maniF4Mul(op, op);
    manif4 ratio = maniF4Div(maniF4Set1(81.0f), maniF4Mul(op2, op2));
    manif4 softened = maniF4Sub(maniF4Add(da, ds), maniF4Mul(ds, ratio));
    manif4 soft =
        maniF4And(maniF4And(maniF4GT(distance, da), maniF4GT(distance, zero)), maniF4GT(ds, zero));
    return maniIkV4Select(soft, maniIkV4Scale(target, maniF4Div(softened, distance)), target);
}

// The binary64 shortest arc from reach onto goal, lane by lane for the
// served lanes; the others repeat the first served lane's.
static maniIkQ4 Arcs(const Group* g, maniIkV4 reach, maniIkV4 goal)
{
    float reachs[3][LANES];
    float goals[3][LANES];
    float arcs[4][LANES];
    maniIkStoreVec(reachs, reach);
    maniIkStoreVec(goals, goal);
    for (int k = 0; k < LANES; ++k)
    {
        if ((k < g->count && !g->scalar[k]) || k == g->first)
        {
            maniIkPutQuat(arcs, k, maniQuatBetween(maniIkVecAt(reachs, k), maniIkVecAt(goals, k)));
        }
    }
    for (int k = 0; k < LANES; ++k)
    {
        if (!(k < g->count && !g->scalar[k]))
        {
            for (int c = 0; c < 4; ++c)
            {
                maniIkCopyLane(arcs[c], k, g->first);
            }
        }
    }
    return maniIkLoadQuat(arcs);
}

// The lanes' turns stored, then lane by lane: a lane the lanes cannot
// serve by the scalar step, the twist, the reach.
static void Finish(Group* g, maniIkQ4 start, maniIkQ4 middle, maniIkV4 u, manif4 aimed, manif4 bad,
                   manif4 within)
{
    float us[3][LANES];
    float aims[LANES];
    float bads[LANES];
    float withins[LANES];
    maniIkStoreQuat(g->turnStart, start);
    maniIkStoreQuat(g->turnMiddle, middle);
    maniIkStoreVec(us, u);
    maniF4Store(aims, aimed);
    maniF4Store(bads, bad);
    maniF4Store(withins, within);
    for (int k = 0; k < g->count; ++k)
    {
        if (g->scalar[k])
        {
            continue;
        }
        uint32_t bits;
        memcpy(&bits, &bads[k], sizeof bits);
        if (bits != 0)
        {
            maniTwoBoneChain one;
            ChainOf(g, k, &one);
            maniQuat ts;
            maniQuat tm;
            maniTwoBoneTurns(g->solves[k], &one, &ts, &tm, &g->reached[k]);
            maniIkPutQuat(g->turnStart, k, ts);
            maniIkPutQuat(g->turnMiddle, k, tm);
            continue;
        }
        memcpy(&bits, &aims[k], sizeof bits);
        if (bits != 0 && g->solves[k]->twist != 0.0f)
        {
            maniQuat q = maniIkQuatAt(g->turnStart, k);
            q = maniIkQuatMul(maniQuatFromAxisAngle(maniIkVecAt(us, k), g->solves[k]->twist), q);
            maniIkPutQuat(g->turnStart, k, q);
        }
        memcpy(&bits, &withins[k], sizeof bits);
        g->reached[k] = bits != 0;
    }
}

// maniTwoBoneTurns for a group: the served lanes on four lanes, a lane
// the lanes cannot serve and a chain with a scaled frame by the scalar
// step; the twist and the binary64 shortest arc lane by lane.
static void Turns(Group* g, bool served)
{
    if (served)
    {
        manif4 zero = maniF4Zero();
        manif4 bad = zero;
        maniIkV4 a = maniIkLoadVec(g->a);
        maniIkV4 b = maniIkLoadVec(g->b);
        manif4 la = maniIkV4Length(a, &bad);
        manif4 lb = maniIkV4Length(b, &bad);
        manif4 within;
        maniIkV4 goal =
            Soften(maniIkLoadVec(g->goal), la, lb, maniF4Load(g->soften), &within, &bad);
        manif4 goalLength = maniIkV4Length(goal, &bad);
        // maniIkRotation of the middle, taken unconditionally by Hinge.
        maniIkQ4 r = maniIkQ4Normalize(maniIkLoadQuat(g->middle), &bad);
        maniIkV4 h = Hinge(r, maniIkLoadVec(g->hinge), a, b, &bad);
        maniIkQ4 middle = Middle(a, b, la, lb, h, goalLength, &bad);
        maniIkV4 reach = maniIkV4Add(a, maniIkQ4Rotate(middle, b));
        maniIkQ4 start = Arcs(g, reach, goal);
        manif4 aimed =
            maniF4And(maniF4GT(goalLength, zero), maniF4GT(maniIkV4Dot(reach, reach), zero));
        maniIkV4 u = maniIkV4Scale(goal, maniF4Div(maniF4Set1(1.0f), goalLength));
        maniIkQ4 plane =
            maniIkQ4Plane(u, maniIkQ4Rotate(start, h), maniIkLoadVec(g->pole), aimed, &bad);
        start = maniIkQ4Select(aimed, maniIkQ4Mul(plane, start), maniIkQ4Identity());
        Finish(g, start, middle, u, aimed, bad, within);
    }
    for (int k = 0; k < g->count; ++k)
    {
        if (g->scalar[k])
        {
            maniQuat ts;
            maniQuat tm;
            maniTwoBoneTurns(g->solves[k], &g->chains[k], &ts, &tm, &g->reached[k]);
            maniIkPutQuat(g->turnStart, k, ts);
            maniIkPutQuat(g->turnMiddle, k, tm);
        }
    }
}

// maniIkInParent then maniIkWeighted on four lanes, for parents without
// a scale (whose rotation is their rotation made unit, never mirrored).
static maniIkQ4 Correction(maniIkQ4 turn, maniIkQ4 parent, manif4 weight, manif4* bad)
{
    maniIkQ4 p = maniIkQ4Normalize(parent, bad);
    maniIkQ4 conjugate = {maniF4Neg(p.x), maniF4Neg(p.y), maniF4Neg(p.z), p.w};
    maniIkQ4 q = maniIkQ4Mul(maniIkQ4Mul(conjugate, turn), p);
    q = maniIkQ4Select(maniF4LT(q.w, maniF4Zero()), maniIkQ4Neg(q), q);
    manif4 whole = maniIkGE(weight, maniF4Set1(1.0f));
    manif4 site = maniF4Zero();
    maniIkQ4 blended = maniIkQ4NlerpFromIdentity(q, weight, &site);
    *bad = maniIkGain(*bad, maniIkNot(whole), site);
    return maniIkQ4Select(whole, q, blended);
}

// maniTwoBoneApply for a group: the conjugations, weights and products
// of the served lanes on four lanes (maniIkCorrect's product and
// normalize), the locals read and written chain by chain; a lane the
// lanes cannot serve and a chain with a scaled frame by the scalar step.
static void Apply(maniPose* pose, Group* g, bool served)
{
    for (int k = 0; k < g->count; ++k)
    {
        if (g->scalar[k])
        {
            maniTwoBoneApply(pose, g->solves[k], &g->chains[k], maniIkQuatAt(g->turnStart, k),
                             maniIkQuatAt(g->turnMiddle, k));
        }
    }
    if (!served)
    {
        return;
    }
    // A served chain's locals are those Frames read, each of scale 1.
    for (int k = 0; k < LANES; ++k)
    {
        if (k >= g->count || g->scalar[k])
        {
            for (int c = 0; c < 4; ++c)
            {
                maniIkCopyLane(g->turnStart[c], k, g->first);
                maniIkCopyLane(g->turnMiddle[c], k, g->first);
            }
        }
    }
    manif4 bad = maniF4Zero();
    manif4 weight = maniF4Load(g->weight);
    float rotations[2][4][LANES];
    maniIkQ4 c =
        Correction(maniIkLoadQuat(g->turnStart), maniIkLoadQuat(g->startParent), weight, &bad);
    maniIkStoreQuat(rotations[0],
                    maniIkQ4Normalize(maniIkQ4Mul(c, maniIkLoadQuat(g->locals[0].rotation)), &bad));
    c = Correction(maniIkLoadQuat(g->turnMiddle), maniIkLoadQuat(g->middleParent), weight, &bad);
    maniIkStoreQuat(rotations[1],
                    maniIkQ4Normalize(maniIkQ4Mul(c, maniIkLoadQuat(g->locals[1].rotation)), &bad));
    float bads[LANES];
    maniF4Store(bads, bad);
    for (int k = 0; k < g->count; ++k)
    {
        if (g->scalar[k])
        {
            continue;
        }
        uint32_t bits;
        memcpy(&bits, &bads[k], sizeof bits);
        if (bits != 0)
        {
            maniTwoBoneChain chain;
            ChainOf(g, k, &chain);
            maniTwoBoneApply(pose, g->solves[k], &chain, maniIkQuatAt(g->turnStart, k),
                             maniIkQuatAt(g->turnMiddle, k));
            continue;
        }
        // Only the rotation changes: its four floats into the slot, the
        // model marked stale once for the call.
        uint32_t bones[2] = {g->solves[k]->start, g->solves[k]->middle};
        for (int j = 0; j < 2; ++j)
        {
            float* slot = maniPoseSlot(maniPoseLocals(pose), bones[j]);
            for (int i = 0; i < 4; ++i)
            {
                slot[(3 + i) * MANI_POSE_GROUP_BONES] = rotations[j][i][k];
            }
        }
    }
}

// Whether a solve's bones are in range and its numbers finite and in
// range, as maniTwoBoneValid checks them.
MANI_NODISCARD static bool Finite(maniVec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

MANI_NODISCARD static bool Fits(const maniTwoBoneSolve* s, uint32_t n)
{
    return s->start < n && s->middle < n && s->end < n && Finite(s->goal) && Finite(s->pole) &&
           Finite(s->hinge) && isfinite(s->twist) && s->soften >= 0.0f && s->soften <= 1.0f &&
           s->weight >= 0.0f && s->weight <= 1.0f;
}

// How many of the call's written bones (each chain's start and middle)
// have each bone index's residue mod 64: a walk compares a bone with the
// other chains only where one of them writes a bone of its residue.
#define RESIDUES 64u

// Whether no chain but j writes bone b.
MANI_NODISCARD static bool Unwritten(const maniTwoBoneSolve* solves, uint32_t count, uint32_t j,
                                     uint32_t b)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        if (i != j && (solves[i].start == b || solves[i].middle == b))
        {
            return false;
        }
    }
    return true;
}

// Chain j's end walked to the root once: the middle above the end and
// the start above the middle, as maniIkAbove finds them, and no other
// chain's start or middle on the way. residues counts the other chains'
// written bones only.
MANI_NODISCARD static bool Walks(const maniSkeleton* skeleton, const maniTwoBoneSolve* solves,
                                 uint32_t count, uint32_t j, const uint32_t residues[RESIDUES])
{
    const maniTwoBoneSolve* s = &solves[j];
    int found = 0;
    for (uint32_t b = s->end; b != MANI_NO_BONE; b = maniSkeletonParentInline(skeleton, b))
    {
        if (b != s->end)
        {
            found = found == 0 && b == s->middle ? 1 : found == 1 && b == s->start ? 2 : found;
        }
        if (residues[b % RESIDUES] != 0 && !Unwritten(solves, count, j, b))
        {
            return false;
        }
    }
    return found == 2;
}

// Whether every solve is one maniTwoBoneValid takes and no chain writes
// a bone on another's root path: the pose checked once, then each
// chain's end walked to the root once.
MANI_NODISCARD static bool Valid(const maniPose* pose, const maniSkeleton* skeleton,
                                 const maniTwoBoneSolve* solves, uint32_t count)
{
    if (!maniIkPoseUsable(pose, skeleton))
    {
        return false;
    }
    uint32_t residues[RESIDUES] = {0};
    for (uint32_t j = 0; j < count; ++j)
    {
        ++residues[solves[j].start % RESIDUES];
        ++residues[solves[j].middle % RESIDUES];
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        const maniTwoBoneSolve* s = &solves[j];
        --residues[s->start % RESIDUES];
        --residues[s->middle % RESIDUES];
        if (!Fits(s, skeleton->boneCount) || !Walks(skeleton, solves, count, j, residues))
        {
            return false;
        }
        ++residues[s->start % RESIDUES];
        ++residues[s->middle % RESIDUES];
    }
    return true;
}

static MANI_NOINLINE maniResult SolveTwoBonesWork(maniPose* pose, const maniSkeleton* skeleton,
                                                  const maniTwoBoneSolve* solves, uint32_t count,
                                                  bool* reachedOut)
{
    if (pose == NULL || !maniSkeletonValid(skeleton) || (solves == NULL && count > 0))
    {
        return mani_errorInvalid;
    }
    if (!Valid(pose, skeleton, solves, count))
    {
        return mani_errorInvalid;
    }
    // Only the depth is read before a frame is written.
    maniIkPathCache cache;
    cache.depth = 0;
    Group g;
    for (uint32_t first = 0; first < count; first += LANES)
    {
        g.count = count - first < LANES ? (int)(count - first) : LANES;
        for (int k = 0; k < g.count; ++k)
        {
            g.solves[k] = &solves[first + (uint32_t)k];
            const maniIkFrame* cached =
                maniIkPathCacheFind(&cache, maniSkeletonParentInline(skeleton, g.solves[k]->start));
            g.startParents[k] =
                cached != NULL
                    ? *cached
                    : maniIkParentModelShared(pose, skeleton, g.solves[k]->start, &cache);
        }
        bool served = Frames(pose, skeleton, &g);
        Turns(&g, served);
        Apply(pose, &g, served);
        for (int k = 0; reachedOut != NULL && k < g.count; ++k)
        {
            reachedOut[first + (uint32_t)k] = g.reached[k] && g.solves[k]->weight >= 1.0f;
        }
    }
    if (count > 0)
    {
        maniPoseMarkStale(pose);
    }
    return mani_success;
}

maniResult maniPose_SolveTwoBones(maniPose* pose, const maniSkeleton* skeleton,
                                  const maniTwoBoneSolve* solves, uint32_t count, bool* reachedOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SolveTwoBonesWork(pose, skeleton, solves, count, reachedOut);
    maniFloatEnvLeave(env);
    return result;
}
