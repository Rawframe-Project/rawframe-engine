// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The forward cursor: two cached samples of a compressed clip, decoded
// once and interpolated by the sampler's own code, so its poses are
// random access's bits. Bound to a clip by identity and address, as ACL's
// context binds by a hash. On a vector backend, in memory large enough,
// the bones' samples are held in the pose's groups instead, and a pose is
// one interpolation a group (clip_lanes.h).

#include "clip_lanes.h"
#include "clip_view.h"
#include "fpenv.h"
#include "pose_memory.h"

#include "maul-anim/clip.h"
#include "maul-anim/pose.h"

#include <stddef.h>
#include <stdint.h>

#define CURSOR_TAG 0x63727372u
#define NO_SAMPLE  UINT32_MAX

struct maniClipCursor
{
    uint64_t identity;
    const maniClip* clip;
    uint32_t tag;
    // The floats the cursor can hold, and the decoded floats of one sample
    // for the clip. It holds two decoded samples; or on a vector backend,
    // in memory large enough, the two samples' float tracks, then their
    // bones in the pose's groups and the groups' masks.
    uint32_t capacity;
    uint32_t floats;
    // The clip's bones, which size the samples held in groups.
    uint32_t bones;
    uint32_t samples[2];
    // The clip's animated float tracks, after which the groups begin.
    uint32_t floatTracks;
    // Not 0 once a slot's groups hold the clip's rests and constants.
    uint16_t laid[2];
    float values[];
};

#define GROUP_FLOATS (MANI_POSE_GROUP_BONES * MANI_POSE_COMPONENTS)
#define MASK_FLOATS  (MANI_POSE_GROUP_BONES * 3)

#if defined(MANI_CLIP_LANES)
// A clip's pose groups.
static size_t Groups(const maniClip* clip)
{
    return ((size_t)clip->skeletonBoneCount + MANI_POSE_GROUP_BONES - 1) / MANI_POSE_GROUP_BONES;
}
#endif

static size_t CacheFloats(const maniClip* clip)
{
    return clip->compressed ? maniCompressedSampleFloats(clip) : 0;
}

// The floats held for a clip: two decoded samples, or on a vector
// backend, when grouped, the two samples' float tracks, two samples in
// groups and the masks: never less, as a bone takes 23 floats of a group's
// and at most 20 decoded.
static size_t HeldFloats(const maniClip* clip, size_t floats, bool grouped)
{
#if defined(MANI_CLIP_LANES)
    if (grouped && floats > 0)
    {
        return 2 * (size_t)clip->animatedFloats + Groups(clip) * (2 * GROUP_FLOATS + MASK_FLOATS);
    }
#else
    (void)clip;
    (void)grouped;
#endif
    return 2 * floats;
}

size_t maniClip_GetCursorSize(const maniClip* clip)
{
    if (!maniClipValid(clip))
    {
        return 0;
    }
    return offsetof(maniClipCursor, values) +
           HeldFloats(clip, CacheFloats(clip), true) * sizeof(float);
}

maniResult maniInitClipCursor(void* memory, size_t size, maniClipCursor** cursorOut)
{
    if (memory == NULL || cursorOut == NULL || (uintptr_t)memory % MANI_CLIP_CURSOR_ALIGNMENT != 0)
    {
        return mani_errorInvalid;
    }
    size_t header = offsetof(maniClipCursor, values);
    if (size < header)
    {
        return mani_errorCapacity;
    }
    size_t floats = (size - header) / sizeof(float);
    maniClipCursor* cursor = memory;
    *cursor = (maniClipCursor){
        .tag = CURSOR_TAG,
        .capacity = floats < UINT32_MAX ? (uint32_t)floats : UINT32_MAX,
        .samples = {NO_SAMPLE, NO_SAMPLE},
    };
    *cursorOut = cursor;
    return mani_success;
}

// The cursor bound to the clip: false when it is too small for it. The
// shape is compared too, so even a crafted clip whose identity collides
// at the same address cannot make it read past its memory.
MANI_NODISCARD static bool Bind(maniClipCursor* cursor, const maniClip* clip)
{
    size_t floats = CacheFloats(clip);
    if (cursor->clip == clip && cursor->identity == clip->identity && cursor->floats == floats &&
        cursor->bones == clip->skeletonBoneCount && cursor->floatTracks == clip->animatedFloats)
    {
        return true;
    }
    if (HeldFloats(clip, floats, false) > cursor->capacity)
    {
        return false;
    }
    cursor->clip = clip;
    cursor->identity = clip->identity;
    cursor->floats = (uint32_t)floats;
    cursor->bones = clip->skeletonBoneCount;
    cursor->floatTracks = clip->animatedFloats;
    cursor->samples[0] = NO_SAMPLE;
    cursor->samples[1] = NO_SAMPLE;
    cursor->laid[0] = 0;
    cursor->laid[1] = 0;
    return true;
}

// The slot holding a sample, or 2.
static uint32_t SlotOf(const maniClipCursor* cursor, uint32_t sample)
{
    return cursor->samples[0] == sample ? 0 : cursor->samples[1] == sample ? 1 : 2;
}

// Where a slot's groups begin, or NULL for a cursor that holds none for
// its clip: on the scalar backend, or in memory too small for them, which
// keeps the decoded samples alone.
static float* GroupsOf(maniClipCursor* cursor, const maniClip* clip, uint32_t slot)
{
#if defined(MANI_CLIP_LANES)
    if (cursor->floats > 0 && HeldFloats(clip, cursor->floats, true) <= cursor->capacity)
    {
        return cursor->values + 2 * (size_t)clip->animatedFloats +
               slot * Groups(clip) * GROUP_FLOATS;
    }
#endif
    (void)cursor;
    (void)clip;
    (void)slot;
    return NULL;
}

// A sample decoded into a slot.
static void Decode(maniClipCursor* cursor, const maniClip* clip, uint32_t sample, uint32_t slot)
{
    float* groups = GroupsOf(cursor, clip, slot);
    size_t floats = groups != NULL ? clip->animatedFloats : cursor->floats;
    maniDecodeCompressedSample(clip, sample, groups, cursor->values + slot * floats);
    cursor->samples[slot] = sample;
}

// The pair's two samples decoded into slots, reusing either held; the
// slots, and the pair's caches: its float tracks', and without groups its
// bones'.
static void Load(maniClipCursor* cursor, const maniClip* clip, maniClipPair* pair,
                 uint32_t slots[2])
{
    slots[0] = 0;
    slots[1] = 0;
    if (!clip->compressed)
    {
        return;
    }
    uint32_t a = SlotOf(cursor, pair->first);
    uint32_t b = SlotOf(cursor, pair->second);
    if (a == 2)
    {
        a = b == 0 ? 1 : 0;
        Decode(cursor, clip, pair->first, a);
    }
    if (b == 2)
    {
        b = pair->second == pair->first ? a : 1 - a;
        if (b != a)
        {
            Decode(cursor, clip, pair->second, b);
        }
    }
    slots[0] = a;
    slots[1] = b;
    if (GroupsOf(cursor, clip, 0) != NULL)
    {
        pair->floatsA = cursor->values + (size_t)a * clip->animatedFloats;
        pair->floatsB = cursor->values + (size_t)b * clip->animatedFloats;
        return;
    }
    size_t channels = (size_t)cursor->floats - clip->animatedFloats;
    pair->cacheA = cursor->values + (size_t)a * cursor->floats;
    pair->cacheB = cursor->values + (size_t)b * cursor->floats;
    pair->floatsA = pair->cacheA + channels;
    pair->floatsB = pair->cacheB + channels;
}

MANI_NODISCARD static bool Valid(const maniClipCursor* cursor)
{
    return cursor != NULL && cursor->tag == CURSOR_TAG;
}

#if defined(MANI_CLIP_LANES)
// One interpolation a group of the pair's samples into the pose. The
// rests and the constants join a slot's groups the first time a pose is
// made from it and stay for the clip's other samples: every skeleton the
// clip fits has its identity, which covers the rests.
static void Lanes(maniClipCursor* cursor, const maniClip* clip, const maniSkeleton* skeleton,
                  const uint32_t slots[2], float alpha, maniPose* pose)
{
    size_t held = Groups(clip) * GROUP_FLOATS;
    float* groups = GroupsOf(cursor, clip, 0);
    float* masks = groups + 2 * held;
    for (uint32_t slot = 0; slot < 2; ++slot)
    {
        if (cursor->samples[slot] != NO_SAMPLE && cursor->laid[slot] == 0)
        {
            maniLayCompressedClip(clip, skeleton, groups + slot * held, masks);
            cursor->laid[slot] = 1;
        }
    }
    const float* a = groups + slots[0] * held;
    const float* b = groups + slots[1] * held;
    float* locals = maniPoseLocals(pose);
    for (size_t g = 0; g < Groups(clip); ++g)
    {
        maniClipLanesInterpolate(a + g * GROUP_FLOATS, b + g * GROUP_FLOATS,
                                 masks + g * MASK_FLOATS, alpha, locals + g * GROUP_FLOATS);
    }
    maniPoseMarkStale(pose);
    maniPoseSetKind(pose, clip->additive != maniAdditiveNone);
}
#endif

MANI_NOINLINE maniResult maniSampleClipCursorEntered(maniClipCursor* cursor, const maniClip* clip,
                                                     const maniSkeleton* skeleton, float time,
                                                     maniPose* pose)
{
    if (!Valid(cursor) || !maniClipFits(clip, skeleton, pose))
    {
        return mani_errorInvalid;
    }
    if (!Bind(cursor, clip))
    {
        return mani_errorCapacity;
    }
    maniClipPair pair = maniClipLocate(clip, time);
    uint32_t slots[2];
    Load(cursor, clip, &pair, slots);
#if defined(MANI_CLIP_LANES)
    // The groups when the memory holds them for this clip,
    // else the decoded samples alone, walked: the same bits either way.
    if (clip->compressed && GroupsOf(cursor, clip, 0) != NULL)
    {
        Lanes(cursor, clip, skeleton, slots, pair.alpha, pose);
        return mani_success;
    }
#endif
    maniSampleClipPair(clip, skeleton, &pair, NULL, pose);
    return mani_success;
}

maniResult maniClipCursor_Sample(maniClipCursor* cursor, const maniClip* clip,
                                 const maniSkeleton* skeleton, float time, maniPose* poseOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = maniSampleClipCursorEntered(cursor, clip, skeleton, time, poseOut);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult SampleClipFloatsCursorWork(maniClipCursor* cursor,
                                                           const maniClip* clip, float time,
                                                           float* values, uint32_t capacity,
                                                           uint32_t* countOut)
{
    if (!Valid(cursor) || !maniClipValid(clip) || (values == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    if (countOut != NULL)
    {
        *countOut = clip->floatTrackCount;
    }
    if (capacity < clip->floatTrackCount || !Bind(cursor, clip))
    {
        return mani_errorCapacity;
    }
    maniClipPair pair = maniClipLocate(clip, time);
    uint32_t slots[2];
    Load(cursor, clip, &pair, slots);
    maniSampleClipPairFloats(clip, &pair, values);
    return mani_success;
}

maniResult maniClipCursor_SampleFloats(maniClipCursor* cursor, const maniClip* clip, float time,
                                       float* valuesOut, uint32_t capacity, uint32_t* countOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result =
        SampleClipFloatsCursorWork(cursor, clip, time, valuesOut, capacity, countOut);
    maniFloatEnvLeave(env);
    return result;
}

size_t maniClip_GetCursorCompactSize(const maniClip* clip)
{
#if defined(MANI_CLIP_LANES)
    if (!maniClipValid(clip))
    {
        return 0;
    }
    return offsetof(maniClipCursor, values) +
           HeldFloats(clip, CacheFloats(clip), false) * sizeof(float);
#else
    // The scalar backend holds no groups: the one size.
    return maniClip_GetCursorSize(clip);
#endif
}
