// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A node's words name its feet, its release (a scalar), its reset
// trigger and the character's placement; a saved block keeps a time
// finite and not negative and each foot's hold. A step holds each
// planted foot's ankle where it was planted, in the world: kept through
// the placement as a world origin and rotation, carried back into the
// model each step, the leg solved onto it by the hold's weight and the
// ankle turned toward its rotation; a lifted foot's weight falls by the
// time over the release.

#include "graph_lock.h"

#include "bytes.h"
#include "graph_file.h"
#include "ik_frame.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static uint32_t Word(const maniGraph* g, uint32_t at)
{
    return maniGraphWord(g, at);
}

static float FloatOf(uint32_t bits)
{
    float v = 0.0f;
    memcpy(&v, &bits, sizeof v);
    return v;
}

static uint32_t BitsOf(float v)
{
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof bits);
    return bits;
}

MANI_NODISCARD static bool ParameterOf(const maniGraph* g, uint32_t parameter, uint32_t type)
{
    return parameter == MANI_NO_PARAMETER ||
           (parameter < g->parameterCount &&
            maniLoadU32(g->parameters + (size_t)parameter * MANI_GRAPH_PARAMETER_SIZE) == type);
}

// A foot at data word f: bones of the skeleton, a float planted, a vec3
// pole or none, a finite hinge.
static uint32_t FootValid(const maniGraph* g, uint32_t f)
{
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (Word(g, f + k) >= g->skeletonBoneCount)
        {
            return f + k;
        }
    }
    uint32_t planted = Word(g, f + maniGraphLockedPlanted);
    if (planted == MANI_NO_PARAMETER || !ParameterOf(g, planted, maniGraphParameterFloat))
    {
        return f + maniGraphLockedPlanted;
    }
    if (!ParameterOf(g, Word(g, f + maniGraphLockedPole), maniGraphParameterVec3))
    {
        return f + maniGraphLockedPole;
    }
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (!isfinite(FloatOf(Word(g, f + maniGraphLockedHinge + k))))
        {
            return f + maniGraphLockedHinge + k;
        }
    }
    return UINT32_MAX;
}

uint32_t maniGraphLockValid(const maniGraph* g, uint32_t data, uint32_t block)
{
    uint32_t count = Word(g, data);
    if (count == 0 || count > MANI_MAX_FEET)
    {
        return data;
    }
    uint32_t release = Word(g, data + maniGraphLockRelease);
    uint32_t bits = Word(g, data + maniGraphLockRelease + 1);
    float value = FloatOf(bits);
    bool literal = release == MANI_NO_PARAMETER && isfinite(value) && value >= 0.0f;
    if (!literal && !(release != MANI_NO_PARAMETER && bits == 0 &&
                      ParameterOf(g, release, maniGraphParameterFloat)))
    {
        return data + maniGraphLockRelease;
    }
    static const uint32_t kTypes[3] = {maniGraphParameterTrigger, maniGraphParameterVec3,
                                       maniGraphParameterQuat};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (!ParameterOf(g, Word(g, data + maniGraphLockReset + k), kTypes[k]))
        {
            return data + maniGraphLockReset + k;
        }
    }
    if (Word(g, data + maniGraphLockBlock) != block)
    {
        return data + maniGraphLockBlock;
    }
    for (uint32_t k = 0; k < MANI_MAX_FEET; ++k)
    {
        uint32_t f = data + maniGraphLockFeet + k * MANI_GRAPH_LOCKED_FOOT_WORDS;
        uint32_t wrong = UINT32_MAX;
        for (uint32_t w = 0; k >= count && w < MANI_GRAPH_LOCKED_FOOT_WORDS; ++w)
        {
            wrong = wrong == UINT32_MAX && Word(g, f + w) != 0 ? f + w : wrong;
        }
        wrong = k < count ? FootValid(g, f) : wrong;
        if (wrong != UINT32_MAX)
        {
            return wrong;
        }
    }
    return UINT32_MAX;
}

static double Pending(const uint32_t* block)
{
    uint64_t bits =
        (uint64_t)block[maniGraphLockPending] | (uint64_t)block[maniGraphLockPending + 1] << 32;
    double v = 0.0;
    memcpy(&v, &bits, sizeof v);
    return v;
}

static void SetPending(uint32_t* block, double v)
{
    uint64_t bits = 0;
    memcpy(&bits, &v, sizeof bits);
    block[maniGraphLockPending] = (uint32_t)bits;
    block[maniGraphLockPending + 1] = (uint32_t)(bits >> 32);
}

uint32_t maniGraphSavedLockValid(const uint8_t* bytes)
{
    double pending = 0.0;
    uint64_t bits = maniLoadU64(bytes + 4 * maniGraphLockPending);
    memcpy(&pending, &bits, sizeof pending);
    if (!(pending >= 0.0 && isfinite(pending)))
    {
        return maniGraphLockPending;
    }
    for (uint32_t k = 0; k < MANI_MAX_FEET; ++k)
    {
        uint32_t at = maniGraphLockHolds + MANI_GRAPH_HOLD_WORDS * k;
        uint32_t planted = maniLoadU32(bytes + 4 * (size_t)at);
        float weight = FloatOf(maniLoadU32(bytes + 4 * (size_t)(at + maniGraphHoldWeight)));
        if (planted > 1u)
        {
            return at;
        }
        if (!(weight >= 0.0f && weight <= 1.0f) || (planted == 1u && weight != 1.0f))
        {
            return at + maniGraphHoldWeight;
        }
        float length = 0.0f;
        for (uint32_t w = maniGraphHoldOrigin; w < MANI_GRAPH_HOLD_WORDS; ++w)
        {
            uint32_t word = maniLoadU32(bytes + 4 * (size_t)(at + w));
            float v = FloatOf(word);
            if (weight == 0.0f ? word != 0 : !isfinite(v))
            {
                return at + w;
            }
            length += w >= maniGraphHoldRotation ? v * v : 0.0f;
        }
        if (weight > 0.0f && !(length >= 0.998f && length <= 1.002f))
        {
            return at + maniGraphHoldRotation;
        }
    }
    return UINT32_MAX;
}

void maniGraphLockAdd(uint32_t* block, double seconds)
{
    SetPending(block, Pending(block) + seconds);
}

void maniGraphResetLock(uint32_t* block)
{
    memset(block, 0, 4 * (size_t)MANI_GRAPH_LOCK_BLOCK_WORDS);
}

// A foot's hold: planted, weight, world origin and rotation.
typedef struct Hold
{
    bool planted;
    float weight;
    maniVec3 origin;
    maniQuat rotation;
} Hold;

static Hold Load(const uint32_t* block, uint32_t k)
{
    const uint32_t* h = block + maniGraphLockHolds + MANI_GRAPH_HOLD_WORDS * (size_t)k;
    const uint32_t* o = h + maniGraphHoldOrigin;
    const uint32_t* r = h + maniGraphHoldRotation;
    return (Hold){h[0] != 0, FloatOf(h[maniGraphHoldWeight]),
                  maniVec3Make(FloatOf(o[0]), FloatOf(o[1]), FloatOf(o[2])),
                  (maniQuat){FloatOf(r[0]), FloatOf(r[1]), FloatOf(r[2]), FloatOf(r[3])}};
}

// A hold kept; one of weight 0 as zeros.
static void Store(uint32_t* block, uint32_t k, const Hold* hold)
{
    uint32_t* h = block + maniGraphLockHolds + MANI_GRAPH_HOLD_WORDS * (size_t)k;
    if (!(hold->weight > 0.0f))
    {
        memset(h, 0, 4 * (size_t)MANI_GRAPH_HOLD_WORDS);
        return;
    }
    const float v[7] = {hold->origin.x,   hold->origin.y,   hold->origin.z,  hold->rotation.x,
                        hold->rotation.y, hold->rotation.z, hold->rotation.w};
    h[0] = hold->planted ? 1u : 0u;
    h[maniGraphHoldWeight] = BitsOf(hold->weight);
    for (uint32_t w = 0; w < 7; ++w)
    {
        h[maniGraphHoldOrigin + w] = BitsOf(v[w]);
    }
}

static maniVec3 Lerp(maniVec3 a, maniVec3 b, float t)
{
    return maniVec3Make(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z));
}

// The ankle's model origin and rigid rotation in pose.
static void Ankle(const maniPose* pose, const maniSkeleton* skeleton, uint32_t ankle,
                  maniVec3* origin, maniQuat* rotation)
{
    maniIkFrame parent = maniIkParentModel(pose, skeleton, ankle);
    maniIkFrame local = maniIkLocal(pose, ankle);
    maniIkFrame frame = maniIkMul(&parent, &local);
    *origin = maniIkOrigin(&frame);
    *rotation = maniIkRotation(&frame);
}

// A foot's hold stepped: taken at its ankle (or where its fade has it)
// as it plants, faded by step after it lifts.
static void StepHold(Hold* h, const maniGraphLockFoot* f, maniVec3 origin, maniQuat rotation,
                     float step, maniVec3 position, maniQuat turn)
{
    if (f->planted)
    {
        if (!h->planted)
        {
            maniVec3 o = origin;
            maniQuat r = rotation;
            if (h->weight > 0.0f)
            {
                // Where the fading hold has the ankle, in the model.
                maniQuat back = maniQuatConjugate(turn);
                maniVec3 held = maniQuatRotate(back, maniVec3Sub(h->origin, position));
                o = Lerp(origin, held, h->weight);
                r = maniQuatNlerp(rotation, maniQuatMul(back, h->rotation), h->weight);
            }
            h->origin = maniVec3Add(position, maniQuatRotate(turn, o));
            h->rotation = maniQuatNormalize(maniQuatMul(turn, r));
            h->planted = true;
        }
        h->weight = 1.0f;
        return;
    }
    h->planted = false;
    float w = h->weight - step;
    h->weight = w > 0.0f ? w : 0.0f;
}

// The leg solved onto the hold, carried into the model, by its weight;
// the ankle's rotation turned toward the hold's by it.
static void Solve(const Hold* h, const maniGraphLockFoot* f, maniVec3 position, maniQuat turn,
                  const maniSkeleton* skeleton, maniPose* pose)
{
    maniQuat back = maniQuatConjugate(turn);
    maniVec3 goal = maniQuatRotate(back, maniVec3Sub(h->origin, position));
    maniQuat wanted = maniQuatNormalize(maniQuatMul(back, h->rotation));
    maniTwoBoneSolve s = {f->hip,   f->knee, f->ankle, goal,     f->pole,
                          f->hinge, 0.0f,    1.0f,     h->weight};
    if (maniPose_SolveTwoBone(pose, skeleton, &s, NULL) != mani_success)
    {
        return;
    }
    maniVec3 origin;
    maniQuat current;
    Ankle(pose, skeleton, f->ankle, &origin, &current);
    maniQuat target = maniQuatNlerp(current, wanted, h->weight);
    maniQuat model = maniQuatNormalize(maniQuatMul(target, maniQuatConjugate(current)));
    maniIkFrame parent = maniIkParentModel(pose, skeleton, f->ankle);
    maniIkCorrect(pose, f->ankle, maniIkInParent(model, &parent));
}

void maniGraphLockPose(uint32_t* block, const maniGraphLockFoot* feet, uint32_t count,
                       float release, maniVec3 position, maniQuat rotation,
                       const maniSkeleton* skeleton, maniPose* pose)
{
    float seconds = (float)Pending(block);
    SetPending(block, 0.0);
    // A release of 0 or below (or not a number) drops a lifted hold at
    // once.
    float step = release > 0.0f ? seconds / release : 2.0f;
    for (uint32_t k = 0; k < count; ++k)
    {
        const maniGraphLockFoot* f = &feet[k];
        if (!f->active)
        {
            continue;
        }
        Hold h = Load(block, k);
        maniVec3 origin;
        maniQuat ankle;
        Ankle(pose, skeleton, f->ankle, &origin, &ankle);
        StepHold(&h, f, origin, ankle, step, position, rotation);
        Store(block, k, &h);
        if (h.weight > 0.0f)
        {
            Solve(&h, f, position, rotation, skeleton, pose);
        }
    }
}
