// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Blending: each group of eight bones summed over the layers
// in their order at weights divided by the bone's total first (so
// translations and scales never pass the largest input), the rest
// filling in under the threshold, then rotations normalized. Binary32 operations in a fixed order,
// so the same bits on every platform.

#include "maul-anim/blend.h"

#include "blend_groups.h"
#include "blend_lanes.h"
#include "fpenv.h"
#include "invariant.h"
#include "pose_memory.h"
#include "skeleton_view.h"

#include "maul-anim/base.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <float.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// The group step inlined into the loop over groups, so its vectors stay
// in registers.
#if defined(_MSC_VER) && !defined(__clang__)
#define FORCE_INLINE __forceinline
#else
#define FORCE_INLINE inline __attribute__((always_inline))
#endif

#define LANES      MANI_POSE_GROUP_BONES
#define COMPONENTS MANI_POSE_COMPONENTS

// Between 0 and 1 (NaN fails).
MANI_NODISCARD static bool Usable(float w)
{
    return w >= 0.0f && w <= 1.0f;
}

MANI_NODISCARD static bool LayerValid(const maniBlendLayer* layer, const maniSkeleton* skeleton,
                                      const maniPose* out, bool difference)
{
    if (!maniPoseFits(layer->pose, skeleton) || layer->pose == out || !Usable(layer->weight) ||
        maniPose_IsDifference(layer->pose) != difference)
    {
        return false;
    }
    for (uint32_t b = 0; layer->boneWeights != NULL && b < skeleton->boneCount; ++b)
    {
        if (!Usable(layer->boneWeights[b]))
        {
            return false;
        }
    }
    return true;
}

// The arguments checked before anything is written; the layers' kind out.
// A threshold is a normal binary32 so that one over it, or over a total
// at least as large, is finite.
MANI_NODISCARD static bool Valid(const maniSkeleton* skeleton, const maniBlendLayer* layers,
                                 uint32_t count, float threshold, const maniPose* out,
                                 bool* difference)
{
    if (!maniPoseMatches(out, skeleton) || (layers == NULL && count > 0) || !Usable(threshold) ||
        !(threshold >= FLT_MIN))
    {
        return false;
    }
    *difference = count > 0 && layers[0].pose != NULL && maniPose_IsDifference(layers[0].pose);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (!LayerValid(&layers[i], skeleton, out, *difference))
        {
            return false;
        }
    }
    return true;
}

// GroupWeights for a last group with padding: out of line, so the loop
// over groups keeps no bounds of its own for it.
MANI_NOINLINE MANI_COLD static void PartialWeights(const maniBlendLayer* layer, uint32_t first,
                                                   uint32_t lanes, float w[LANES])
{
    for (uint32_t k = 0; k < LANES; ++k)
    {
        w[k] = layer->weight;
    }
    for (uint32_t k = 0; layer->boneWeights != NULL && k < lanes; ++k)
    {
        w[k] = layer->weight * layer->boneWeights[first + k];
    }
}

// One layer's eight weights from first: its weight times each bone's
// (padding lanes take the layer's; Settle rewrites them).
static inline void GroupWeights(const maniBlendLayer* layer, uint32_t first, uint32_t lanes,
                                float w[LANES])
{
    if (lanes != LANES)
    {
        PartialWeights(layer, first, lanes, w);
        return;
    }
    maniBlendLanesWeights(layer->weight,
                          layer->boneWeights != NULL ? layer->boneWeights + first : NULL, w);
}

// A bone's rest as its ten components: the skeleton's, or for a
// difference the identity.
static void Rest(const maniSkeleton* skeleton, uint32_t bone, bool difference, float v[COMPONENTS])
{
    maniTransform t =
        difference
            ? (maniTransform){{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}}
            : maniSkeletonRestOf(skeleton, bone);
    const float values[COMPONENTS] = {
        t.translation.x, t.translation.y, t.translation.z, t.rotation.x, t.rotation.y,
        t.rotation.z,    t.rotation.w,    t.scale.x,       t.scale.y,    t.scale.z};
    for (uint32_t c = 0; c < COMPONENTS; ++c)
    {
        v[c] = values[c];
    }
}

// The rest added at its share where a bone's total was under the
// threshold. Rare, so out of line and for size: the group loop keeps
// its registers.
MANI_NOINLINE MANI_COLD static void FillRest(float* o, const float* share,
                                             const maniSkeleton* skeleton, uint32_t first,
                                             uint32_t lanes, bool difference)
{
    for (uint32_t k = 0; k < lanes; ++k)
    {
        if (!(share[k] > 0.0f))
        {
            continue;
        }
        float rest[COMPONENTS];
        Rest(skeleton, first + k, difference, rest);
        float dot = ((o[3 * LANES + k] * rest[3] + o[4 * LANES + k] * rest[4]) +
                     o[5 * LANES + k] * rest[5]) +
                    o[6 * LANES + k] * rest[6];
        float rf = dot < 0.0f ? -share[k] : share[k];
        for (uint32_t c = 0; c < COMPONENTS; ++c)
        {
            o[c * LANES + k] += rest[c] * (c >= 3 && c < 7 ? rf : share[k]);
        }
    }
}

// The lanes nothing weighed take their rest as it is. Out of line and for
// size, as FillRest.
MANI_NOINLINE MANI_COLD static void SettleRest(float* o, const float* total,
                                               const maniSkeleton* skeleton, uint32_t first,
                                               uint32_t lanes, bool difference)
{
    for (uint32_t k = 0; k < lanes; ++k)
    {
        if (total[k] != 0.0f)
        {
            continue;
        }
        float rest[COMPONENTS];
        Rest(skeleton, first + k, difference, rest);
        for (uint32_t c = 0; c < COMPONENTS; ++c)
        {
            o[c * LANES + k] = rest[c];
        }
    }
}

// A last group's padding set to the identity: the lanes' selects inline;
// the scalar build's loop, which the size budget holds, out of line and
// for size, as it runs once a call.
#if defined(MANI_SIMD_SCALAR)
MANI_NOINLINE MANI_COLD static void Pad(float* o, uint32_t lanes)
#else
static inline void Pad(float* o, uint32_t lanes)
#endif
{
    maniBlendLanesPad(o, lanes);
}

// The padding lanes the identity, and SettleRest where a bone has
// nothing weighed.
static inline void Settle(float* o, const float* total, const maniSkeleton* skeleton,
                          uint32_t first, uint32_t lanes, bool difference)
{
    if (lanes < LANES)
    {
        Pad(o, lanes);
    }
    bool any = false;
    for (uint32_t k = 0; k < LANES; ++k)
    {
        any |= total[k] == 0.0f;
    }
    if (any)
    {
        SettleRest(o, total, skeleton, first, lanes, difference);
    }
}

// Each bone's total over the layers (from the weights alone, so known
// before any pose is read), the reciprocal the weights' shares take (of
// the threshold where the total is under it), and the rest's share of
// the shortfall; whether any bone takes a share.
MANI_NODISCARD static bool Shares(const maniBlendLayer* layers, uint32_t count, uint32_t first,
                                  uint32_t lanes, float threshold, float* total, float* inverse,
                                  float* share)
{
    float w[LANES];
    for (uint32_t k = 0; k < LANES; ++k)
    {
        total[k] = 0.0f;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        GroupWeights(&layers[i], first, lanes, w);
        maniBlendLanesAdd(total, w);
    }
    maniBlendLanesShares(total, threshold, inverse, share);
    // A share is +0 or positive, so a bone takes one exactly where its
    // bits are not all zero: an integer test, not eight compares.
    uint32_t bits[LANES];
    memcpy(bits, share, sizeof bits);
    uint32_t any = 0;
    for (uint32_t k = 0; k < LANES; ++k)
    {
        any |= bits[k];
    }
    return any != 0;
}

maniResult maniSkeleton_BlendPoses(const maniSkeleton* skeleton, const maniBlendLayer* layers,
                                   uint32_t count, float threshold, maniPose* poseOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = maniBlendPosesIn(skeleton, layers, count, threshold, poseOut, NULL);
    maniFloatEnvLeave(env);
    return result;
}

// One group of bones blended into o: each layer at its weights times the
// bones' reciprocals, the rest filled in where a total is under the
// threshold, rotations normalized, unweighted and padding lanes settled.
FORCE_INLINE static void BlendGroup(const maniSkeleton* skeleton, const maniBlendLayer* layers,
                                    uint32_t count, uint32_t first, uint32_t lanes, bool difference,
                                    const float* total, const float* inverse, const float* share,
                                    bool fill, float* o)
{
    float w[LANES];
    bool started = false;
    for (uint32_t i = 0; i < count; ++i)
    {
        if (layers[i].weight == 0.0f)
        {
            continue;
        }
        GroupWeights(&layers[i], first, lanes, w);
        maniBlendLanesScale(w, inverse);
        maniBlendLanesAccumulate(o, maniPoseLocalsRead(layers[i].pose) + (size_t)first * COMPONENTS,
                                 w, !started);
        started = true;
    }
    if (started)
    {
        if (fill)
        {
            FillRest(o, share, skeleton, first, lanes, difference);
        }
        maniBlendLanesNormalize(o);
    }
    Settle(o, total, skeleton, first, lanes, difference);
}

// The public call's worker as well as the graph's.
MANI_NOINLINE maniResult maniBlendPosesIn(const maniSkeleton* skeleton,
                                          const maniBlendLayer* layers, uint32_t count,
                                          float threshold, maniPose* out, const uint8_t* groups)
{
    bool difference = false;
    if (!Valid(skeleton, layers, count, threshold, out, &difference))
    {
        return mani_errorInvalid;
    }
    // Without bone weights every group's totals, reciprocals and shares
    // are the same (a group's padding lanes take the layers' weights too).
    bool uniform = true;
    for (uint32_t i = 0; i < count; ++i)
    {
        uniform = uniform && layers[i].boneWeights == NULL;
    }
    // The first group's, which serve every group without bone weights.
    float total[LANES];
    float inverse[LANES];
    float share[LANES];
    uint32_t bones = skeleton->boneCount;
    bool fill =
        Shares(layers, count, 0, bones < LANES ? bones : LANES, threshold, total, inverse, share);
    float* locals = maniPoseLocals(out);
    for (uint32_t first = 0; first < bones; first += LANES)
    {
        if (groups != NULL && groups[first / LANES] == 0)
        {
            continue;
        }
        uint32_t lanes = bones - first < LANES ? bones - first : LANES;
        if (!uniform && first > 0)
        {
            fill = Shares(layers, count, first, lanes, threshold, total, inverse, share);
        }
        BlendGroup(skeleton, layers, count, first, lanes, difference, total, inverse, share, fill,
                   locals + (size_t)first * COMPONENTS);
    }
    maniPoseSetKind(out, difference);
    maniPoseMarkStale(out);
    return mani_success;
}
