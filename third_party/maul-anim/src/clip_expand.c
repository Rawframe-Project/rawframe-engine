// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What every sample of a compressed clip shares, in a pose's group layout
// for the forward cursor's lanes: the constants placed at their bones,
// the channels the clip leaves at rest, and the masks of the animated
// ones, which the decoder writes (maniDecodeCompressedSample).

#include "bytes.h"
#include "clip_codec.h"
#include "clip_file.h"
#include "clip_lanes.h"
#include "clip_view.h"
#include "invariant.h"
#include "pose_memory.h"

#include "maul-anim/clip.h"
#include "maul-anim/pose.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#if defined(MANI_CLIP_LANES)
static float LoadF32(const uint8_t* p)
{
    float v = 0.0f;
    memcpy(&v, p, sizeof v);
    return v;
}

// The lanes past the last bone: the identity, never interpolated.
static void HeldPadding(uint32_t bones, float* groups, float* masks)
{
    static const float kIdentity[MANI_POSE_COMPONENTS] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                          0.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    for (uint32_t bone = bones; bone % MANI_POSE_GROUP_BONES != 0; ++bone)
    {
        maniPoseSlotPut(maniPoseSlot(groups, bone), 0, kIdentity, MANI_POSE_COMPONENTS);
        for (uint32_t c = 0; c < 3; ++c)
        {
            masks[(size_t)(bone / MANI_POSE_GROUP_BONES) * 3 * MANI_POSE_GROUP_BONES +
                  c * MANI_POSE_GROUP_BONES + bone % MANI_POSE_GROUP_BONES] = 0.0f;
        }
    }
}

static float* MaskOf(float* masks, uint32_t bone, uint32_t channel)
{
    return masks + (size_t)(bone / MANI_POSE_GROUP_BONES) * 3 * MANI_POSE_GROUP_BONES +
           channel * MANI_POSE_GROUP_BONES + bone % MANI_POSE_GROUP_BONES;
}

// The masks of a clip's channels: all bits set for an animated one.
static void Masks(const maniClip* clip, float* masks)
{
    uint32_t bones = clip->skeletonBoneCount;
    for (uint32_t bone = 0; bone < bones; ++bone)
    {
        for (uint32_t c = 0; c < 3; ++c)
        {
            *MaskOf(masks, bone, c) = 0.0f;
        }
    }
    const uint8_t* lanes = maniCompressedLanes(clip);
    uint32_t all = UINT32_MAX;
    for (uint32_t kind = 0; kind < maniClipKinds; ++kind)
    {
        lanes += 2 * (size_t)clip->constantKinds[kind];
        for (uint32_t i = 0; i < clip->animatedKinds[kind]; ++i, lanes += 2)
        {
            memcpy(MaskOf(masks, maniCompressedLaneBone(lanes, bones), maniClipKindChannel(kind)),
                   &all, sizeof all);
        }
    }
}

// Every channel but the animated ones at rest, as the walk writes it.
static void Rests(const maniClip* clip, const maniSkeleton* skeleton, float* groups, float* masks)
{
    bool identity = clip->additive != maniAdditiveNone;
    for (uint32_t bone = 0; bone < clip->skeletonBoneCount; ++bone)
    {
        for (uint32_t c = 0; c < 3; ++c)
        {
            uint32_t animated = 0;
            memcpy(&animated, MaskOf(masks, bone, c), sizeof animated);
            if (animated == 0)
            {
                maniSlotRest(maniPoseSlot(groups, bone), skeleton, bone, c, identity);
            }
        }
    }
}

// The rests, then the constants over theirs, as the file holds them (a
// constant is held as a sample is: clip_file.h); the padding lanes the
// identity. In masks (three rows of eight a group: translation, rotation,
// scale) all bits set where the walk interpolates the channel, clear
// where it writes the held value.
void maniLayCompressedClip(const maniClip* clip, const maniSkeleton* skeleton, float* groups,
                           float* masks)
{
    uint32_t bones = clip->skeletonBoneCount;
    Masks(clip, masks);
    Rests(clip, skeleton, groups, masks);
    const uint8_t* constant = maniClipSection(clip, maniClipTagConstants);
    const uint8_t* lanes = maniCompressedLanes(clip);
    for (uint32_t kind = 0; kind < maniClipKinds; ++kind)
    {
        uint32_t channel = maniClipKindChannel(kind);
        uint32_t width = channel == 1 ? 4 : 3;
        for (uint32_t i = 0; i < clip->constantKinds[kind]; ++i, lanes += 2)
        {
            float v[4];
            for (uint32_t k = 0; k < width; ++k, constant += 4)
            {
                v[k] = LoadF32(constant);
            }
            maniPoseSlotPut(maniPoseSlot(groups, maniCompressedLaneBone(lanes, bones)),
                            maniChannelFirst(channel), v, width);
        }
        lanes += 2 * (size_t)clip->animatedKinds[kind];
    }
    MANI_ASSERT(constant == maniClipSection(clip, maniClipTagConstants) +
                                maniCompressedConstantChannelBytes(clip));
    HeldPadding(bones, groups, masks);
}
#endif
