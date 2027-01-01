// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Bone modifiers: a copy of a bone's channels onto another, in local or
// model space; a bone's twist spread over others; a bone's rotation and
// translation held within limits. Every modifier is checked before any
// runs; each then writes the locals it changes, weighted on the locals
// it found.

#include "modify.h"

#include "fpenv.h"
#include "ik_frame.h"
#include "ik_limit.h"
#include "scalar.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/modify.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define ALL_CHANNELS (MANI_COPY_ROTATION | MANI_COPY_TRANSLATION | MANI_COPY_SCALE)

MANI_NODISCARD static bool Finite(maniVec3 v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

// Of length 1 within a thousandth.
MANI_NODISCARD static bool UnitVec(maniVec3 v)
{
    return Finite(v) && fabsf(maniVec3Length(v) - 1.0f) <= 1e-3f;
}

MANI_NODISCARD static bool UnitQuat(maniQuat q)
{
    float l = sqrtf(maniQuatDot(q, q));
    return isfinite(l) && fabsf(l - 1.0f) <= 1e-3f;
}

static maniResult CheckCopy(uint32_t n, const maniCopyModifier* c)
{
    uint32_t allowed = c->model ? MANI_COPY_ROTATION | MANI_COPY_TRANSLATION : ALL_CHANNELS;
    bool valid = c->source < n && c->target < n && c->source != c->target && c->channels != 0 &&
                 (c->channels & ~allowed) == 0 && Finite(c->offset.translation) &&
                 Finite(c->offset.scale) && UnitQuat(c->offset.rotation);
    return valid ? mani_success : mani_errorInvalid;
}

static maniResult CheckTwist(uint32_t n, const maniTwistModifier* t)
{
    if (t->count > MANI_MAX_TWIST_BONES)
    {
        return mani_errorLimit;
    }
    if (t->source >= n || t->count == 0 || t->bones == NULL || t->shares == NULL ||
        !UnitVec(t->axis))
    {
        return mani_errorInvalid;
    }
    for (uint32_t k = 0; k < t->count; ++k)
    {
        if (t->bones[k] >= n || !(t->shares[k] >= -1.0f) || !(t->shares[k] <= 1.0f))
        {
            return mani_errorInvalid;
        }
    }
    return mani_success;
}

static maniResult CheckLimit(uint32_t n, const maniLimitModifier* l)
{
    if (l->bone >= n || !Finite(l->axis))
    {
        return mani_errorInvalid;
    }
    bool none = l->axis.x == 0.0f && l->axis.y == 0.0f && l->axis.z == 0.0f;
    // A hinge along the bone's own axis is no hinge.
    bool parallel = l->rotation.kind == maniJointLimitHinge && !none &&
                    !(maniVec3Length(maniVec3Cross(l->rotation.axis, l->axis)) >= 1e-3f);
    bool box = !l->box || (Finite(l->low) && Finite(l->high) && l->low.x <= l->high.x &&
                           l->low.y <= l->high.y && l->low.z <= l->high.z);
    bool valid = (none || UnitVec(l->axis)) && maniIkLimitValid(&l->rotation) && !parallel && box;
    return valid ? mani_success : mani_errorInvalid;
}

maniResult maniModifiersCheck(uint32_t boneCount, const maniModifier* modifiers, uint32_t count,
                              uint32_t* wrongOut)
{
    for (uint32_t k = 0; k < count; ++k)
    {
        const maniModifier* m = &modifiers[k];
        maniResult r = !(m->weight >= 0.0f) || !(m->weight <= 1.0f) ? mani_errorInvalid
                       : m->kind == maniModifierCopy                ? CheckCopy(boneCount, &m->copy)
                       : m->kind == maniModifierTwist ? CheckTwist(boneCount, &m->twist)
                       : m->kind == maniModifierLimit ? CheckLimit(boneCount, &m->limit)
                                                      : mani_errorInvalid;
        if (r != mani_success)
        {
            *wrongOut = k;
            return r;
        }
    }
    return mani_success;
}

static maniResult Check(const maniPose* pose, const maniSkeleton* skeleton,
                        const maniModifier* modifiers, uint32_t count)
{
    if (pose == NULL || !maniSkeletonValid(skeleton) || (modifiers == NULL && count > 0) ||
        !maniIkPoseUsable(pose, skeleton))
    {
        return mani_errorInvalid;
    }
    uint32_t wrong = 0;
    return maniModifiersCheck(skeleton->boneCount, modifiers, count, &wrong);
}

static maniVec3 Lerp(maniVec3 a, maniVec3 b, float t)
{
    return maniVec3Make(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z));
}

// A bone's local moved toward a wanted one by the weight, in the
// channels given; the wanted one itself at weight 1.
static void Write(maniPose* pose, uint32_t bone, maniTransform wanted, uint32_t channels,
                  float weight)
{
    maniTransform t = maniPose_GetLocal(pose, bone);
    bool all = weight >= 1.0f;
    if ((channels & MANI_COPY_ROTATION) != 0)
    {
        t.rotation = all ? wanted.rotation : maniQuatNlerp(t.rotation, wanted.rotation, weight);
    }
    if ((channels & MANI_COPY_TRANSLATION) != 0)
    {
        t.translation = all ? wanted.translation : Lerp(t.translation, wanted.translation, weight);
    }
    if ((channels & MANI_COPY_SCALE) != 0)
    {
        t.scale = all ? wanted.scale : Lerp(t.scale, wanted.scale, weight);
    }
    maniPose_SetLocal(pose, bone, t);
}

// A model-space point in a frame; false when the frame has no inverse.
MANI_NODISCARD static bool PointIn(const maniIkFrame* frame, maniVec3 p, maniVec3* out)
{
    if (!frame->scaled)
    {
        *out = maniQuatRotate(maniQuatConjugate(frame->rotation), maniVec3Sub(p, frame->origin));
        return true;
    }
    maniAffine inverse;
    if (!maniAffineInverse(&frame->affine, &inverse))
    {
        return false;
    }
    *out = maniAffineTransformPoint(&inverse, p);
    return Finite(*out);
}

static void Copy(maniPose* pose, const maniSkeleton* skeleton, const maniCopyModifier* c,
                 float weight)
{
    maniTransform source = maniPose_GetLocal(pose, c->source);
    maniTransform wanted = maniPose_GetLocal(pose, c->target);
    uint32_t channels = c->channels;
    if (!c->model)
    {
        wanted.rotation = maniQuatNormalize(maniQuatMul(source.rotation, c->offset.rotation));
        wanted.translation = maniVec3Add(source.translation, c->offset.translation);
        wanted.scale =
            maniVec3Make(source.scale.x * c->offset.scale.x, source.scale.y * c->offset.scale.y,
                         source.scale.z * c->offset.scale.z);
        Write(pose, c->target, wanted, channels, weight);
        return;
    }
    maniIkFrame above = maniIkParentModel(pose, skeleton, c->source);
    maniIkFrame local = maniIkLocal(pose, c->source);
    maniIkFrame from = maniIkMul(&above, &local);
    maniIkFrame parent = maniIkParentModel(pose, skeleton, c->target);
    local = maniIkLocal(pose, c->target);
    maniIkFrame to = maniIkMul(&parent, &local);
    if ((channels & MANI_COPY_ROTATION) != 0)
    {
        // The model turn from the target's rotation to the wanted one,
        // as a correction of its local.
        maniQuat goal = maniQuatMul(maniIkRotation(&from), c->offset.rotation);
        maniQuat turn =
            maniQuatNormalize(maniQuatMul(goal, maniQuatConjugate(maniIkRotation(&to))));
        maniQuat correction = maniIkInParent(turn, &parent);
        wanted.rotation = maniQuatNormalize(maniQuatMul(correction, wanted.rotation));
    }
    if ((channels & MANI_COPY_TRANSLATION) != 0)
    {
        maniVec3 goal = maniVec3Add(maniIkOrigin(&from), c->offset.translation);
        if (!PointIn(&parent, goal, &wanted.translation))
        {
            channels &= ~MANI_COPY_TRANSLATION;
        }
    }
    Write(pose, c->target, wanted, channels, weight);
}

// The angle of the twist part about a unit axis of a unit rotation, in
// [-pi, pi]: the rotation taken with w >= 0, twice the angle of the
// projection of its vector part on the axis against its w.
static float TwistAngle(maniQuat r, maniVec3 axis)
{
    if (r.w < 0.0f)
    {
        r = (maniQuat){-r.x, -r.y, -r.z, -r.w};
    }
    float along = r.x * axis.x + r.y * axis.y + r.z * axis.z;
    return 2.0f * maniAtan2(along, r.w);
}

static void Twist(maniPose* pose, const maniSkeleton* skeleton, const maniTwistModifier* t,
                  float weight)
{
    maniQuat rest = maniSkeletonRestOf(skeleton, t->source).rotation;
    maniQuat local = maniPose_GetLocal(pose, t->source).rotation;
    maniQuat r = maniQuatNormalize(maniQuatMul(maniQuatConjugate(rest), local));
    float angle = TwistAngle(r, t->axis);
    for (uint32_t k = 0; k < t->count; ++k)
    {
        float share = t->shares[k] * weight;
        if (share == 0.0f)
        {
            continue;
        }
        maniTransform b = maniPose_GetLocal(pose, t->bones[k]);
        maniQuat turn = maniQuatFromAxisAngle(t->axis, angle * share);
        b.rotation = maniQuatNormalize(maniQuatMul(b.rotation, turn));
        maniPose_SetLocal(pose, t->bones[k], b);
    }
}

static float Clamp(float v, float low, float high)
{
    return v < low ? low : v > high ? high : v;
}

static void Limit(maniPose* pose, const maniSkeleton* skeleton, const maniLimitModifier* l,
                  float weight)
{
    maniTransform t = maniPose_GetLocal(pose, l->bone);
    uint32_t channels = 0;
    if (l->rotation.kind != maniJointLimitNone)
    {
        maniQuat rest = maniSkeletonRestOf(skeleton, l->bone).rotation;
        maniQuat r = maniQuatNormalize(maniQuatMul(maniQuatConjugate(rest), t.rotation));
        t.rotation = maniQuatNormalize(maniQuatMul(rest, maniIkLimit(&l->rotation, l->axis, r)));
        channels |= MANI_COPY_ROTATION;
    }
    if (l->box)
    {
        t.translation = maniVec3Make(Clamp(t.translation.x, l->low.x, l->high.x),
                                     Clamp(t.translation.y, l->low.y, l->high.y),
                                     Clamp(t.translation.z, l->low.z, l->high.z));
        channels |= MANI_COPY_TRANSLATION;
    }
    Write(pose, l->bone, t, channels, weight);
}

void maniModifiersApply(maniPose* pose, const maniSkeleton* skeleton, const maniModifier* modifiers,
                        uint32_t count)
{
    for (uint32_t k = 0; k < count; ++k)
    {
        const maniModifier* m = &modifiers[k];
        if (m->weight == 0.0f)
        {
            continue;
        }
        if (m->kind == maniModifierCopy)
        {
            Copy(pose, skeleton, &m->copy, m->weight);
        }
        else if (m->kind == maniModifierTwist)
        {
            Twist(pose, skeleton, &m->twist, m->weight);
        }
        else
        {
            Limit(pose, skeleton, &m->limit, m->weight);
        }
    }
}

static MANI_NOINLINE maniResult ApplyModifiersWork(maniPose* pose, const maniSkeleton* skeleton,
                                                   const maniModifier* modifiers, uint32_t count)
{
    maniResult checked = Check(pose, skeleton, modifiers, count);
    if (checked == mani_success)
    {
        maniModifiersApply(pose, skeleton, modifiers, count);
    }
    return checked;
}

maniResult maniPose_ApplyModifiers(maniPose* pose, const maniSkeleton* skeleton,
                                   const maniModifier* modifiers, uint32_t count)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = ApplyModifiersWork(pose, skeleton, modifiers, count);
    maniFloatEnvLeave(env);
    return result;
}
