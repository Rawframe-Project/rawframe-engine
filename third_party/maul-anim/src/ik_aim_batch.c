// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) Guillaume Blanc (ozz-animation)
//
// Aim solves of one pose, four at a time. A group's parent frames are
// composed on four lanes below the root path its solves share, each
// product the scalar's (a scaled frame leaves the group to the walk
// shared with the solve before it as far as their paths agree). A
// solve that aims one bone, without a cone, under frames without a
// scale (a head's look-at, an eye) takes its turn and
// its correction on four lanes, one solve per lane, every operation the
// scalar's in its order (src/ik_soa.h), so it gets the single solve's
// bits. The binary64 shortest arc and the twist are taken by the scalar
// code for each lane alone; a lane whose length the lanes cannot serve
// (a sum of squares out of range), a chain of bones, a cone and a scaled
// frame take the scalar solve (src/ik_aim.h). Solves are independent (no
// written bone lies on another solve's root path), so their order never
// matters and none sees another's corrections.
//
// Runs the steps of ik_aim.c, which are altered from ozz-animation's
// IKAimJob.
// Theirs: the forward line through an offset point, and the order of the
// turns.
// Ours: what ik_aim.c says is ours, and the four lanes.
// Their license is in LICENSES/MIT-ozz-animation.txt.

#include "fpenv.h"
#include "ik_aim.h"
#include "ik_frame.h"
#include "ik_lanes.h"
#include "ik_soa.h"
#include "pose_memory.h"
#include "simd.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LANES 4

// A group of up to four solves on four lanes, from their frames to their
// rotations. A solve the lanes do not serve takes the scalar solve; the
// lanes it and the lanes past count leave repeat a served lane and are
// dropped.
typedef struct Group
{
    int count;
    int first;
    const maniAimSolve* solves[LANES];
    maniIkFrame parents[LANES];
    bool scalar[LANES];
    float parentRotation[4][LANES];
    float parentOrigin[3][LANES];
    // The aiming bone's local as read, of scale 1.
    float localRotation[4][LANES];
    float localOrigin[3][LANES];
    float goal[3][LANES];
    float forward[3][LANES];
    float offset[3][LANES];
    float up[3][LANES];
    float pole[3][LANES];
    float weight[LANES];
    // Each lane's goal from the bone and the direction its forward takes
    // so its offset line meets the goal; then its model-space turn.
    float t[3][LANES];
    float from[3][LANES];
    float turn[4][LANES];
    float u[3][LANES];
    float aimed[LANES];
    float bad[LANES];
} Group;

MANI_NODISCARD static bool Set(const float* mask, int k)
{
    uint32_t bits;
    memcpy(&bits, &mask[k], sizeof bits);
    return bits != 0;
}

// Whether the lanes serve a solve: one bone, no cone, its parent's frame
// and its local without a scale.
MANI_NODISCARD static bool Served(const maniAimSolve* s, const maniIkFrame* parent,
                                  const maniIkFrame* local)
{
    return s->count == 1 && s->cone == 0.0f && !parent->scaled && !local->scaled;
}

// A group's solves read solve by solve into the lanes' inputs. The first
// served lane, or -1.
static int Gather(const maniPose* pose, Group* g)
{
    const float* locals = maniPoseLocalsRead(pose);
    int first = -1;
    for (int k = 0; k < g->count; ++k)
    {
        const maniAimSolve* s = g->solves[k];
        maniIkFrame local = maniIkLocalAt(locals, s->bones[0]);
        g->scalar[k] = !Served(s, &g->parents[k], &local);
        if (g->scalar[k])
        {
            continue;
        }
        first = first < 0 ? k : first;
        maniIkPutQuat(g->parentRotation, k, g->parents[k].rotation);
        maniIkPutVec(g->parentOrigin, k, g->parents[k].origin);
        maniIkPutQuat(g->localRotation, k, local.rotation);
        maniIkPutVec(g->localOrigin, k, local.origin);
        maniIkPutVec(g->goal, k, s->goal);
        maniIkPutVec(g->forward, k, s->forward);
        maniIkPutVec(g->offset, k, s->offset);
        maniIkPutVec(g->up, k, s->up);
        maniIkPutVec(g->pole, k, s->pole);
        g->weight[k] = s->weight;
    }
    return first;
}

static void CopyVec(float v[3][LANES], int to, int from)
{
    for (int c = 0; c < 3; ++c)
    {
        maniIkCopyLane(v[c], to, from);
    }
}

static void CopyQuat(float q[4][LANES], int to, int from)
{
    for (int c = 0; c < 4; ++c)
    {
        maniIkCopyLane(q[c], to, from);
    }
}

// The lanes no served solve fills repeat the first served lane.
static void Pad(Group* g)
{
    int first = g->first;
    for (int k = 0; k < LANES; ++k)
    {
        if (k < g->count && !g->scalar[k])
        {
            continue;
        }
        CopyQuat(g->parentRotation, k, first);
        CopyVec(g->parentOrigin, k, first);
        CopyQuat(g->localRotation, k, first);
        CopyVec(g->localOrigin, k, first);
        CopyVec(g->goal, k, first);
        CopyVec(g->forward, k, first);
        CopyVec(g->offset, k, first);
        CopyVec(g->up, k, first);
        CopyVec(g->pole, k, first);
        maniIkCopyLane(g->weight, k, first);
    }
}

// The aiming bone's frame (its parent's then its local, then
// maniIkBelow's identity from the bone to itself), its forward, offset
// and up carried by its rotation (ik_aim.c's Carry), the goal from it,
// and where the forward's line through the offset meets the goal's
// sphere (ik_aim.c's Aimed), the pair rescaled lane by lane where
// maniIkRescale would change it. The carried up, into up.
static maniIkV4 Aim(Group* g, manif4* bad)
{
    maniIkQ4 pr = maniIkLoadQuat(g->parentRotation);
    maniIkQ4 fr = maniIkQ4Mul(pr, maniIkLoadQuat(g->localRotation));
    maniIkV4 fo = maniIkV4Add(maniIkLoadVec(g->parentOrigin),
                              maniIkQ4Rotate(pr, maniIkLoadVec(g->localOrigin)));
    maniIkV4 none = maniIkV4Set(0.0f, 0.0f, 0.0f);
    maniIkQ4 ar = maniIkQ4Mul(fr, maniIkQ4Identity());
    maniIkV4 ao = maniIkV4Add(fo, maniIkQ4Rotate(fr, none));
    maniIkQ4 q = maniIkQ4Normalize(ar, bad);
    maniIkV4 forward = maniIkQ4Rotate(q, maniIkLoadVec(g->forward));
    maniIkV4 offset = maniIkQ4Rotate(q, maniIkLoadVec(g->offset));
    maniIkV4 up = maniIkQ4Rotate(q, maniIkLoadVec(g->up));
    maniIkV4 t = maniIkV4Sub(maniIkLoadVec(g->goal), ao);
    maniIkStoreVec(g->t, t);
    float ordinary[LANES];
    maniF4Store(ordinary, maniIkOrdinary(t, offset));
    float scaled[2][3][LANES];
    maniIkStoreVec(scaled[0], t);
    maniIkStoreVec(scaled[1], offset);
    for (int k = 0; k < g->count; ++k)
    {
        if (g->scalar[k] || Set(ordinary, k))
        {
            continue;
        }
        maniVec3 v[3] = {maniIkVecAt(scaled[0], k), maniIkVecAt(scaled[1], k), {0.0f, 0.0f, 0.0f}};
        maniIkRescale(v);
        maniIkPutVec(scaled[0], k, v[0]);
        maniIkPutVec(scaled[1], k, v[1]);
    }
    maniIkV4 st = maniIkLoadVec(scaled[0]);
    maniIkV4 so = maniIkLoadVec(scaled[1]);
    manif4 ao2 = maniIkV4Dot(forward, so);
    manif4 ac2 = maniF4Sub(maniIkV4Dot(so, so), maniF4Mul(ao2, ao2));
    manif4 r2 = maniIkV4Dot(st, st);
    manif4 aimed = maniF4And(maniF4GT(r2, maniF4Zero()), maniIkNot(maniF4GT(ac2, r2)));
    maniF4Store(g->aimed, aimed);
    manif4 reach = maniF4Sub(maniF4Sqrt(maniF4Sub(r2, ac2)), ao2);
    maniIkStoreVec(g->from, maniIkV4Add(so, maniIkV4Scale(forward, reach)));
    return up;
}

// ik_aim.c's Turn for the served lanes: the binary64 shortest arc and
// the twist lane by lane, the plane on four lanes; the identity where
// the goal cannot be aimed at.
static void Turns(Group* g, manif4* bad)
{
    maniIkV4 up = Aim(g, bad);
    for (int k = 0; k < LANES; ++k)
    {
        bool taken = k < g->count && !g->scalar[k] && Set(g->aimed, k);
        maniQuat arc = taken ? maniQuatBetween(maniIkVecAt(g->from, k), maniIkVecAt(g->t, k))
                             : maniQuatIdentity();
        maniIkPutQuat(g->turn, k, arc);
    }
    manif4 aimed = maniF4Load(g->aimed);
    maniIkV4 t = maniIkLoadVec(g->t);
    manif4 length;
    *bad = maniIkGain(*bad, aimed, maniIkLengthBad(t, &length));
    maniIkV4 u = maniIkV4Scale(t, maniF4Div(maniF4Set1(1.0f), length));
    maniIkQ4 turn = maniIkLoadQuat(g->turn);
    maniIkV4 n = maniIkV4Cross(u, maniIkQ4Rotate(turn, up));
    maniIkQ4 plane = maniIkQ4Plane(u, n, maniIkLoadVec(g->pole), aimed, bad);
    maniIkStoreQuat(g->turn, maniIkQ4Select(aimed, maniIkQ4Mul(plane, turn), maniIkQ4Identity()));
    maniIkStoreVec(g->u, u);
    for (int k = 0; k < g->count; ++k)
    {
        const maniAimSolve* s = g->solves[k];
        if (!g->scalar[k] && Set(g->aimed, k) && s->twist != 0.0f)
        {
            maniQuat q = maniQuatFromAxisAngle(maniIkVecAt(g->u, k), s->twist);
            maniIkPutQuat(g->turn, k, maniIkQuatMul(q, maniIkQuatAt(g->turn, k)));
        }
    }
}

// maniIkWeighted at weight 1, maniIkInParent under a parent without a
// scale (its rotation made unit, never mirrored), maniIkCorrect's
// product and normalize; below weight 1 the correction weighted first.
static maniIkQ4 Rotations(const Group* g, manif4* bad)
{
    maniIkQ4 turn = maniIkLoadQuat(g->turn);
    manif4 zero = maniF4Zero();
    turn = maniIkQ4Select(maniF4LT(turn.w, zero), maniIkQ4Neg(turn), turn);
    maniIkQ4 p = maniIkQ4Normalize(maniIkLoadQuat(g->parentRotation), bad);
    maniIkQ4 conjugate = {maniF4Neg(p.x), maniF4Neg(p.y), maniF4Neg(p.z), p.w};
    maniIkQ4 c = maniIkQ4Mul(maniIkQ4Mul(conjugate, turn), p);
    manif4 weight = maniF4Load(g->weight);
    manif4 whole = maniIkGE(weight, maniF4Set1(1.0f));
    maniIkQ4 flipped = maniIkQ4Select(maniF4LT(c.w, zero), maniIkQ4Neg(c), c);
    manif4 site = zero;
    maniIkQ4 blended = maniIkQ4NlerpFromIdentity(flipped, weight, &site);
    *bad = maniIkGain(*bad, maniIkNot(whole), site);
    c = maniIkQ4Select(whole, c, blended);
    return maniIkQ4Normalize(maniIkQ4Mul(c, maniIkLoadQuat(g->localRotation)), bad);
}

// A group's solves: the served lanes' rotations written into their
// slots, every other solve by the scalar solve under its parent's frame.
// The flags for reachedOut, when given.
static void Solve(maniPose* pose, const maniSkeleton* skeleton, Group* g, bool* reached)
{
    float rotations[4][LANES];
    if (g->first >= 0)
    {
        Pad(g);
        manif4 bad = maniF4Zero();
        Turns(g, &bad);
        maniIkStoreQuat(rotations, Rotations(g, &bad));
        maniF4Store(g->bad, bad);
    }
    for (int k = 0; k < g->count; ++k)
    {
        const maniAimSolve* s = g->solves[k];
        bool aimed = false;
        if (g->scalar[k] || Set(g->bad, k))
        {
            maniAimSolveUnder(pose, skeleton, s, &g->parents[k], &aimed);
        }
        else
        {
            // Only the rotation changes: its four floats into the slot, the
            // model marked stale once for the call.
            float* slot = maniPoseSlot(maniPoseLocals(pose), s->bones[0]);
            for (int i = 0; i < 4; ++i)
            {
                slot[(3 + i) * MANI_POSE_GROUP_BONES] = rotations[i][k];
            }
            aimed = Set(g->aimed, k) && s->weight >= 1.0f;
        }
        if (reached != NULL)
        {
            reached[k] = aimed;
        }
    }
}

// How many of the call's written bones have each bone index's residue
// mod 64: a walk compares a bone with the other solves only where one of
// them writes a bone of its residue.
#define RESIDUES 64u

static void Count(uint32_t residues[RESIDUES], const maniAimSolve* s, uint32_t step)
{
    for (uint32_t k = 0; k < s->count; ++k)
    {
        residues[s->bones[k] % RESIDUES] += step;
    }
}

// Whether no solve but j writes bone b.
MANI_NODISCARD static bool Unwritten(const maniAimSolve* solves, uint32_t count, uint32_t j,
                                     uint32_t b)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        for (uint32_t k = 0; i != j && k < solves[i].count; ++k)
        {
            if (solves[i].bones[k] == b)
            {
                return false;
            }
        }
    }
    return true;
}

// Whether solve j's aiming bone walked to the root meets no bone another
// solve writes. residues counts the other solves' written bones only.
MANI_NODISCARD static bool Walks(const maniSkeleton* skeleton, const maniAimSolve* solves,
                                 uint32_t count, uint32_t j, const uint32_t residues[RESIDUES])
{
    const maniAimSolve* s = &solves[j];
    for (uint32_t b = s->bones[s->count - 1]; b != MANI_NO_BONE;
         b = maniSkeletonParentInline(skeleton, b))
    {
        if (residues[b % RESIDUES] != 0 && !Unwritten(solves, count, j, b))
        {
            return false;
        }
    }
    return true;
}

// The first refused solve's status, as maniPose_SolveAim gives it, then
// mani_errorInvalid when a solve writes a bone on another's root path.
MANI_NODISCARD static maniResult Valid(const maniSkeleton* skeleton, const maniAimSolve* solves,
                                       uint32_t count)
{
    for (uint32_t j = 0; j < count; ++j)
    {
        maniResult checked = maniAimCheck(skeleton, &solves[j]);
        if (checked != mani_success)
        {
            return checked;
        }
    }
    uint32_t residues[RESIDUES] = {0};
    for (uint32_t j = 0; j < count; ++j)
    {
        Count(residues, &solves[j], 1u);
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        Count(residues, &solves[j], UINT32_MAX);
        bool walks = Walks(skeleton, solves, count, j, residues);
        Count(residues, &solves[j], 1u);
        if (!walks)
        {
            return mani_errorInvalid;
        }
    }
    return mani_success;
}

// The path from the root to bone's parent, bottom first, into up; its
// depth, or 0 for a root or a path deeper than MANI_IK_PATH_DEPTH.
static uint32_t PathUp(const maniSkeleton* skeleton, uint32_t bone, uint32_t* up)
{
    uint32_t depth = 0;
    for (uint32_t b = maniSkeletonParentInline(skeleton, bone); b != MANI_NO_BONE;
         b = maniSkeletonParentInline(skeleton, b))
    {
        if (depth == MANI_IK_PATH_DEPTH)
        {
            return 0;
        }
        up[depth++] = b;
    }
    return depth;
}

// A group's paths: lane k's ith bone from the root is
// up[k][depth[k] - 1 - i]; shared bones from the root are every lane's.
typedef struct Paths
{
    uint32_t up[LANES][MANI_IK_PATH_DEPTH];
    uint32_t depth[LANES];
    uint32_t shared;
    uint32_t deepest;
} Paths;

static uint32_t PathBone(const Paths* p, int k, uint32_t i)
{
    return p->up[k][p->depth[k] - 1 - i];
}

// Each lane's path read; false when one is a root's or too deep.
MANI_NODISCARD static bool ReadPaths(const maniSkeleton* skeleton, const Group* g, Paths* p)
{
    p->deepest = 0;
    p->shared = MANI_IK_PATH_DEPTH;
    for (int k = 0; k < g->count; ++k)
    {
        p->depth[k] = PathUp(skeleton, g->solves[k]->bones[0], p->up[k]);
        if (p->depth[k] == 0)
        {
            return false;
        }
        p->deepest = p->depth[k] > p->deepest ? p->depth[k] : p->deepest;
        uint32_t i = 0;
        while (i < p->shared && i < p->depth[k] && PathBone(p, k, i) == PathBone(p, 0, i))
        {
            ++i;
        }
        p->shared = i;
    }
    return true;
}

// The lanes' frames after i path bones, put as their parents' for the
// lanes whose paths end there.
static void EndPaths(Group* g, const Paths* p, uint32_t i, maniIkQ4 q, maniIkV4 o)
{
    float rotation[4][LANES];
    float origin[3][LANES];
    bool stored = false;
    for (int k = 0; k < g->count; ++k)
    {
        if (p->depth[k] != i)
        {
            continue;
        }
        if (!stored)
        {
            maniIkStoreQuat(rotation, q);
            maniIkStoreVec(origin, o);
            stored = true;
        }
        g->parents[k] =
            (maniIkFrame){.rotation = maniIkQuatAt(rotation, k), .origin = maniIkVecAt(origin, k)};
    }
}

// Lane k's local at the ith bone of its path into the lanes' inputs, the
// identity past its path's end; false when it has a scale.
MANI_NODISCARD static bool PutPathLocal(const float* locals, const Group* g, const Paths* p, int k,
                                        uint32_t i, float rotation[4][LANES],
                                        float origin[3][LANES])
{
    maniIkFrame local = {.rotation = {0.0f, 0.0f, 0.0f, 1.0f}};
    if (k < g->count && i < p->depth[k])
    {
        local = maniIkLocalAt(locals, PathBone(p, k, i));
    }
    maniIkPutQuat(rotation, k, local.rotation);
    maniIkPutVec(origin, k, local.origin);
    return !local.scaled;
}

// The lanes' parent frames: the paths' shared top composed once, then
// every lane's path below it at once, each product maniIkMul's of
// unscaled frames in its order, so each frame has the bits
// maniIkParentModelShared gives it. False, the frames unset, when a
// frame has a scale.
MANI_NODISCARD static bool LaneParents(const float* locals, Group* g, const Paths* p)
{
    float rotation[4][LANES];
    float origin[3][LANES];
    uint32_t i = p->shared > 0 ? p->shared : 1;
    bool unscaled = true;
    if (p->shared > 0)
    {
        maniIkFrame top = maniIkLocalAt(locals, PathBone(p, 0, 0));
        for (uint32_t j = 1; j < p->shared; ++j)
        {
            maniIkFrame local = maniIkLocalAt(locals, PathBone(p, 0, j));
            top = maniIkMul(&top, &local);
        }
        unscaled = !top.scaled;
        for (int k = 0; k < LANES; ++k)
        {
            maniIkPutQuat(rotation, k, top.rotation);
            maniIkPutVec(origin, k, top.origin);
        }
    }
    else
    {
        // Paths from different roots each start at their own.
        for (int k = 0; k < LANES; ++k)
        {
            unscaled = PutPathLocal(locals, g, p, k, 0, rotation, origin) && unscaled;
        }
    }
    maniIkQ4 q = maniIkLoadQuat(rotation);
    maniIkV4 o = maniIkLoadVec(origin);
    for (; unscaled; ++i)
    {
        EndPaths(g, p, i, q, o);
        if (i == p->deepest)
        {
            return true;
        }
        for (int k = 0; k < LANES; ++k)
        {
            unscaled = PutPathLocal(locals, g, p, k, i, rotation, origin) && unscaled;
        }
        // maniIkMul: the origin under the frame so far, then the turn.
        o = maniIkV4Add(o, maniIkQ4Rotate(q, maniIkLoadVec(origin)));
        q = maniIkQ4Mul(q, maniIkLoadQuat(rotation));
    }
    return false;
}

// A group's parent frames: on the lanes when two or more solves have
// paths without a scale, else walked solve by solve, sharing the cache.
static void Parents(const maniPose* pose, const maniSkeleton* skeleton, Group* g,
                    maniIkPathCache* cache)
{
    Paths paths;
    if (g->count > 1 && ReadPaths(skeleton, g, &paths) &&
        LaneParents(maniPoseLocalsRead(pose), g, &paths))
    {
        return;
    }
    for (int k = 0; k < g->count; ++k)
    {
        uint32_t bone = g->solves[k]->bones[0];
        const maniIkFrame* cached =
            maniIkPathCacheFind(cache, maniSkeletonParentInline(skeleton, bone));
        g->parents[k] =
            cached != NULL ? *cached : maniIkParentModelShared(pose, skeleton, bone, cache);
    }
}

static MANI_NOINLINE maniResult SolveAimsWork(maniPose* pose, const maniSkeleton* skeleton,
                                              const maniAimSolve* solves, uint32_t count,
                                              bool* reachedOut)
{
    if (pose == NULL || !maniSkeletonValid(skeleton) || (solves == NULL && count > 0) ||
        !maniIkPoseUsable(pose, skeleton))
    {
        return mani_errorInvalid;
    }
    maniResult valid = Valid(skeleton, solves, count);
    if (valid != mani_success)
    {
        return valid;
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
        }
        Parents(pose, skeleton, &g, &cache);
        g.first = Gather(pose, &g);
        Solve(pose, skeleton, &g, reachedOut != NULL ? &reachedOut[first] : NULL);
    }
    if (count > 0)
    {
        maniPoseMarkStale(pose);
    }
    return mani_success;
}

maniResult maniPose_SolveAims(maniPose* pose, const maniSkeleton* skeleton,
                              const maniAimSolve* solves, uint32_t count, bool* reachedOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SolveAimsWork(pose, skeleton, solves, count, reachedOut);
    maniFloatEnvLeave(env);
    return result;
}
