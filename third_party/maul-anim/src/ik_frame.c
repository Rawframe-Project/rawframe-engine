// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the IK solvers share. A model-space turn T of a bone
// whose parent's model rotation is P becomes the local correction P* T P
// (mirrored under a mirrored parent); half angles come from whichever of
// the cosine and sine keeps its digits; the pole's plane blends to a
// chain's own as the pole nears the aim line, so it never flips.

#include "ik_frame.h"

#include "decompose.h"
#include "ik_lanes.h"
#include "pose_memory.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Below this sine of the pole's angle to the aim line the pole's plane
// blends toward the chain's own.
#define POLE_SINE 0.05f

static const maniIkFrame kIdentity = {.rotation = {0.0f, 0.0f, 0.0f, 1.0f}};

bool maniIkFiniteVec(maniVec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

bool maniIkPoseUsable(const maniPose* pose, const maniSkeleton* skeleton)
{
    return maniPoseFits(pose, skeleton) && !maniPose_IsDifference(pose);
}

maniIkFrame maniIkLocal(const maniPose* pose, uint32_t bone)
{
    maniTransform t = maniPose_GetLocal(pose, bone);
    if (t.scale.x == 1.0f && t.scale.y == 1.0f && t.scale.z == 1.0f)
    {
        return (maniIkFrame){.rotation = t.rotation, .origin = t.translation};
    }
    return (maniIkFrame){.affine = maniAffineFromTrs(t.translation, t.rotation, t.scale),
                         .scaled = true};
}

static maniAffine Affine(const maniIkFrame* f)
{
    return f->scaled ? f->affine
                     : maniAffineFromTrs(f->origin, f->rotation, maniVec3Make(1.0f, 1.0f, 1.0f));
}

maniIkFrame maniIkMul(const maniIkFrame* a, const maniIkFrame* b)
{
    if (!a->scaled && !b->scaled)
    {
        // maniQuatMul and maniVec3Add of maniQuatRotate, four lanes at once.
        manif4 q = maniIkLanesQuat(a->rotation);
        manif4 origin =
            maniF4Add(maniIkLanesVec(a->origin), maniIkLanesRotate(q, maniIkLanesVec(b->origin)));
        return (maniIkFrame){
            .rotation = maniIkLanesToQuat(maniIkLanesQuatMul(q, maniIkLanesQuat(b->rotation))),
            .origin = maniIkLanesToVec(origin)};
    }
    maniAffine x = Affine(a);
    maniAffine y = Affine(b);
    return (maniIkFrame){.affine = maniAffineMul(&x, &y), .scaled = true};
}

// A bone's frame in its ancestor top's frame (the model's for
// MANI_NO_BONE): the locals below top composed.
maniIkFrame maniIkBelow(const maniPose* pose, const maniSkeleton* skeleton, uint32_t top,
                        uint32_t bone)
{
    if (bone == top)
    {
        return kIdentity;
    }
    maniIkFrame m = maniIkLocal(pose, bone);
    for (uint32_t b = maniSkeletonParentOf(skeleton, bone); b != top;
         b = maniSkeletonParentOf(skeleton, b))
    {
        maniIkFrame local = maniIkLocal(pose, b);
        m = maniIkMul(&local, &m);
    }
    return m;
}

bool maniIkAbove(const maniSkeleton* skeleton, uint32_t ancestor, uint32_t bone)
{
    for (uint32_t b = maniSkeletonParentOf(skeleton, bone); b != MANI_NO_BONE;
         b = maniSkeletonParentOf(skeleton, b))
    {
        if (b == ancestor)
        {
            return true;
        }
    }
    return false;
}

maniVec3 maniIkOrigin(const maniIkFrame* f)
{
    return f->scaled ? maniVec3Make(f->affine.m[9], f->affine.m[10], f->affine.m[11]) : f->origin;
}

maniQuat maniIkRotation(const maniIkFrame* f)
{
    if (!f->scaled)
    {
        return maniIkQuatNormalize(f->rotation);
    }
    maniVec3 t;
    maniQuat q;
    maniDecomposeRigid(&f->affine, &t, &q);
    return q;
}

// Whether a frame mirrors: never without scales. The determinant is a
// product of three scales, so it is taken in binary64, where no finite
// frame's overflows or underflows to a zero that hides its sign.
MANI_NODISCARD static bool Mirrored(const maniIkFrame* f)
{
    if (!f->scaled)
    {
        return false;
    }
    double a[9];
    for (int i = 0; i < 9; ++i)
    {
        a[i] = (double)f->affine.m[i];
    }
    double det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[3] * (a[1] * a[8] - a[2] * a[7]) +
                 a[6] * (a[1] * a[5] - a[2] * a[4]);
    return det < 0.0;
}

// A model-space turn as a correction of a bone's local rotation under a
// parent frame: P* q P, mirrored through x under a mirrored parent (the
// mirror the decomposition gives).
maniQuat maniIkInParent(maniQuat q, const maniIkFrame* parent)
{
    manif4 p = maniIkLanesQuat(maniIkRotation(parent));
    manif4 conjugate = maniF4FlipSigns(p, maniF4Set(-0.0f, -0.0f, -0.0f, 0.0f));
    maniQuat r =
        maniIkLanesToQuat(maniIkLanesQuatMul(maniIkLanesQuatMul(conjugate, maniIkLanesQuat(q)), p));
    return Mirrored(parent) ? (maniQuat){r.x, -r.y, -r.z, r.w} : r;
}

maniQuat maniIkFromParent(maniQuat c, const maniIkFrame* parent)
{
    maniQuat p = maniIkRotation(parent);
    c = Mirrored(parent) ? (maniQuat){c.x, -c.y, -c.z, c.w} : c;
    return maniIkQuatMul(maniIkQuatMul(p, c), maniQuatConjugate(p));
}

// The turn by the angle whose cosine and sine are c and s (any common
// scale) about unit axis u: the half angle's sine from the sine where
// the cosine is positive, from the cosine elsewhere, so neither small nor
// near-half turns lose digits.
maniQuat maniIkHalf(maniVec3 u, float c, float s)
{
    float l = sqrtf(c * c + s * s);
    if (!(l > 0.0f))
    {
        return maniQuatIdentity();
    }
    c /= l;
    s /= l;
    float w = 0.0f;
    float x = 0.0f;
    if (c >= 0.0f)
    {
        w = sqrtf(0.5f * (1.0f + c));
        x = s / (2.0f * w);
    }
    else
    {
        x = sqrtf(0.5f * (1.0f - c));
        x = s < 0.0f ? -x : x;
        w = s / (2.0f * x);
    }
    maniVec3 axis = maniVec3Scale(u, x);
    return (maniQuat){axis.x, axis.y, axis.z, w};
}

// The turn about unit axis u taking a onto b, both perpendicular to u.
maniQuat maniIkAbout(maniVec3 u, maniVec3 a, maniVec3 b)
{
    return maniIkHalf(u, maniVec3Dot(a, b), maniVec3Dot(maniVec3Cross(a, b), u));
}

// The turn about the goal line u taking the chain's plane normal n to
// the pole's plane, blended to none as the pole nears the line.
maniQuat maniIkPlane(maniVec3 u, maniVec3 n, maniVec3 pole)
{
    maniVec3 zero = maniVec3Make(0.0f, 0.0f, 0.0f);
    float poleLength = maniIkLength(pole);
    n = maniVec3Sub(n, maniVec3Scale(u, maniVec3Dot(n, u)));
    if (!(poleLength > 0.0f) || !maniIkNonzero(n))
    {
        return maniQuatIdentity();
    }
    maniVec3 p = maniVec3Sub(pole, maniVec3Scale(u, maniVec3Dot(pole, u)));
    float sine = maniIkLength(p) / poleLength;
    if (!(sine > 0.0f))
    {
        return maniQuatIdentity();
    }
    maniVec3 wanted = maniIkNormalize(maniVec3Cross(u, p), zero);
    maniQuat full = maniIkAbout(u, maniIkNormalize(n, zero), wanted);
    float w = sine >= POLE_SINE ? 1.0f : sine / POLE_SINE;
    return w >= 1.0f ? full : maniIkNlerp(maniQuatIdentity(), full, w);
}

// A correction weighted from the identity, w kept at least 0.
maniQuat maniIkWeighted(maniQuat q, float weight)
{
    q = q.w < 0.0f ? (maniQuat){-q.x, -q.y, -q.z, -q.w} : q;
    return weight >= 1.0f ? q : maniIkNlerp(maniQuatIdentity(), q, weight);
}

void maniIkCorrect(maniPose* pose, uint32_t bone, maniQuat correction)
{
    maniTransform t = maniPose_GetLocal(pose, bone);
    t.rotation = maniIkQuatNormalize(maniIkLanesToQuat(
        maniIkLanesQuatMul(maniIkLanesQuat(correction), maniIkLanesQuat(t.rotation))));
    maniPose_SetLocal(pose, bone, t);
}

// The root path's model frames root first, each its parent's then its
// local, as a pose's model pass composes them, so frames shared by
// several chains are the same however far each goes. A path deeper than
// MANI_IK_PATH_DEPTH bones composes the part above its lowest ones as
// maniIkBelow does.
maniIkFrame maniIkParentModel(const maniPose* pose, const maniSkeleton* skeleton, uint32_t bone)
{
    uint32_t path[MANI_IK_PATH_DEPTH];
    uint32_t depth = 0;
    uint32_t b = maniSkeletonParentOf(skeleton, bone);
    while (b != MANI_NO_BONE && depth < MANI_IK_PATH_DEPTH)
    {
        path[depth++] = b;
        b = maniSkeletonParentOf(skeleton, b);
    }
    if (depth == 0)
    {
        return kIdentity;
    }
    maniIkFrame m = b != MANI_NO_BONE ? maniIkBelow(pose, skeleton, MANI_NO_BONE, b)
                                      : maniIkLocal(pose, path[--depth]);
    while (depth > 0)
    {
        maniIkFrame local = maniIkLocal(pose, path[--depth]);
        m = maniIkMul(&m, &local);
    }
    return m;
}

// 2^-e and 2^e as two factors each, every one within binary32's range,
// for e the exponent of a vector's largest component.
typedef struct Scales
{
    float down[2];
    float up[2];
} Scales;

static Scales ScalesFor(float largest)
{
    int e = maniIkExponent(largest);
    return (Scales){{maniIkPower(-e / 2), maniIkPower(-e - -e / 2)},
                    {maniIkPower(e / 2), maniIkPower(e - e / 2)}};
}

static maniVec3 ScaledVec(maniVec3 v, const float k[2])
{
    return maniVec3Scale(maniVec3Scale(v, k[0]), k[1]);
}

float maniIkLengthScaled(maniVec3 v)
{
    float largest = maniIkLargest(v);
    if (!(largest > 0.0f) || !maniIkFiniteVec(v))
    {
        return maniVec3Length(v);
    }
    Scales k = ScalesFor(largest);
    maniVec3 u = ScaledVec(v, k.down);
    return sqrtf(u.x * u.x + u.y * u.y + u.z * u.z) * k.up[0] * k.up[1];
}

maniVec3 maniIkNormalizeScaled(maniVec3 v, maniVec3 fallback)
{
    float largest = maniIkLargest(v);
    if (!(largest > 0.0f) || !maniIkFiniteVec(v))
    {
        return maniVec3Normalize(v, fallback);
    }
    Scales k = ScalesFor(largest);
    maniVec3 u = ScaledVec(v, k.down);
    float l = sqrtf(u.x * u.x + u.y * u.y + u.z * u.z);
    return maniVec3Make(u.x / l, u.y / l, u.z / l);
}

maniQuat maniIkQuatNormalizeScaled(maniQuat q)
{
    maniVec3 axis = maniVec3Make(q.x, q.y, q.z);
    float largest = maniIkLargest(axis);
    float w = fabsf(q.w);
    largest = w > largest ? w : largest;
    if (!(largest > 0.0f) || !maniIkFiniteVec(axis) || !isfinite(q.w))
    {
        return maniQuatNormalize(q);
    }
    Scales k = ScalesFor(largest);
    maniQuat u = {q.x * k.down[0] * k.down[1], q.y * k.down[0] * k.down[1],
                  q.z * k.down[0] * k.down[1], q.w * k.down[0] * k.down[1]};
    float l = sqrtf(u.x * u.x + u.y * u.y + u.z * u.z + u.w * u.w);
    return (maniQuat){u.x / l, u.y / l, u.z / l, u.w / l};
}

maniIkFrame maniIkParentModelShared(const maniPose* pose, const maniSkeleton* skeleton,
                                    uint32_t bone, maniIkPathCache* cache)
{
    // A bone's path to the root is the only one: a parent the cache holds
    // has its frame there, the path's prefix.
    uint32_t parent = maniSkeletonParentInline(skeleton, bone);
    const maniIkFrame* cached = maniIkPathCacheFind(cache, parent);
    if (cached != NULL)
    {
        return *cached;
    }
    uint32_t path[MANI_IK_PATH_DEPTH];
    uint32_t depth = 0;
    uint32_t b = parent;
    while (b != MANI_NO_BONE && depth < MANI_IK_PATH_DEPTH)
    {
        path[depth++] = b;
        b = maniSkeletonParentInline(skeleton, b);
    }
    if (depth == 0)
    {
        return kIdentity;
    }
    if (b != MANI_NO_BONE)
    {
        return maniIkParentModel(pose, skeleton, bone);
    }
    // From the root down, path[depth - 1 - i] is the path's ith bone.
    uint32_t shared = 0;
    while (shared < depth && shared < cache->depth &&
           cache->bones[shared] == path[depth - 1 - shared])
    {
        ++shared;
    }
    const float* locals = maniPoseLocalsRead(pose);
    uint32_t i = shared;
    maniIkFrame m;
    if (shared == 0)
    {
        m = maniIkLocalAt(locals, path[depth - 1]);
        cache->bones[0] = path[depth - 1];
        cache->frames[0] = m;
        i = 1;
    }
    else
    {
        m = cache->frames[shared - 1];
    }
    for (; i < depth; ++i)
    {
        maniIkFrame local = maniIkLocalAt(locals, path[depth - 1 - i]);
        m = maniIkMul(&m, &local);
        cache->bones[i] = path[depth - 1 - i];
        cache->frames[i] = m;
    }
    cache->depth = depth;
    return m;
}

bool maniIkNonzero(maniVec3 v)
{
    return maniIkLength(v) > 0.0f;
}

static float Larger(float a, float b)
{
    return a > b ? a : b;
}

void maniIkRescale(maniVec3 v[3])
{
    float largest = Larger(maniIkLargest(v[0]), maniIkLargest(v[1]));
    if (!(largest > 0x1p24f || (largest > 0.0f && largest < 0x1p-24f)))
    {
        return;
    }
    int e = maniIkExponent(largest);
    int g = maniIkExponent(maniIkLargest(v[2]));
    e = e < 0 && e < g - 127 ? g - 127 : e;
    float first = maniIkPower(-e / 2);
    float second = maniIkPower(-e - -e / 2);
    for (int k = 0; k < 3; ++k)
    {
        v[k] = maniVec3Scale(maniVec3Scale(v[k], first), second);
    }
}
