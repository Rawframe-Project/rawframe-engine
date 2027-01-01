// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2021 Daniel Holden (Motion-Matching)
//
// Building a motion database: the source checked, every
// entry's frames sampled (match_sample), each channel normalized as
// Holden's reference does (the mean per feature, the scale the mean of
// the features' standard deviations over the channel's weight; both in
// binary64 over the frames in order, stored in binary32), the search
// tree ordered and laid out from the normalized features (match_tree),
// and the file written.
//
// Altered from Holden's Motion-Matching (database.h) in one part.
// His: the normalization of a channel.
// Ours: the rest of the builder.
// His license is in LICENSES/MIT-motion-matching.txt.

#include "allocator.h"
#include "builder.h"
#include "bytes.h"
#include "container.h"
#include "fpenv.h"
#include "invariant.h"
#include "match_file.h"
#include "match_sample.h"
#include "match_tree.h"
#include "mirror_view.h"
#include "skeleton_view.h"
#include "text.h"

#include "maul-anim/build.h"
#include "maul-anim/clip.h"
#include "maul-anim/match.h"
#include "maul-anim/matchbuild.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static maniBuildResult Result(maniResult result, maniBuildReason reason, uint32_t item,
                              uint32_t other)
{
    return (maniBuildResult){result, reason, item, other};
}

static const maniBuildResult kOk = {mani_success, maniBuildReasonNone, 0, 0};

static maniBuildResult Refuse(maniBuildReason reason, uint32_t item, uint32_t other)
{
    return Result(mani_errorInvalid, reason, item, other);
}

static maniBuildResult PastLimit(maniBuildReason reason, uint32_t item, uint32_t other)
{
    return Result(mani_errorLimit, reason, item, other);
}

// The totals a valid source gives.
typedef struct Totals
{
    uint32_t frames;
    uint32_t features;
    uint32_t times;
    uint32_t names;
    uint32_t leaf;
    uint32_t nodes;
} Totals;

// Whether a channel passes a bound: more than MANI_MAX_MATCH_TIMES
// times, or a finite time past MANI_MAX_MATCH_REACH.
MANI_NODISCARD static bool ChannelPast(const maniMatchChannelSource* c)
{
    if (c->timeCount > MANI_MAX_MATCH_TIMES ||
        (c->kind == maniMatchFloatTrack && maniNamePastLimit(c->trackLength)))
    {
        return true;
    }
    for (uint32_t k = 0; c->times != NULL && k < c->timeCount; ++k)
    {
        if (isfinite(c->times[k]) && fabsf(c->times[k]) > MANI_MAX_MATCH_REACH)
        {
            return true;
        }
    }
    return false;
}

// A channel within its bounds (ChannelPast refused the rest).
MANI_NODISCARD static bool ChannelValid(const maniMotionDatabaseSource* s,
                                        const maniMatchChannelSource* c)
{
    uint32_t bones = maniSkeleton_GetBoneCount(s->skeleton);
    bool bone = (uint32_t)c->kind <= maniMatchBoneFacing;
    bool track = c->kind == maniMatchFloatTrack;
    if ((uint32_t)c->kind > maniMatchFloatTrack || (bone && c->bone >= bones) ||
        (c->kind == maniMatchBoneFacing && (uint32_t)c->axis > maniMatchAxisNegativeZ) ||
        c->timeCount < 1 || c->times == NULL || !(c->weight > 0.0f && c->weight < HUGE_VALF))
    {
        return false;
    }
    for (uint32_t k = 0; k < c->timeCount; ++k)
    {
        if (!isfinite(c->times[k]))
        {
            return false;
        }
    }
    return !track || (c->track != NULL && c->trackLength > 0 &&
                      maniValidUtf8((const uint8_t*)c->track, c->trackLength));
}

MANI_NODISCARD static bool EntryValid(const maniMotionDatabaseSource* s,
                                      const maniMatchEntrySource* e)
{
    if (e->clip >= s->clipCount || e->flags > MANI_MATCH_ENTRY_FLAGS)
    {
        return false;
    }
    bool loop = (e->flags & maniMatchEntryLoop) != 0;
    float duration = maniClip_GetDuration(s->clips[e->clip]);
    return e->start >= 0.0f && e->end <= duration &&
           (loop ? e->end > e->start : e->end >= e->start) && fabsf(e->costBias) < HUGE_VALF;
}

static maniBuildResult CheckClips(const maniMotionDatabaseSource* s)
{
    uint64_t skeleton = maniSkeleton_GetIdentity(s->skeleton);
    for (uint32_t i = 0; i < s->clipCount; ++i)
    {
        const maniClip* clip = s->clips[i];
        if (maniClip_GetSkeletonIdentity(clip) != skeleton ||
            maniClip_GetAdditiveBasis(clip) != maniAdditiveNone)
        {
            return Refuse(maniBuildReasonJoint, i, 0);
        }
    }
    return kOk;
}

// The float track a channel reads in an entry's clip: the one of its
// name, or of the name the map pairs it with for a mirrored entry;
// MANI_NO_TRACK when the clip has none.
static uint32_t TrackOf(const maniMotionDatabaseSource* s, const maniMatchChannelSource* ch,
                        const maniMatchEntrySource* e)
{
    size_t length = ch->trackLength;
    const char* name = ch->track;
    if ((e->flags & maniMatchEntryMirrored) != 0)
    {
        name = maniMirrorMap_MirrorName(s->mirrorMap, name, length, &length);
    }
    return maniClip_FindFloatTrack(s->clips[e->clip], name, length);
}

static maniBuildResult CheckChannels(const maniMotionDatabaseSource* s, Totals* t)
{
    // Channels may name one track, so the names' total can pass the 32
    // bits the file's offsets have; it is taken before any name is read.
    // A name past MANI_MAX_NAME_BYTES is left to its channel's bound.
    uint64_t names = 0;
    for (uint32_t c = 0; c < s->channelCount; ++c)
    {
        const maniMatchChannelSource* ch = &s->channels[c];
        bool counted = ch->kind == maniMatchFloatTrack && !maniNamePastLimit(ch->trackLength);
        names += counted ? ch->trackLength : 0u;
    }
    if (names > UINT32_MAX)
    {
        return Refuse(maniBuildReasonCount, 0, 0);
    }
    uint64_t features = 0;
    for (uint32_t c = 0; c < s->channelCount; ++c)
    {
        const maniMatchChannelSource* ch = &s->channels[c];
        if (ChannelPast(ch))
        {
            return PastLimit(maniBuildReasonChannel, c, 0);
        }
        if (!ChannelValid(s, ch))
        {
            return Refuse(maniBuildReasonChannel, c, 0);
        }
        features += (uint64_t)maniMatchChannelWidth(ch->kind) * ch->timeCount;
        t->times += ch->timeCount;
        for (uint32_t e = 0; ch->kind == maniMatchFloatTrack && e < s->entryCount; ++e)
        {
            if (TrackOf(s, ch, &s->entries[e]) == MANI_NO_TRACK)
            {
                return Refuse(maniBuildReasonMissingTrack, c, e);
            }
        }
    }
    if (features > MANI_MAX_MATCH_FEATURES)
    {
        return PastLimit(maniBuildReasonCount, 0, 0);
    }
    t->features = (uint32_t)features;
    t->names = (uint32_t)names;
    return kOk;
}

static maniBuildResult CheckEntries(const maniMotionDatabaseSource* s, Totals* t)
{
    uint64_t frames = 0;
    for (uint32_t e = 0; e < s->entryCount; ++e)
    {
        const maniMatchEntrySource* entry = &s->entries[e];
        if (!EntryValid(s, entry))
        {
            return Refuse(maniBuildReasonEntry, e, 0);
        }
        if ((entry->flags & maniMatchEntryMirrored) != 0 && s->mirrorMap == NULL)
        {
            return Refuse(maniBuildReasonMirrorDatabase, e, 0);
        }
        uint32_t n = 0;
        // An entry too long for a count is past MANI_MAX_MATCH_FRAMES.
        if (!maniMatchEntryFrames(entry->start, entry->end, s->sampleRate,
                                  (entry->flags & maniMatchEntryLoop) != 0, &n))
        {
            return PastLimit(maniBuildReasonCount, 0, 0);
        }
        frames += n;
    }
    if (frames > MANI_MAX_MATCH_FRAMES)
    {
        return PastLimit(maniBuildReasonCount, 0, 0);
    }
    t->frames = (uint32_t)frames;
    return kOk;
}

static maniBuildResult Check(const maniMotionDatabaseSource* s, Totals* t)
{
    if (s->sampleRate > MANI_MAX_MATCH_RATE)
    {
        return PastLimit(maniBuildReasonTiming, 0, 0);
    }
    if (!(s->sampleRate > 0.0f))
    {
        return Refuse(maniBuildReasonTiming, 0, 0);
    }
    if ((uint32_t)s->up > maniMatchAxisNegativeZ || (uint32_t)s->forward > maniMatchAxisNegativeZ ||
        s->up % 3 == s->forward % 3)
    {
        return Refuse(maniBuildReasonOption, 0, 0);
    }
    t->leaf = s->leafFrames != 0 ? s->leafFrames : MANI_MATCH_DEFAULT_LEAF;
    if (!maniMatchLeafValid(t->leaf))
    {
        return Refuse(maniBuildReasonOption, 1, 0);
    }
    if (s->clipCount > MANI_MAX_MATCH_CLIPS || s->channelCount > MANI_MAX_MATCH_CHANNELS ||
        s->entryCount > MANI_MAX_MATCH_ENTRIES)
    {
        return PastLimit(maniBuildReasonCount, 0, 0);
    }
    if (s->clipCount < 1 || s->channelCount < 1 || s->entryCount < 1)
    {
        return Refuse(maniBuildReasonCount, 0, 0);
    }
    const maniMirrorMap* map = s->mirrorMap;
    if (map != NULL && (!maniMirrorMapValid(map) ||
                        map->skeletonIdentity != maniSkeleton_GetIdentity(s->skeleton) ||
                        map->boneCount != maniSkeleton_GetBoneCount(s->skeleton)))
    {
        return Refuse(maniBuildReasonMirrorDatabase, 0, 0);
    }
    maniBuildResult r = CheckClips(s);
    r = r.result == mani_success ? CheckEntries(s, t) : r;
    r = r.result == mani_success ? CheckChannels(s, t) : r;
    t->nodes = r.result == mani_success ? maniMatchNodeCount(t->frames, t->leaf) : 0;
    return r;
}

// What building holds: the raw then normalized features, the
// normalization, the tree's order with what sorting it takes, each
// frame's entry and each entry's bias, the sections laid out from the
// order, and the sampler's pose, floats and tracks.
typedef struct Work
{
    const maniMotionDatabaseSource* source;
    const maniAllocator* allocator;
    Totals totals;
    float* features;
    float* normalization;
    uint32_t* order;
    uint64_t* keys;
    uint32_t* sorted;
    uint32_t* scratch;
    uint32_t* entryOf;
    float* biases;
    float* treeFeatures;
    float* boxes;
    uint8_t* nodes;
    uint8_t* positions;
    uint8_t* places;
    void* poseMemory;
    size_t poseSize;
    float* floats;
    uint32_t floatCapacity;
    uint32_t reserved;
    uint32_t* tracks;
    size_t featureFloats;
    size_t boxFloats;
} Work;

static void Release(Work* w)
{
    const maniAllocator* a = w->allocator;
    maniRelease(a, w->features, w->featureFloats, sizeof(float), 8);
    maniRelease(a, w->normalization, 2 * (size_t)w->totals.features, sizeof(float), 8);
    size_t frames = (size_t)w->totals.frames;
    maniRelease(a, w->order, frames, sizeof(uint32_t), 4);
    maniRelease(a, w->keys, frames, sizeof(uint64_t), 8);
    maniRelease(a, w->sorted, frames, sizeof(uint32_t), 4);
    maniRelease(a, w->scratch, frames, sizeof(uint32_t), 4);
    maniRelease(a, w->entryOf, frames, sizeof(uint32_t), 4);
    maniRelease(a, w->biases, w->source->entryCount, sizeof(float), 4);
    maniRelease(a, w->treeFeatures, w->featureFloats, sizeof(float), 8);
    maniRelease(a, w->boxes, w->boxFloats, sizeof(float), 8);
    maniRelease(a, w->nodes, (size_t)w->totals.nodes * MANI_MATCH_NODE_SIZE, 1, 8);
    maniRelease(a, w->positions, frames * MANI_MATCH_POSITION_SIZE, 1, 8);
    maniRelease(a, w->places, frames * 4, 1, 8);
    maniRelease(a, w->poseMemory, w->poseSize + MANI_POSE_ALIGNMENT, 1, 8);
    maniRelease(a, w->floats, w->floatCapacity + 1, sizeof(float), 4);
    maniRelease(a, w->tracks, (size_t)w->source->channelCount * w->source->entryCount + 1,
                sizeof(uint32_t), 4);
}

MANI_NODISCARD static bool Allocate(Work* w)
{
    const maniMotionDatabaseSource* s = w->source;
    const maniAllocator* a = w->allocator;
    uint64_t features = (uint64_t)w->totals.frames * w->totals.features;
    uint64_t boxes = 2 * (uint64_t)w->totals.nodes * w->totals.features;
    if (features > SIZE_MAX / sizeof(float) / 4 || boxes > SIZE_MAX / sizeof(float) / 4)
    {
        return false;
    }
    w->featureFloats = (size_t)features;
    w->boxFloats = (size_t)boxes;
    size_t frames = (size_t)w->totals.frames;
    for (uint32_t i = 0; i < s->clipCount; ++i)
    {
        uint32_t count = maniClip_GetFloatTrackCount(s->clips[i]);
        w->floatCapacity = count > w->floatCapacity ? count : w->floatCapacity;
    }
    w->poseSize = maniSkeleton_GetPoseSize(s->skeleton);
    w->features = maniAllocate(a, w->featureFloats, sizeof(float), 8);
    w->normalization = maniAllocate(a, 2 * (size_t)w->totals.features, sizeof(float), 8);
    w->order = maniAllocate(a, frames, sizeof(uint32_t), 4);
    w->keys = maniAllocate(a, frames, sizeof(uint64_t), 8);
    w->sorted = maniAllocate(a, frames, sizeof(uint32_t), 4);
    w->scratch = maniAllocate(a, frames, sizeof(uint32_t), 4);
    w->entryOf = maniAllocate(a, frames, sizeof(uint32_t), 4);
    w->biases = maniAllocate(a, s->entryCount, sizeof(float), 4);
    w->treeFeatures = maniAllocate(a, w->featureFloats, sizeof(float), 8);
    w->boxes = maniAllocate(a, w->boxFloats, sizeof(float), 8);
    w->nodes = maniAllocate(a, (size_t)w->totals.nodes * MANI_MATCH_NODE_SIZE, 1, 8);
    w->positions = maniAllocate(a, frames * MANI_MATCH_POSITION_SIZE, 1, 8);
    w->places = maniAllocate(a, frames * 4, 1, 8);
    // A pose wants 32 bytes' alignment, past what an allocator promises
    // (8): aligned by hand within the slack.
    w->poseMemory = maniAllocate(a, w->poseSize + MANI_POSE_ALIGNMENT, 1, 8);
    w->floats = maniAllocate(a, w->floatCapacity + 1, sizeof(float), 4);
    w->tracks = maniAllocate(a, (size_t)s->channelCount * s->entryCount + 1, sizeof(uint32_t), 4);
    bool tree = w->order != NULL && w->keys != NULL && w->sorted != NULL && w->scratch != NULL &&
                w->entryOf != NULL && w->biases != NULL && w->treeFeatures != NULL &&
                w->boxes != NULL && w->nodes != NULL && w->positions != NULL && w->places != NULL;
    return tree && w->features != NULL && w->normalization != NULL && w->poseMemory != NULL &&
           w->floats != NULL && w->tracks != NULL;
}

// Every frame's raw features, entry by entry.
MANI_NODISCARD static bool Sample(Work* w)
{
    const maniMotionDatabaseSource* s = w->source;
    maniPose* pose = NULL;
    uint8_t* memory = w->poseMemory;
    memory += (MANI_POSE_ALIGNMENT - (uintptr_t)memory % MANI_POSE_ALIGNMENT) % MANI_POSE_ALIGNMENT;
    if (maniInitPose(s->skeleton, memory, w->poseSize, &pose) != mani_success)
    {
        return false;
    }
    for (uint32_t c = 0; c < s->channelCount; ++c)
    {
        const maniMatchChannelSource* ch = &s->channels[c];
        for (uint32_t e = 0; e < s->entryCount; ++e)
        {
            w->tracks[(size_t)c * s->entryCount + e] =
                ch->kind == maniMatchFloatTrack ? TrackOf(s, ch, &s->entries[e]) : UINT32_MAX;
        }
    }
    maniMatchSampler sampler = {s, pose, w->floats, w->floatCapacity, 0.0f, false, NULL, w->tracks};
    float* out = w->features;
    bool ok = true;
    for (uint32_t e = 0; e < s->entryCount && ok; ++e)
    {
        const maniMatchEntrySource* entry = &s->entries[e];
        uint32_t frames = 0;
        bool held = maniMatchEntryFrames(entry->start, entry->end, s->sampleRate,
                                         (entry->flags & maniMatchEntryLoop) != 0, &frames);
        MANI_ASSERT(held);
        (void)held;
        for (uint32_t k = 0; k < frames && ok; ++k)
        {
            float t = maniMatchFrameTime(entry->start, k, s->sampleRate);
            ok = maniMatchSampleFrame(&sampler, e, t, out);
            out += w->totals.features;
        }
    }
    return ok;
}

// Channel c's features from first, width wide: offset and scale, then
// normalized in place; false when they never vary.
MANI_NODISCARD static bool Normalize(Work* w, uint32_t first, uint32_t width, float weight)
{
    uint32_t n = w->totals.features;
    uint32_t frames = w->totals.frames;
    double spread = 0.0;
    for (uint32_t j = first; j < first + width; ++j)
    {
        double mean = 0.0;
        for (uint32_t f = 0; f < frames; ++f)
        {
            mean += (double)w->features[(size_t)f * n + j];
        }
        mean /= (double)frames;
        double variance = 0.0;
        for (uint32_t f = 0; f < frames; ++f)
        {
            double d = (double)w->features[(size_t)f * n + j] - mean;
            variance += d * d;
        }
        spread += sqrt(variance / (double)frames);
        w->normalization[j] = (float)mean;
    }
    float scale = (float)(spread / (double)width / (double)weight);
    if (!(scale > 0.0f && scale < HUGE_VALF))
    {
        return false;
    }
    for (uint32_t j = first; j < first + width; ++j)
    {
        w->normalization[n + j] = scale;
        for (uint32_t f = 0; f < frames; ++f)
        {
            float* v = &w->features[(size_t)f * n + j];
            *v = (*v - w->normalization[j]) / scale;
        }
    }
    return true;
}

// The tree over the normalized features: the order, then the sections
// laid out from it.
static void Tree(Work* w)
{
    const maniMotionDatabaseSource* s = w->source;
    uint32_t frame = 0;
    for (uint32_t e = 0; e < s->entryCount; ++e)
    {
        const maniMatchEntrySource* entry = &s->entries[e];
        uint32_t frames = 0;
        bool held = maniMatchEntryFrames(entry->start, entry->end, s->sampleRate,
                                         (entry->flags & maniMatchEntryLoop) != 0, &frames);
        MANI_ASSERT(held);
        (void)held;
        for (uint32_t k = 0; k < frames; ++k)
        {
            w->entryOf[frame++] = e;
        }
        w->biases[e] = entry->costBias;
    }
    const Totals* t = &w->totals;
    maniMatchTreeOrder(w->features, t->features, t->frames, t->leaf, w->order, w->keys, w->sorted,
                       w->scratch);
    const maniMatchTreeSource tree = {w->features, w->order,  w->entryOf, w->biases,
                                      t->features, t->frames, t->leaf,    t->nodes};
    maniMatchLayTree(&tree, w->treeFeatures, w->boxes, w->nodes, w->positions, w->places);
}

static uint8_t* LayChannels(const Work* w, uint8_t* channels, uint8_t* times, uint8_t* names)
{
    const maniMotionDatabaseSource* s = w->source;
    uint32_t time = 0;
    uint32_t feature = 0;
    uint32_t name = 0;
    for (uint32_t c = 0; c < s->channelCount; ++c)
    {
        const maniMatchChannelSource* ch = &s->channels[c];
        uint8_t* e = channels + (size_t)c * MANI_MATCH_CHANNEL_SIZE;
        uint32_t width = maniMatchChannelWidth(ch->kind) * ch->timeCount;
        bool track = ch->kind == maniMatchFloatTrack;
        const uint32_t words[7] = {(uint32_t)ch->kind,
                                   (uint32_t)ch->kind <= maniMatchBoneFacing ? ch->bone : 0u,
                                   ch->kind == maniMatchBoneFacing ? (uint32_t)ch->axis : 0u,
                                   ch->timeCount,
                                   time,
                                   feature,
                                   width};
        for (uint32_t k = 0; k < 7; ++k)
        {
            maniStoreU32(e + 4 * k, words[k]);
        }
        memcpy(e + 28, &ch->weight, 4);
        maniStoreU32(e + 32, track ? name : 0u);
        // The check took only names within MANI_MAX_NAME_BYTES.
        maniStoreU32(e + 36, track ? (uint32_t)ch->trackLength : 0u);
        memcpy(times + 4 * (size_t)time, ch->times, 4 * (size_t)ch->timeCount);
        if (track)
        {
            memcpy(names + name, ch->track, ch->trackLength);
            name += ch->trackLength;
        }
        time += ch->timeCount;
        feature += width;
    }
    return names + name;
}

static void LayEntries(const Work* w, uint8_t* entries, uint8_t* clips, uint8_t* header)
{
    const maniMotionDatabaseSource* s = w->source;
    uint32_t frame = 0;
    for (uint32_t i = 0; i < s->entryCount; ++i)
    {
        const maniMatchEntrySource* e = &s->entries[i];
        uint8_t* at = entries + (size_t)i * MANI_MATCH_ENTRY_SIZE;
        uint32_t frames = 0;
        bool held = maniMatchEntryFrames(e->start, e->end, s->sampleRate,
                                         (e->flags & maniMatchEntryLoop) != 0, &frames);
        MANI_ASSERT(held);
        (void)held;
        const float spans[3] = {e->start, e->end, e->costBias};
        maniStoreU32(at, e->clip);
        maniStoreU32(at + 4, e->flags);
        memcpy(at + 8, spans, sizeof spans);
        maniStoreU32(at + 20, e->tags);
        maniStoreU32(at + 24, frame);
        maniStoreU32(at + 28, frames);
        frame += frames;
    }
    for (uint32_t i = 0; i < s->clipCount; ++i)
    {
        maniStoreU64(clips + 8 * (size_t)i, maniClip_GetIdentity(s->clips[i]));
    }
    const Totals* t = &w->totals;
    const uint32_t counts[7] = {maniSkeleton_GetBoneCount(s->skeleton),
                                t->frames,
                                t->features,
                                s->channelCount,
                                t->times,
                                s->entryCount,
                                s->clipCount};
    maniStoreU64(header, maniSkeleton_GetIdentity(s->skeleton));
    for (uint32_t k = 0; k < 7; ++k)
    {
        maniStoreU32(header + 8 + 4 * k, counts[k]);
    }
    memcpy(header + 36, &s->sampleRate, 4);
    maniStoreU32(header + 40, s->up);
    maniStoreU32(header + 44, s->forward);
    maniStoreU32(header + 48, t->nodes);
}

// Whether an entry is mirrored: the file then keeps the map's identity.
MANI_NODISCARD static bool Mirrors(const maniMotionDatabaseSource* s)
{
    for (uint32_t e = 0; e < s->entryCount; ++e)
    {
        if ((s->entries[e].flags & maniMatchEntryMirrored) != 0)
        {
            return true;
        }
    }
    return false;
}

// The sections the work holds: the normalization and the tree's.
static void TreeSections(const Work* w, const uint8_t** data, uint64_t* lengths)
{
    const Totals* t = &w->totals;
    data[5] = (const uint8_t*)w->normalization;
    lengths[5] = 8 * (uint64_t)t->features;
    data[6] = (const uint8_t*)w->treeFeatures;
    lengths[6] = 4 * (uint64_t)w->featureFloats;
    data[7] = (const uint8_t*)w->boxes;
    lengths[7] = 4 * (uint64_t)w->boxFloats;
    data[10] = w->nodes;
    lengths[10] = (uint64_t)t->nodes * MANI_MATCH_NODE_SIZE;
    data[11] = w->positions;
    lengths[11] = (uint64_t)t->frames * MANI_MATCH_POSITION_SIZE;
    data[12] = w->places;
    lengths[12] = 4 * (uint64_t)t->frames;
}

static maniBuildResult Write(maniBuilder* builder, const Work* w)
{
    const maniMotionDatabaseSource* s = w->source;
    const Totals* t = &w->totals;
    bool mirrors = Mirrors(s);
    const uint64_t sizes[MANI_MATCH_SECTIONS] = {MANI_MATCH_HEADER_SIZE,
                                                 (uint64_t)s->channelCount *
                                                     MANI_MATCH_CHANNEL_SIZE,
                                                 4 * (uint64_t)t->times,
                                                 8 * (uint64_t)s->clipCount,
                                                 (uint64_t)s->entryCount * MANI_MATCH_ENTRY_SIZE,
                                                 0,
                                                 0,
                                                 0,
                                                 t->names,
                                                 mirrors ? 8u : 0u,
                                                 0,
                                                 0,
                                                 0,
                                                 t->leaf != MANI_MATCH_DEFAULT_LEAF ? 4u : 0u};
    uint64_t own = 0;
    for (uint32_t i = 0; i < MANI_MATCH_SECTIONS; ++i)
    {
        own += sizes[i];
    }
    // Names within 32 bits can still pass what one allocation holds where
    // size_t has 32 bits.
    uint8_t* staging =
        own < SIZE_MAX ? maniAllocate(&builder->allocator, (size_t)own + 1, 1, 8) : NULL;
    if (staging == NULL)
    {
        return Result(mani_errorCapacity, maniBuildReasonNone, 0, 0);
    }
    const uint8_t* data[MANI_MATCH_SECTIONS];
    uint64_t lengths[MANI_MATCH_SECTIONS];
    uint8_t* at = staging;
    for (uint32_t i = 0; i < MANI_MATCH_SECTIONS; ++i)
    {
        data[i] = at;
        lengths[i] = sizes[i];
        at += sizes[i];
    }
    (void)LayChannels(w, staging + sizes[0], staging + sizes[0] + sizes[1], (uint8_t*)data[8]);
    LayEntries(w, (uint8_t*)data[4], (uint8_t*)data[3], staging);
    if (mirrors)
    {
        maniStoreU64((uint8_t*)data[9], s->mirrorMap->identity);
    }
    if (sizes[13] != 0)
    {
        maniStoreU32((uint8_t*)data[13], t->leaf);
    }
    TreeSections(w, data, lengths);
    maniSectionSource sections[MANI_MATCH_SECTIONS];
    uint32_t count = 0;
    for (uint32_t i = 0; i < MANI_MATCH_SECTIONS; ++i)
    {
        if (lengths[i] > 0)
        {
            sections[count++] = (maniSectionSource){i + 1, data[i], lengths[i]};
        }
    }
    uint64_t fileSize = 0;
    uint8_t* file = NULL;
    if (maniContainerSize(sections, count, &fileSize) && fileSize <= SIZE_MAX)
    {
        file = maniAllocate(&builder->allocator, (size_t)fileSize, 1, 8);
    }
    if (file != NULL)
    {
        maniWriteContainer(file, maniKindMotionDatabase, MANI_MATCH_FORMAT_VERSION,
                           maniMatchComputeIdentity(data, lengths), sections, count);
        maniBuilderKeep(builder, maniKindMotionDatabase, file, (size_t)fileSize, NULL, 0);
    }
    maniRelease(&builder->allocator, staging, (size_t)own + 1, 1, 8);
    return file != NULL ? kOk : Result(mani_errorCapacity, maniBuildReasonNone, 0, 0);
}

static maniBuildResult Build(maniBuilder* builder, Work* w)
{
    const maniMotionDatabaseSource* s = w->source;
    if (!Allocate(w) || !Sample(w))
    {
        return Result(mani_errorCapacity, maniBuildReasonNone, 0, 0);
    }
    uint32_t first = 0;
    for (uint32_t c = 0; c < s->channelCount; ++c)
    {
        const maniMatchChannelSource* ch = &s->channels[c];
        uint32_t width = maniMatchChannelWidth(ch->kind) * ch->timeCount;
        if (!Normalize(w, first, width, ch->weight))
        {
            return Refuse(maniBuildReasonSpread, c, 0);
        }
        first += width;
    }
    Tree(w);
    return Write(builder, w);
}

static MANI_NOINLINE maniBuildResult BuildMotionDatabaseWork(maniBuilder* builder,
                                                             const maniMotionDatabaseSource* source)
{
    if (maniBuilderCalledBack(builder))
    {
        return maniBuildCalledBack();
    }
    if (builder == NULL)
    {
        return Result(mani_errorInvalid, maniBuildReasonNone, 0, 0);
    }
    bool lists = source != NULL && (source->clips != NULL || source->clipCount == 0) &&
                 (source->channels != NULL || source->channelCount == 0) &&
                 (source->entries != NULL || source->entryCount == 0);
    for (uint32_t i = 0; lists && i < source->clipCount; ++i)
    {
        lists = source->clips[i] != NULL;
    }
    if (!lists || !maniSkeletonValid(source->skeleton))
    {
        maniBuilderMisuse(builder);
        return Result(mani_errorInvalid, maniBuildReasonNone, 0, 0);
    }
    Totals totals = {0, 0, 0, 0, 0, 0};
    maniBuildResult r = Check(source, &totals);
    if (r.result != mani_success)
    {
        return r;
    }
    Work w = {.source = source, .allocator = &builder->allocator, .totals = totals};
    r = Build(builder, &w);
    Release(&w);
    return r;
}

maniBuildResult maniBuildMotionDatabase(maniBuilder* builder,
                                        const maniMotionDatabaseSource* source)
{
    uint64_t env = maniFloatEnvEnter();
    maniBuildResult result = BuildMotionDatabaseWork(builder, source);
    maniFloatEnvLeave(env);
    return result;
}
