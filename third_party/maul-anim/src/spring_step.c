// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2020 VRM Consortium (UniVRM)
//
// Stepping spring tails and turning joints toward them. A
// call runs the steps due at the set's rate, each with its inputs (the
// joints' heads and tails, the colliders' and centers' bones in model
// space, and the character's placement) interpolated between the last
// call's and this one's at the step's time. A step moves each spring's
// joints from the root to the leaves, as VRM orders them:
//
//   next = now + (now - before)(1 - drag) + stiffness * the pose's
//          direction + gravity + the external force at the joint's
//          share, all three times the head's scale, + drag * the way
//          the air goes in the step,
//
// (where drag grows with the speed, what this adds to now and the air's
// way is divided by 1 + growth * the tail's way against the air,
// physics-seam.md), then the bone's length, the limit, and for each collider a push and
// the length and limit again. A set that steps at another rate than its
// values were tuned at takes other shares of each part (spring_rate.h),
// and of the way its head went, so that it swings as at the first. The
// joints below a turned joint turn with
// it: a rigid motion, carried down the chain, maps the pose's model
// space to the turned one. Tails keep in the simulation's space: the
// center's, or model space as the last step placed it, carried into the
// next step's placement so the character's motion in the world sways
// them. The pose's direction and length come from the pose itself, so a
// joint the animation moves springs toward its animated direction.
//
// Follows the pseudocode of the VRMC_springBone 1.0 specification, whose
// steps UniVRM runs.
// Theirs: a step's inertia, stiffness and gravity, the length kept, and
// the push out of each collider with the length kept again.
// Ours: steps at a fixed rate with inputs between two calls, the
// character's placement, the external force, the air's velocity and the
// drag that grows, the limits' order, and the state in one block.
// Their license is in LICENSES/MIT-univrm.txt.

#include "bytes.h"
#include "fpenv.h"
#include "pose_memory.h"
#include "spring_file.h"
#include "spring_rate.h"
#include "spring_shape.h"
#include "spring_state.h"
#include "spring_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/build.h"
#include "maul-anim/pose.h"
#include "maul-anim/spring.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static const maniVec3 kUp = {0.0f, 1.0f, 0.0f};

static maniVec3 Lerp(maniVec3 a, maniVec3 b, float f)
{
    return maniVec3Add(a, maniVec3Scale(maniVec3Sub(b, a), f));
}

// A rigid motion: x' = rotation x + translation.
typedef struct Rigid
{
    maniQuat rotation;
    maniVec3 translation;
} Rigid;

static maniVec3 Move(const Rigid* r, maniVec3 x)
{
    return maniVec3Add(maniQuatRotate(r->rotation, x), r->translation);
}

// The motion r followed by a turn q about the point p.
static Rigid TurnAbout(const Rigid* r, maniQuat q, maniVec3 p)
{
    maniVec3 t = maniVec3Add(maniQuatRotate(q, maniVec3Sub(r->translation, p)), p);
    return (Rigid){maniQuatNormalize(maniQuatMul(q, r->rotation)), t};
}

// A placement: translation and rotation.
typedef struct Place
{
    maniVec3 position;
    maniQuat rotation;
} Place;

static Place LoadPlace(const uint32_t* block, uint64_t at)
{
    return (Place){maniSpringVec(block, at), maniSpringQuat(block, at + 3)};
}

static void StorePlace(uint32_t* block, uint64_t at, Place p)
{
    maniSpringSetVec(block, at, p.position);
    maniSpringSetQuat(block, at + 3, p.rotation);
}

// A point of model space under placement from carried into placement to.
static maniVec3 Carry(Place from, Place to, maniVec3 x)
{
    maniVec3 world = maniVec3Add(from.position, maniQuatRotate(from.rotation, x));
    return maniQuatRotate(maniQuatConjugate(to.rotation), maniVec3Sub(world, to.position));
}

static void SetBoneWords(uint32_t* block, uint64_t at, maniTransform t)
{
    maniSpringSetVec(block, at, t.translation);
    maniSpringSetQuat(block, at + 3, t.rotation);
    maniSpringSetVec(block, at + 7, t.scale);
}

static maniTransform LerpTransform(maniTransform a, maniTransform b, float f)
{
    return (maniTransform){Lerp(a.translation, b.translation, f),
                           maniQuatNlerp(a.rotation, b.rotation, f), Lerp(a.scale, b.scale, f)};
}

// What a step reads: the set, the block (last call's inputs), the work
// area (this call's, and the colliders' shapes at the step), the
// fraction of the way between them, the placements, the external force
// in the world, and the way the air goes in the step, in model space, if
// it moves, and the gravity's mirror.
typedef struct Step
{
    const maniSpringSet* set;
    uint32_t* block;
    uint32_t* work;
    float fraction;
    Place place;
    Place last;
    maniVec3 force;
    maniVec3 air;
    bool blows;
    maniVec3 mirror;
    // A step in steps of the reference rate.
    double ratio;
} Step;

// A joint's tail, and where its forces had it hang at the last step and the
// one before (in a set that converts), in model space at the step.
typedef struct Went
{
    maniVec3 now;
    maniVec3 before;
    maniVec3 hung;
    maniVec3 hungBefore;
} Went;

static maniVec3 PosePosition(const maniPose* pose, uint32_t bone)
{
    maniAffine m = maniPose_GetModel(pose, bone);
    return maniAffineTransformPoint(&m, maniVec3Make(0.0f, 0.0f, 0.0f));
}

// This call's inputs into the work area, each bone decomposed once.
static void ReadInputs(const maniSpringSet* set, uint32_t* work, const maniPose* pose)
{
    for (uint32_t j = 0; j < set->jointCount; ++j)
    {
        const uint8_t* e = maniSpringJoint(set, j);
        maniTransform head =
            maniPoseModelTransformEntered(pose, maniLoadU32(e + maniSpringJointHead));
        uint64_t at = maniSpringNowJointAt(j);
        maniSpringSetVec(work, at + maniSpringNowPosition, head.translation);
        maniSpringSetQuat(work, at + maniSpringNowRotation, head.rotation);
        maniSpringSetWord(work, at + maniSpringNowLargest, maniSpringLargestScale(head.scale));
        maniSpringSetVec(work, at + maniSpringNowTail,
                         PosePosition(pose, maniLoadU32(e + maniSpringJointTail)));
        maniSpringSetVec(work, at + maniSpringNowScale, head.scale);
    }
    for (uint32_t c = 0; c < set->colliderCount; ++c)
    {
        uint32_t bone = maniLoadU32(maniSpringCollider(set, c));
        SetBoneWords(work, maniSpringNowColliderAt(set, c),
                     maniPoseModelTransformEntered(pose, bone));
    }
    for (uint32_t i = 0; i < set->springCount; ++i)
    {
        uint32_t center = maniLoadU32(maniSpringRecord(set, i) + 16);
        uint64_t at = maniSpringNowCenterAt(set, i);
        if (center != MANI_NO_BONE)
        {
            SetBoneWords(work, at, maniPoseModelTransformEntered(pose, center));
        }
        else
        {
            memset(work + at, 0, 4 * (size_t)MANI_SPRING_BONE_WORDS);
        }
    }
}

// A joint's inputs at the step: its head and the pose's tail.
typedef struct Head
{
    maniVec3 position;
    maniQuat rotation;
    float scale;
    maniVec3 tail;
    // The pose's scale, for its mirror.
    maniVec3 mirror;
} Head;

static Head HeadAt(const Step* s, uint32_t joint)
{
    uint64_t at = maniSpringJointAt(joint);
    uint64_t now = maniSpringNowJointAt(joint);
    const uint32_t* w = s->work;
    float f = s->fraction;
    float scale = maniSpringWord(s->block, at + maniSpringHeadScale);
    return (Head){Lerp(maniSpringVec(s->block, at + maniSpringHeadPosition),
                       maniSpringVec(w, now + maniSpringNowPosition), f),
                  maniQuatNlerp(maniSpringQuat(s->block, at + maniSpringHeadRotation),
                                maniSpringQuat(w, now + maniSpringNowRotation), f),
                  scale + f * (maniSpringWord(w, now + maniSpringNowLargest) - scale),
                  Lerp(maniSpringVec(s->block, at + maniSpringTailPosition),
                       maniSpringVec(w, now + maniSpringNowTail), f),
                  maniSpringVec(w, now + maniSpringNowScale)};
}

// A collider in model space at the step.
static maniSpringShape ShapeOf(const Step* s, uint32_t collider)
{
    const uint8_t* e = maniSpringCollider(s->set, collider);
    maniTransform now = maniSpringBoneWords(s->work, maniSpringNowColliderAt(s->set, collider));
    return maniSpringShapeOf(
        e, LerpTransform(maniSpringBoneWords(s->block, maniSpringColliderAt(s->set, collider)), now,
                         s->fraction));
}

// Every collider's shape at the step, made once for all its joints.
static void Shapes(const Step* s)
{
    for (uint32_t c = 0; c < s->set->colliderCount; ++c)
    {
        maniSpringShape shape = ShapeOf(s, c);
        uint64_t at = maniSpringShapeAt(s->set, c);
        maniSpringSetVec(s->work, at, shape.offset);
        maniSpringSetVec(s->work, at + 3, shape.tail);
        maniSpringSetWord(s->work, at + 6, shape.radius);
        s->work[at + 7] = shape.shape;
        s->work[at + 8] = shape.inside;
    }
}

static maniSpringShape ShapeAt(const Step* s, uint32_t collider)
{
    uint64_t at = maniSpringShapeAt(s->set, collider);
    return (maniSpringShape){maniSpringVec(s->work, at), maniSpringVec(s->work, at + 3),
                             maniSpringWord(s->work, at + 6), s->work[at + 7], s->work[at + 8]};
}

// A tail's next place at another step rate than the reference's, before
// its bone's length: pull is the pose's direction, push what the forces
// move it by in a step of the reference rate. Gives where they have it hang. Out
// of line, so that the reference's step keeps its size.
static MANI_NOINLINE maniVec3 NextAtRate(const Step* s, const uint8_t* joint, const Went* t,
                                         maniVec3 head, maniVec3 pull, float length, maniVec3 push,
                                         maniVec3* hangsOut)
{
    float ratio = (float)s->ratio;
    maniVec3 way = maniVec3Sub(t->now, t->before);
    maniVec3 air = maniVec3Scale(s->air, 1.0f / ratio);
    maniVec3 against = maniVec3Sub(maniVec3Scale(way, 1.0f / ratio), air);
    float growth = maniSpringFileFloat(joint + maniSpringJointGrowth);
    float keeps = 1.0f - maniSpringFileFloat(joint + maniSpringJointDrag);
    // Where a tail at rest would hang: its own speed has no say in it.
    float still = 1.0f / (1.0f + growth * maniVec3Length(air));
    maniVec3 hangs =
        maniVec3Add(maniVec3Scale(push, still), maniVec3Scale(air, 1.0f - still * keeps));
    hangs = maniVec3Add(head, maniVec3Scale(maniVec3Normalize(hangs, pull), length));
    float thin = 1.0f / (1.0f + growth * maniVec3Length(against));
    float kept = thin * keeps;
    push = maniVec3Add(maniVec3Scale(push, thin), maniVec3Scale(air, 1.0f - kept));
    maniVec3 along = maniVec3Normalize(maniVec3Sub(t->now, head), pull);
    float stretch = length > 0.0f ? maniVec3Dot(push, along) / length : 0.0f;
    maniSpringShares shares =
        maniSpringSharesAt((double)kept, isfinite(stretch) ? (double)stretch : 0.0, s->ratio);
    maniVec3 went = maniVec3Sub(hangs, t->hung);
    maniVec3 wentBefore = maniVec3Sub(t->hung, t->hungBefore);
    *hangsOut = hangs;
    maniVec3 next = maniVec3Add(t->now, maniVec3Scale(way, shares.way));
    next = maniVec3Add(next, maniVec3Scale(push, shares.push));
    next = maniVec3Add(next, maniVec3Scale(maniVec3Add(went, wentBefore), 0.5f * shares.head));
    return maniVec3Add(next, maniVec3Scale(maniVec3Sub(went, wentBefore), shares.turn));
}

// The same at the reference rate: VRM's step, where the air is still and
// the drag does not grow. Stiffness and gravity come apart, as their order
// is part of the result.
static maniVec3 NextTail(const Step* s, const uint8_t* joint, const Went* t, maniVec3 stiff,
                         maniVec3 gravity)
{
    float drag = maniSpringFileFloat(joint + maniSpringJointDrag);
    float growth = maniSpringFileFloat(joint + maniSpringJointGrowth);
    maniVec3 now = t->now;
    maniVec3 way = maniVec3Sub(now, t->before);
    maniVec3 next = maniVec3Add(now, maniVec3Scale(way, 1.0f - drag));
    if (s->blows)
    {
        next = maniVec3Add(next, maniVec3Scale(s->air, drag));
    }
    next = maniVec3Add(next, stiff);
    next = maniVec3Add(next, gravity);
    if (growth > 0.0f)
    {
        // The forces are divided as the speed is, so that no speed
        // overshoots.
        maniVec3 adrift = maniVec3Add(now, s->air);
        float against = maniVec3Length(maniVec3Sub(way, s->air));
        next = maniVec3Add(
            adrift, maniVec3Scale(maniVec3Sub(next, adrift), 1.0f / (1.0f + growth * against)));
    }
    return next;
}

// Joint j of a spring whose colliders begin at link: its tail moved from
// where it was, the chain's motion so far.
static maniVec3 MoveTail(const Step* s, uint32_t joint, const uint8_t* spring, const Rigid* chain,
                         Went* t, maniVec3* pullOut, maniVec3* headOut)
{
    const uint8_t* e = maniSpringJoint(s->set, joint);
    Head h = HeadAt(s, joint);
    maniVec3 head = Move(chain, h.position);
    maniVec3 tail = Move(chain, h.tail);
    float length = maniVec3Length(maniVec3Sub(tail, head));
    maniVec3 pull = maniVec3Normalize(maniVec3Sub(tail, head), kUp);
    const maniSpringReach reach = {
        e, maniSpringLimitFrame(e, maniQuatMul(chain->rotation, h.rotation), h.mirror), head, pull,
        length};
    // Gravity and the external force, both in the world, the force at
    // the joint's share of a step.
    maniVec3 fall = maniSpringFileVec(e + maniSpringJointGravity);
    fall = maniVec3Make(fall.x * s->mirror.x, fall.y * s->mirror.y, fall.z * s->mirror.z);
    maniVec3 world =
        maniVec3Add(fall, maniVec3Scale(s->force, maniSpringFileFloat(e + maniSpringJointForcing)));
    maniVec3 gravity = maniQuatRotate(maniQuatConjugate(s->place.rotation), world);
    float stiffness = maniSpringFileFloat(e + maniSpringJointStiffness);
    maniVec3 stiff = maniVec3Scale(pull, stiffness * h.scale);
    gravity = maniVec3Scale(gravity, h.scale);
    maniVec3 hangs = head;
    maniVec3 next = maniSpringConverts(s->set) ? NextAtRate(s, e, t, head, pull, length,
                                                            maniVec3Add(stiff, gravity), &hangs)
                                               : NextTail(s, e, t, stiff, gravity);
    next = maniSpringKeep(&reach, next);
    float radius = maniSpringFileFloat(e + maniSpringJointHitRadius) * h.scale;
    uint32_t first = 0;
    uint32_t end = 0;
    maniSpringLinksOf(s->set, spring, &first, &end);
    for (uint32_t k = first; k < end; ++k)
    {
        uint32_t collider = maniSpringLinkCollider(s->set, k);
        if (collider == UINT32_MAX)
        {
            continue;
        }
        maniSpringShape shape = ShapeAt(s, collider);
        maniVec3 direction;
        float distance = 0.0f;
        if (maniSpringCollide(&shape, next, radius, &direction, &distance))
        {
            next = maniVec3Sub(next, maniVec3Scale(direction, distance));
            next = maniSpringKeep(&reach, next);
        }
    }
    t->hungBefore = t->hung;
    t->hung = hangs;
    *pullOut = pull;
    *headOut = head;
    return next;
}

// A spring's center at the step, or none.
MANI_NODISCARD static bool CenterOf(const Step* s, uint32_t spring, maniAffine* centerOut)
{
    const uint8_t* e = maniSpringRecord(s->set, spring);
    uint32_t center = maniLoadU32(e + 16);
    if (center == MANI_NO_BONE)
    {
        return false;
    }
    maniTransform now = maniSpringBoneWords(s->work, maniSpringNowCenterAt(s->set, spring));
    maniTransform t = LerpTransform(
        maniSpringBoneWords(s->block, maniSpringCenterAt(s->set, spring)), now, s->fraction);
    *centerOut = maniAffineFromTrs(t.translation, t.rotation, t.scale);
    return true;
}

// A point the block keeps, in model space at the step: from the center's
// space, or from model space as the last step placed it.
static maniVec3 Brought(const Step* s, const maniAffine* center, uint64_t at)
{
    maniVec3 v = maniSpringVec(s->block, at);
    return center != NULL ? maniAffineTransformPoint(center, v) : Carry(s->last, s->place, v);
}

static void Put(const Step* s, const maniAffine* inverse, uint64_t at, maniVec3 v)
{
    maniSpringSetVec(s->block, at, inverse != NULL ? maniAffineTransformPoint(inverse, v) : v);
}

static void StepSpring(const Step* s, uint32_t spring)
{
    const uint8_t* e = maniSpringRecord(s->set, spring);
    maniAffine center;
    maniAffine inverse;
    bool centered = CenterOf(s, spring, &center) && maniAffineInverse(&center, &inverse);
    // Into model space at the step, and out to where the block keeps points.
    const maniAffine* in = centered ? &center : NULL;
    const maniAffine* out = centered ? &inverse : NULL;
    Rigid chain = {maniQuatIdentity(), maniVec3Make(0.0f, 0.0f, 0.0f)};
    uint32_t first = 0;
    uint32_t end = 0;
    maniSpringJointsOf(s->set, e, &first, &end);
    for (uint32_t j = first; j < end; ++j)
    {
        uint64_t at = maniSpringJointAt(j);
        Went t = {.now = Brought(s, in, at + maniSpringTailNow),
                  .before = Brought(s, in, at + maniSpringTailBefore)};
        uint64_t went = maniSpringWentAt(s->set, j);
        if (maniSpringConverts(s->set))
        {
            t.hung = Brought(s, in, went);
            t.hungBefore = Brought(s, in, went + 3);
        }
        maniVec3 pull;
        maniVec3 head;
        maniVec3 next = MoveTail(s, j, e, &chain, &t, &pull, &head);
        maniVec3 turned = maniVec3Normalize(maniVec3Sub(next, head), pull);
        chain = TurnAbout(&chain, maniQuatBetween(pull, turned), head);
        Put(s, out, at + maniSpringTailBefore, t.now);
        Put(s, out, at + maniSpringTailNow, next);
        if (maniSpringConverts(s->set))
        {
            Put(s, out, went, t.hung);
            Put(s, out, went + 3, t.hungBefore);
        }
    }
}

static Place PlaceAt(const uint32_t* block, Place now, float f)
{
    Place last = LoadPlace(block, maniSpringPlacement);
    return (Place){Lerp(last.position, now.position, f),
                   maniQuatNlerp(last.rotation, now.rotation, f)};
}

// This call's inputs kept as the next call's last: the joints' head
// position, rotation and largest scale and tail position (the work
// area's first eleven words in the block's order), the bones.
static void KeepInputs(const maniSpringSet* set, uint32_t* block, const uint32_t* work, Place now,
                       maniSpringWind wind)
{
    maniSpringSetVec(block, maniSpringForce, wind.force);
    maniSpringSetVec(block, maniSpringAir, wind.air);
    for (uint32_t j = 0; j < set->jointCount; ++j)
    {
        memcpy(block + maniSpringJointAt(j) + maniSpringHeadPosition,
               work + maniSpringNowJointAt(j) + maniSpringNowPosition, 11 * sizeof(uint32_t));
    }
    memcpy(block + maniSpringColliderAt(set, 0), work + maniSpringNowColliderAt(set, 0),
           4 * (size_t)(set->colliderCount + set->springCount) * MANI_SPRING_BONE_WORDS);
    StorePlace(block, maniSpringPlacement, now);
}

// The first call: every tail where the pose puts it, at rest.
static void Begin(const maniSpringSet* set, uint32_t* block, const uint32_t* work,
                  const maniPose* pose, Place now, maniSpringWind wind)
{
    KeepInputs(set, block, work, now, wind);
    StorePlace(block, maniSpringStepPlacement, now);
    for (uint32_t i = 0; i < set->springCount; ++i)
    {
        const uint8_t* e = maniSpringRecord(set, i);
        uint32_t center = maniLoadU32(e + 16);
        maniAffine inverse = {
            {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}};
        if (center != MANI_NO_BONE)
        {
            maniAffine m = maniPose_GetModel(pose, center);
            (void)maniAffineInverse(&m, &inverse);
        }
        uint32_t first = 0;
        uint32_t end = 0;
        maniSpringJointsOf(set, e, &first, &end);
        for (uint32_t j = first; j < end; ++j)
        {
            const uint8_t* r = maniSpringJoint(set, j);
            maniVec3 tail = PosePosition(pose, maniLoadU32(r + maniSpringJointTail));
            tail = maniAffineTransformPoint(&inverse, tail);
            maniSpringSetVec(block, maniSpringJointAt(j) + maniSpringTailNow, tail);
            maniSpringSetVec(block, maniSpringJointAt(j) + maniSpringTailBefore, tail);
            if (maniSpringConverts(set))
            {
                maniSpringSetVec(block, maniSpringWentAt(set, j), tail);
                maniSpringSetVec(block, maniSpringWentAt(set, j) + 3, tail);
            }
        }
    }
    block[maniSpringHas] = 1;
}

static void SetClock(uint32_t* block, double v)
{
    uint64_t bits = 0;
    memcpy(&bits, &v, sizeof bits);
    block[maniSpringClock] = (uint32_t)bits;
    block[maniSpringClock + 1] = (uint32_t)(bits >> 32);
}

void maniSpringStepBlock(const maniSpringSet* set, uint32_t* block, uint32_t* work,
                         const maniPose* pose, const maniTransform* placement, maniSpringWind wind,
                         double step)
{
    Place now = {placement->translation, placement->rotation};
    ReadInputs(set, work, pose);
    if (block[maniSpringHas] == 0)
    {
        Begin(set, block, work, pose, now, wind);
    }
    double seconds = 1.0 / (double)set->stepRate;
    double most = MANI_SPRING_MAX_STEPS * seconds;
    double e = step < most ? step : most;
    double clock = maniSpringClockOf(block);
    uint32_t steps = 0;
    for (double t = seconds - clock; t <= e && steps < MANI_SPRING_MAX_STEPS;
         t = (double)(steps + 1) * seconds - clock)
    {
        float f = e > 0.0 ? (float)(t / e) : 1.0f;
        Step s = {set,
                  block,
                  work,
                  f,
                  PlaceAt(block, now, f),
                  LoadPlace(block, maniSpringStepPlacement),
                  Lerp(maniSpringVec(block, maniSpringForce), wind.force, f),
                  Lerp(maniSpringVec(block, maniSpringAir), wind.air, f),
                  false,
                  wind.gravity,
                  (double)set->referenceRate / (double)set->stepRate};
        s.air = maniQuatRotate(maniQuatConjugate(s.place.rotation),
                               maniVec3Scale(s.air, (float)seconds));
        s.blows = s.air.x != 0.0f || s.air.y != 0.0f || s.air.z != 0.0f;
        Shapes(&s);
        for (uint32_t i = 0; i < set->springCount; ++i)
        {
            StepSpring(&s, i);
        }
        StorePlace(block, maniSpringStepPlacement, s.place);
        ++steps;
    }
    // Rounding can leave the time a hair outside a step: below it, the
    // next step comes on time; at it, just short of it, so it comes at
    // the next call.
    clock = clock + e - (double)steps * seconds;
    clock = clock > 0.0 ? clock : 0.0;
    SetClock(block, clock < seconds ? clock : seconds * (1.0 - 0x1p-52));
    KeepInputs(set, block, work, now, wind);
}
