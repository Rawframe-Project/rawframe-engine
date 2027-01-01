// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Opening a clip file and sampling it. A time maps to two samples and a
// blend factor by binary32 operations alone, so the same time samples the
// same bits everywhere and costs the same in any order.

#include "maul-anim/clip.h"

#include "bytes.h"
#include "clip_codec.h"
#include "clip_file.h"
#include "clip_view.h"
#include "container.h"
#include "fpenv.h"
#include "invariant.h"
#include "pose_memory.h"
#include "root_motion.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/pose.h"

#include <math.h>
#include <stdckdint.h>
#include <string.h>

static maniFileResult Fail(uint64_t offset)
{
    return (maniFileResult){mani_errorFormat, 0, offset};
}

MANI_NODISCARD static bool Finite(float value)
{
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7F800000u) != 0x7F800000u;
}

static float LoadF32(const uint8_t* p)
{
    float value = 0.0f;
    memcpy(&value, p, sizeof value);
    return value;
}

bool maniClipSampleCountFor(float duration, float rate, uint32_t* countOut)
{
    if (duration == 0.0f)
    {
        *countOut = 1;
        return true;
    }
    // A duration that is a whole number of frames in decimal (1/3 s at
    // 30 per second) multiplies to a few ulps off that number: the
    // duration's rounding and the product's are each at most 2^-24 of it.
    // A product within 2^-22 of a whole number is taken as it, so no
    // near-duplicate last sample appears; the nearest whole number is
    // found exactly, without rounding product + 0.5.
    float product = duration * rate;
    float nearest = floorf(product);
    if (product - nearest >= 0.5f)
    {
        nearest += 1.0f;
    }
    float intervals = fabsf(product - nearest) <= nearest * 0x1p-22f ? nearest : ceilf(product);
    if (!(intervals < (float)MANI_MAX_SAMPLES))
    {
        return false;
    }
    *countOut = (uint32_t)intervals + 1;
    return true;
}

uint64_t maniClipComputeIdentity(const uint8_t* const* sections, const uint64_t* sizes,
                                 uint32_t count)
{
    uint64_t hash = MANI_HASH_INIT;
    for (uint32_t i = 0; i < count; ++i)
    {
        hash = maniHashBytes(hash, sections[i], sizes[i]);
    }
    return hash;
}

// The header's fields, each checked; the offset of the first wrong one.
static maniFileResult CheckHeader(const uint8_t* h, uint64_t at, maniClip* clip)
{
    uint32_t bones = maniLoadU32(h + 8);
    float rate = LoadF32(h + 16);
    float duration = LoadF32(h + 20);
    if (bones == 0 || bones > MANI_MAX_BONES)
    {
        return Fail(at + 8);
    }
    if (!Finite(rate) || !(rate > 0.0f))
    {
        return Fail(at + 16);
    }
    if (!Finite(duration) || !(duration >= 0.0f))
    {
        return Fail(at + 20);
    }
    uint32_t expected = 0;
    if (!maniClipSampleCountFor(duration, rate, &expected) || maniLoadU32(h + 12) != expected)
    {
        return Fail(at + 12);
    }
    // A compressed clip has its segments; full precision none.
    uint32_t segments = maniLoadU32(h + 48);
    if (segments > expected)
    {
        return Fail(at + 48);
    }
    memset(clip, 0, sizeof *clip);
    clip->skeletonIdentity = maniLoadU64(h);
    clip->skeletonBoneCount = bones;
    clip->sampleCount = expected;
    clip->trackCount = maniLoadU32(h + 24);
    clip->floatsPerSample = maniLoadU32(h + 28);
    clip->floatTrackCount = maniLoadU32(h + 32);
    clip->discreteTrackCount = maniLoadU32(h + 36);
    clip->eventCount = maniLoadU32(h + 40);
    clip->markerCount = maniLoadU32(h + 44);
    clip->segmentCount = segments;
    clip->compressed = segments != 0;
    clip->sampleRate = rate;
    clip->duration = duration;
    return (maniFileResult){mani_success, 0, 0};
}

// Tracks: bones in range and strictly increasing, masks not empty, the
// floats per sample their sum.
static maniFileResult CheckTracks(const uint8_t* t, uint64_t at, uint64_t headerAt,
                                  const maniClip* clip)
{
    uint32_t floats = 0;
    for (uint32_t i = 0; i < clip->trackCount; ++i)
    {
        const uint8_t* entry = t + (uint64_t)i * MANI_CLIP_TRACK_SIZE;
        uint32_t bone = maniLoadU16(entry);
        if (bone >= clip->skeletonBoneCount || (i > 0 && bone <= maniLoadU16(entry - 4)))
        {
            return Fail(at + (uint64_t)i * MANI_CLIP_TRACK_SIZE);
        }
        if (entry[2] == 0 || entry[2] > maniChannelAll)
        {
            return Fail(at + (uint64_t)i * MANI_CLIP_TRACK_SIZE + 2);
        }
        if (entry[3] != 0)
        {
            return Fail(at + (uint64_t)i * MANI_CLIP_TRACK_SIZE + 3);
        }
        floats += maniChannelFloats(entry[2]);
    }
    if (floats != clip->floatsPerSample)
    {
        return Fail(headerAt + 28);
    }
    return (maniFileResult){mani_success, 0, 0};
}

// Samples: finite, rotations unit within 2^-20 in squared length.
static maniFileResult CheckSamples(const uint8_t* s, uint64_t at, const uint8_t* tracks,
                                   const maniClip* clip)
{
    uint64_t offset = 0;
    for (uint32_t k = 0; k < clip->sampleCount; ++k)
    {
        for (uint32_t i = 0; i < clip->trackCount; ++i)
        {
            uint32_t mask = tracks[(uint64_t)i * MANI_CLIP_TRACK_SIZE + 2];
            uint32_t floats = maniChannelFloats(mask);
            for (uint32_t f = 0; f < floats; ++f)
            {
                if (!Finite(LoadF32(s + offset + 4 * (uint64_t)f)))
                {
                    return Fail(at + offset + 4 * (uint64_t)f);
                }
            }
            if (mask & maniChannelRotation)
            {
                uint64_t r = offset + ((mask & maniChannelTranslation) ? 12 : 0);
                double x = (double)LoadF32(s + r);
                double y = (double)LoadF32(s + r + 4);
                double z = (double)LoadF32(s + r + 8);
                double w = (double)LoadF32(s + r + 12);
                if (fabs(x * x + y * y + z * z + w * w - 1.0) > 0x1p-20)
                {
                    return Fail(at + r);
                }
            }
            offset += 4 * (uint64_t)floats;
        }
    }
    return (maniFileResult){mani_success, 0, 0};
}

// A clip file's sections by tag (index tag - 1), an absent one empty.
typedef struct Sections
{
    const uint8_t* data[MANI_CLIP_ALL_SECTIONS];
    uint64_t sizes[MANI_CLIP_ALL_SECTIONS];
    uint64_t at[MANI_CLIP_ALL_SECTIONS];
    // Where each one's size is in the table; the section count for an
    // absent one.
    uint64_t entry[MANI_CLIP_ALL_SECTIONS];
} Sections;

static const uint8_t kEmpty = 0;

// The table: tags 1 to 18 (the container keeps them increasing), none
// empty, since an empty section is left out.
static maniFileResult LoadSections(const maniContainer* c, Sections* s)
{
    for (uint32_t i = 0; i < MANI_CLIP_ALL_SECTIONS; ++i)
    {
        s->data[i] = &kEmpty;
        s->sizes[i] = 0;
        s->at[i] = 0;
        s->entry[i] = 12;
    }
    for (uint32_t i = 0; i < c->sectionCount; ++i)
    {
        uint64_t entryAt = MANI_CONTAINER_HEADER_SIZE + (uint64_t)i * MANI_CONTAINER_ENTRY_SIZE;
        const uint8_t* entry = c->bytes + entryAt;
        uint32_t tag = maniLoadU32(entry);
        // The container keeps tags from 1 to the last.
        MANI_ASSERT(tag >= 1 && tag <= MANI_CLIP_ALL_SECTIONS);
        uint64_t size = maniLoadU64(entry + 16);
        // The container refuses an empty entry: an empty section is left out.
        MANI_ASSERT(size > 0);
        uint64_t offset = maniLoadU64(entry + 8);
        s->data[tag - 1] = c->bytes + offset;
        s->sizes[tag - 1] = size;
        s->at[tag - 1] = offset;
        s->entry[tag - 1] = entryAt + 16;
    }
    return (maniFileResult){mani_success, 0, 0};
}

// An option's section: absent at its default (0), else one u32 from 1 to
// last; the value at *valueOut.
static maniFileResult CheckOption(const Sections* s, uint32_t tag, uint32_t last,
                                  uint32_t* valueOut)
{
    uint32_t i = tag - 1;
    *valueOut = 0;
    if (s->sizes[i] == 0)
    {
        return (maniFileResult){mani_success, 0, 0};
    }
    if (s->sizes[i] != MANI_CLIP_OPTION_SIZE)
    {
        return Fail(s->entry[i]);
    }
    uint32_t value = maniLoadU32(s->data[i]);
    if (value == 0 || value > last)
    {
        return Fail(s->at[i]);
    }
    *valueOut = value;
    return (maniFileResult){mani_success, 0, 0};
}

// The header and the tracks (sections 1 and 2), and the samples: section
// 3 at full precision, none in a compressed clip, which alone has
// sections 11 to 15.
static maniFileResult CheckFront(const Sections* s, maniClip* clip)
{
    if (s->sizes[0] != MANI_CLIP_HEADER_SIZE)
    {
        return Fail(s->entry[0]);
    }
    maniFileResult r = CheckHeader(s->data[0], s->at[0], clip);
    uint32_t loop = 0;
    uint32_t additive = 0;
    r = r.result == mani_success ? CheckOption(s, maniClipTagLoop, maniLoopRepeat, &loop) : r;
    r = r.result == mani_success
            ? CheckOption(s, maniClipTagAdditive, maniAdditiveFirstFrame, &additive)
            : r;
    if (r.result != mani_success)
    {
        return r;
    }
    clip->loop = loop;
    clip->additive = additive;
    for (uint32_t i = MANI_CLIP_SECTIONS; !clip->compressed && i < MANI_CLIP_COMPRESSED_SECTIONS;
         ++i)
    {
        if (s->sizes[i] != 0)
        {
            return Fail(s->entry[i]);
        }
    }
    if (s->sizes[1] != (uint64_t)clip->trackCount * MANI_CLIP_TRACK_SIZE)
    {
        return Fail(s->entry[1]);
    }
    r = CheckTracks(s->data[1], s->at[1], s->at[0], clip);
    if (r.result != mani_success)
    {
        return r;
    }
    uint64_t sampleBytes = 0;
    if (ckd_mul(&sampleBytes, (uint64_t)clip->sampleCount, 4 * (uint64_t)clip->floatsPerSample) ||
        s->sizes[2] != (clip->compressed ? 0 : sampleBytes))
    {
        return Fail(s->entry[2]);
    }
    return clip->compressed ? r : CheckSamples(s->data[2], s->at[2], s->data[1], clip);
}

// The view's base, size and sections, for the checks after the front and
// for every call after the open.
static void SetView(const maniContainer* c, const Sections* s, maniClip* clip)
{
    clip->base = c->bytes;
    clip->size = c->size;
    for (uint32_t tag = maniClipTagTracks; tag <= maniClipTagRootMotion; ++tag)
    {
        clip->offsets[tag - maniClipTagTracks] = s->sizes[tag - 1] != 0 ? s->at[tag - 1] : 0;
        clip->sizes[tag - maniClipTagTracks] = s->sizes[tag - 1];
    }
}

static MANI_NOINLINE maniFileResult OpenClipWork(const void* bytes, size_t size, void* out)
{
    maniClip* clipOut = out;
    if (clipOut == NULL)
    {
        return (maniFileResult){mani_errorInvalid, 0, 0};
    }
    maniContainer c;
    maniFileResult r = maniOpenContainer(bytes, size, maniKindClip, MANI_CLIP_FORMAT_VERSION,
                                         MANI_CLIP_ALL_SECTIONS, &c);
    if (r.result != mani_success)
    {
        return r;
    }
    Sections s;
    maniClip clip;
    r = LoadSections(&c, &s);
    r = r.result == mani_success ? CheckFront(&s, &clip) : r;
    if (r.result == mani_success)
    {
        SetView(&c, &s, &clip);
    }
    r = r.result == mani_success ? maniCheckClipNamed(s.data, s.sizes, s.at, s.entry, &clip) : r;
    if (r.result == mani_success && clip.compressed)
    {
        r = maniCheckClipCompressed(s.data, s.sizes, s.at, s.entry, &clip);
    }
    uint32_t root = maniClipTagRootMotion - 1;
    r = r.result == mani_success
            ? maniCheckClipRootMotion(s.data[root], s.sizes[root], s.at[root], s.entry[root], &clip)
            : r;
    if (r.result != mani_success)
    {
        return r;
    }
    if (maniClipComputeIdentity(s.data, s.sizes, MANI_CLIP_ALL_SECTIONS) != c.identity)
    {
        return Fail(40);
    }
    clip.identity = c.identity;
    clip.cookie = MANI_VIEW_COOKIE(maniKindClip);
    *clipOut = clip;
    return (maniFileResult){mani_success, 0, 0};
}

// The bytes count items of stride take, UINT64_MAX past 2^64.
static uint64_t Extent(uint64_t count, uint64_t stride)
{
    uint64_t bytes = 0;
    return ckd_mul(&bytes, count, stride) ? UINT64_MAX : bytes;
}

// Whether a section holds less than count records of a size.
MANI_NODISCARD static bool Short(const maniClip* clip, uint32_t tag, uint32_t count, uint32_t size)
{
    return maniClipSectionSize(clip, tag) < (uint64_t)count * size;
}

// Whether a full-precision clip's samples hold what its counts say.
MANI_NODISCARD static bool SamplesFit(const maniClip* clip)
{
    return Extent(clip->sampleCount, 4 * (uint64_t)clip->floatsPerSample) <=
               maniClipSectionSize(clip, maniClipTagSamples) &&
           Extent(clip->sampleCount, 4 * (uint64_t)clip->floatTrackCount) <=
               maniClipSectionSize(clip, maniClipTagFloatSamples);
}

// Whether a compressed clip's forms to segment data hold what its counts,
// already matched with one another, say.
MANI_NODISCARD static bool CompressedFits(const maniClip* clip)
{
    uint32_t rotations = clip->animatedKinds[maniClipKindRotation];
    uint64_t channels = (uint64_t)clip->constantChannels + clip->animatedChannels;
    uint64_t ranges = 24 * (uint64_t)clip->animatedChannels + 8 * (uint64_t)clip->animatedFloats;
    bool wrong = maniClipSectionSize(clip, maniClipTagForms) <
                 maniClipFormsSize(clip->trackCount, clip->floatTrackCount, channels, rotations);
    wrong |=
        maniClipSectionSize(clip, maniClipTagConstants) < maniCompressedConstantChannelBytes(clip);
    wrong |= maniClipSectionSize(clip, maniClipTagRanges) < ranges;
    wrong |= Short(clip, maniClipTagSegments, clip->segmentCount, MANI_CLIP_SEGMENT_SIZE);
    wrong |=
        maniClipSectionSize(clip, maniClipTagSegmentData) < maniCompressedSegmentHead(clip) + 8;
    return !wrong;
}

MANI_NOINLINE bool maniClipValid(const maniClip* clip)
{
    if (clip == NULL || clip->cookie != MANI_VIEW_COOKIE(maniKindClip) || clip->base == NULL ||
        clip->skeletonBoneCount - 1u >= MANI_MAX_BONES ||
        clip->trackCount > clip->skeletonBoneCount || clip->sampleCount == 0 ||
        !Finite(clip->sampleRate) || !(clip->sampleRate > 0.0f) || !Finite(clip->duration) ||
        !(clip->duration >= 0.0f))
    {
        return false;
    }
    // Every call checks its clip, so the checks below are gathered without
    // a branch each: wrong is set by any that fails.
    bool wrong = false;
    for (uint32_t i = 0; i < MANI_CLIP_VIEW_SECTIONS; ++i)
    {
        // As maniViewFits: a size past the file's makes the difference
        // wrap, and is wrong by itself.
        wrong |= clip->sizes[i] > clip->size;
        wrong |= clip->offsets[i] > clip->size - clip->sizes[i];
    }
    // A track holds a kind's channel in at most one form, so each kind's
    // channels are at most the tracks: a walk of the forms then gives a
    // track the tracks and forms sections hold.
    uint64_t animated = 0;
    uint64_t constant = 0;
    for (uint32_t kind = 0; kind < maniClipKinds; ++kind)
    {
        animated += clip->animatedKinds[kind];
        constant += clip->constantKinds[kind];
        wrong |= (uint64_t)clip->animatedKinds[kind] + clip->constantKinds[kind] > clip->trackCount;
    }
    // The least bytes each section holds for the counts, which a count of
    // 32 bits times a record's size gives in 64.
    wrong |= Short(clip, maniClipTagTracks, clip->trackCount, MANI_CLIP_TRACK_SIZE);
    wrong |= Short(clip, maniClipTagFloatTracks, clip->floatTrackCount, MANI_CLIP_NAMED_TRACK_SIZE);
    wrong |= Short(clip, maniClipTagDiscreteTracks, clip->discreteTrackCount,
                   MANI_CLIP_NAMED_TRACK_SIZE);
    wrong |= Short(clip, maniClipTagEvents, clip->eventCount, MANI_CLIP_EVENT_SIZE);
    wrong |= Short(clip, maniClipTagMarkers, clip->markerCount, MANI_CLIP_EVENT_SIZE);
    uint64_t root = maniClipSectionSize(clip, maniClipTagRootMotion);
    wrong |= root != 0 && root < maniRootMotionSize(clip->sampleCount);
    wrong |= animated != clip->animatedChannels;
    wrong |= constant != clip->constantChannels;
    wrong |= clip->segmentCount > clip->sampleCount;
    wrong |= (clip->compressed != 0) != (clip->segmentCount != 0);
    return !wrong && (clip->compressed != 0 ? CompressedFits(clip) : SamplesFit(clip));
}

maniFileResult maniOpenClip(const void* bytes, size_t size, maniClip* clipOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniFileResult result = maniContainerOpenTagged(bytes, size, clipOut, OpenClipWork);
    maniFloatEnvLeave(env);
    return result;
}

uint64_t maniClip_GetIdentity(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->identity : 0;
}

bool maniClip_IsCompressed(const maniClip* clip)
{
    return maniClipValid(clip) && clip->compressed != 0;
}

float maniClip_GetDuration(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->duration : 0.0f;
}

float maniClip_GetSampleRate(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->sampleRate : 0.0f;
}

uint32_t maniClip_GetSampleCount(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->sampleCount : 0;
}

maniLoopPolicy maniClip_GetLoopPolicy(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->loop : maniLoopClamp;
}

maniAdditiveBasis maniClip_GetAdditiveBasis(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->additive : maniAdditiveNone;
}

uint64_t maniClip_GetSkeletonIdentity(const maniClip* clip)
{
    return maniClipValid(clip) ? clip->skeletonIdentity : 0;
}

maniClipPair maniClipLocate(const maniClip* clip, float time)
{
    maniClipPair pair = {.first = 0};
    uint32_t n = clip->sampleCount;
    // Opening refused a rate that is not finite and positive, and a sample
    // count other than the duration and rate give, which is at least 1.
    MANI_ASSERT(n >= 1 && clip->sampleRate > 0.0f);
    if (n == 1)
    {
        return pair;
    }
    float t = time > 0.0f ? time : 0.0f;
    t = t < clip->duration ? t : clip->duration;
    float position = floorf(t * clip->sampleRate);
    uint32_t i = position < (float)(n - 2) ? (uint32_t)position : n - 2;
    float start = (float)i / clip->sampleRate;
    float end = i + 1 == n - 1 ? clip->duration : (float)(i + 1) / clip->sampleRate;
    float alpha = end > start ? (t - start) / (end - start) : 0.0f;
    pair.first = i;
    pair.second = i + 1;
    pair.alpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
    MANI_ASSERT(pair.second < n && pair.alpha >= 0.0f && pair.alpha <= 1.0f);
    return pair;
}

bool maniBoneListed(const maniBoneList* list, uint32_t bone, uint32_t* next)
{
    if (list == NULL)
    {
        return true;
    }
    while (*next < list->count && list->bones[*next] < bone)
    {
        ++*next;
    }
    return *next < list->count && list->bones[*next] == bone;
}

// Two samples' vector (three floats) at alpha into a slot from first.
static inline void LerpVector(const uint8_t* a, const uint8_t* b, float alpha, float* slot,
                              uint32_t first)
{
    float out[3];
    for (uint32_t k = 0; k < 3; ++k)
    {
        float va = LoadF32(a + 4 * k);
        float vb = LoadF32(b + 4 * k);
        out[k] = va + (vb - va) * alpha;
    }
    maniPoseSlotPut(slot, first, out, 3);
}

// Two samples' rotation at alpha into a slot from first, normalized (the
// builder put consecutive ones in one hemisphere).
static inline void LerpRotation(const uint8_t* a, const uint8_t* b, float alpha, float* slot,
                                uint32_t first)
{
    float out[4];
    for (uint32_t k = 0; k < 4; ++k)
    {
        float va = LoadF32(a + 4 * k);
        float vb = LoadF32(b + 4 * k);
        out[k] = va + (vb - va) * alpha;
    }
    maniCodecNormalize(out);
    maniPoseSlotPut(slot, first, out, 4);
}

// A bone's channels at a pair into its pose slot, the samples' pointers
// moved past its track's floats; the rest where the track has none. Each
// channel is written out with its own count: in one loop over the three,
// compilers unroll the components only while the body is small, and a
// pose sampled without that takes three times the instructions.
static void FullChannels(uint32_t mask, const uint8_t** a, const uint8_t** b, float alpha,
                         float* slot, const maniSkeleton* skeleton, uint32_t bone, bool identity)
{
    const uint8_t* sa = *a;
    const uint8_t* sb = *b;
    if ((mask & 1u) != 0)
    {
        LerpVector(sa, sb, alpha, slot, maniChannelFirst(0));
        sa += 12;
        sb += 12;
    }
    else
    {
        maniSlotRest(slot, skeleton, bone, 0, identity);
    }
    if ((mask & 2u) != 0)
    {
        LerpRotation(sa, sb, alpha, slot, maniChannelFirst(1));
        sa += 16;
        sb += 16;
    }
    else
    {
        maniSlotRest(slot, skeleton, bone, 1, identity);
    }
    if ((mask & 4u) != 0)
    {
        LerpVector(sa, sb, alpha, slot, maniChannelFirst(2));
        sa += 12;
        sb += 12;
    }
    else
    {
        maniSlotRest(slot, skeleton, bone, 2, identity);
    }
    *a = sa;
    *b = sb;
}

// The full-precision samples of a pair into the pose: every bone (or the
// listed ones) written once, from its track or its rest.
static void SampleFull(const maniClip* clip, const maniSkeleton* skeleton, const maniClipPair* pair,
                       const maniBoneList* list, maniPose* pose)
{
    size_t stride = 4 * (size_t)clip->floatsPerSample;
    const uint8_t* a = maniClipSection(clip, maniClipTagSamples) + stride * pair->first;
    const uint8_t* b = maniClipSection(clip, maniClipTagSamples) + stride * pair->second;
    float* locals = maniPoseLocals(pose);
    const uint8_t* tracks = maniClipSection(clip, maniClipTagTracks);
    // Masks in bytes changed since the open that take more floats than a
    // sample holds read as none, every bone at rest: the reads stay in
    // their samples.
    uint32_t floats = 0;
    for (uint32_t t = 0; t < clip->trackCount; ++t)
    {
        floats += maniChannelFloats(tracks[(size_t)t * MANI_CLIP_TRACK_SIZE + 2]);
    }
    uint32_t keep = floats <= clip->floatsPerSample ? 0xFFu : 0u;
    uint32_t trackCount = clip->trackCount;
    uint32_t bones = clip->skeletonBoneCount;
    bool additive = clip->additive != maniAdditiveNone;
    float alpha = pair->alpha;
    uint32_t track = 0;
    uint32_t next = 0;
    for (uint32_t bone = 0; bone < bones; ++bone)
    {
        const uint8_t* entry = tracks + (size_t)track * MANI_CLIP_TRACK_SIZE;
        bool tracked = track < trackCount && maniLoadU16(entry) == bone;
        uint32_t mask = tracked ? entry[2] & keep : 0;
        track += tracked ? 1 : 0;
        if (!maniBoneListed(list, bone, &next))
        {
            size_t skip = 4 * (size_t)maniChannelFloats(mask);
            a += skip;
            b += skip;
            continue;
        }
        FullChannels(mask, &a, &b, alpha, maniPoseSlot(locals, bone), skeleton, bone, additive);
    }
    maniPoseMarkStale(pose);
}

static void SampleFullFloats(const maniClip* clip, const maniClipPair* pair, float* values)
{
    size_t stride = 4 * (size_t)clip->floatTrackCount;
    const uint8_t* a = maniClipSection(clip, maniClipTagFloatSamples) + stride * pair->first;
    const uint8_t* b = maniClipSection(clip, maniClipTagFloatSamples) + stride * pair->second;
    // Read once: the stores through values may alias them.
    const uint8_t* floatTracks = maniClipSection(clip, maniClipTagFloatTracks);
    uint32_t count = clip->floatTrackCount;
    float alpha = pair->alpha;
    for (uint32_t i = 0; i < count; ++i)
    {
        float va = LoadF32(a + 4 * (size_t)i);
        float vb = LoadF32(b + 4 * (size_t)i);
        bool step = maniLoadU32(floatTracks + (size_t)i * MANI_CLIP_NAMED_TRACK_SIZE + 16) != 0;
        // A step track holds the sample at or before the time.
        values[i] = step ? (alpha < 1.0f ? va : vb) : va + (vb - va) * alpha;
    }
}

void maniSampleClipPair(const maniClip* clip, const maniSkeleton* skeleton,
                        const maniClipPair* pair, const maniBoneList* list, maniPose* pose)
{
    if (clip->compressed)
    {
        maniSampleCompressedBones(clip, skeleton, pair, list, pose);
    }
    else
    {
        SampleFull(clip, skeleton, pair, list, pose);
    }
    if (list == NULL)
    {
        maniPoseSetKind(pose, clip->additive != maniAdditiveNone);
    }
}

void maniSampleClipPairFloats(const maniClip* clip, const maniClipPair* pair, float* values)
{
    if (clip->compressed)
    {
        maniSampleCompressedFloats(clip, pair, values);
    }
    else
    {
        SampleFullFloats(clip, pair, values);
    }
}

void maniSampleClipAt(const maniClip* clip, const maniSkeleton* skeleton, uint32_t k,
                      maniPose* pose, float* values)
{
    maniClipPair pair = {.first = k, .second = k};
    maniSampleClipPair(clip, skeleton, &pair, NULL, pose);
    if (values != NULL)
    {
        maniSampleClipPairFloats(clip, &pair, values);
    }
}

bool maniClipFits(const maniClip* clip, const maniSkeleton* skeleton, const maniPose* pose)
{
    return maniClipValid(clip) && maniPoseMatches(pose, skeleton) &&
           clip->skeletonIdentity == skeleton->identity &&
           clip->skeletonBoneCount == skeleton->boneCount;
}

static MANI_NOINLINE maniResult SampleClipWork(const maniClip* clip, const maniSkeleton* skeleton,
                                               float time, maniPose* pose)
{
    if (!maniClipFits(clip, skeleton, pose))
    {
        return mani_errorInvalid;
    }
    maniClipPair pair = maniClipLocate(clip, time);
    maniSampleClipPair(clip, skeleton, &pair, NULL, pose);
    return mani_success;
}

maniResult maniClip_Sample(const maniClip* clip, const maniSkeleton* skeleton, float time,
                           maniPose* poseOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SampleClipWork(clip, skeleton, time, poseOut);
    maniFloatEnvLeave(env);
    return result;
}

MANI_NOINLINE maniResult maniSampleClipBonesEntered(const maniClip* clip,
                                                    const maniSkeleton* skeleton, float time,
                                                    const uint32_t* bones, uint32_t count,
                                                    maniPose* pose)
{
    // A subset keeps the other bones, so it writes into a pose of the
    // clip's kind only.
    if (!maniClipFits(clip, skeleton, pose) || (bones == NULL && count > 0) ||
        maniPose_IsDifference(pose) != (clip->additive != maniAdditiveNone))
    {
        return mani_errorInvalid;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (bones[i] >= skeleton->boneCount || (i > 0 && bones[i] <= bones[i - 1]))
        {
            return mani_errorInvalid;
        }
    }
    maniClipPair pair = maniClipLocate(clip, time);
    maniBoneList list = {bones, count};
    maniSampleClipPair(clip, skeleton, &pair, &list, pose);
    return mani_success;
}

maniResult maniClip_SampleBones(const maniClip* clip, const maniSkeleton* skeleton, float time,
                                const uint32_t* bones, uint32_t count, maniPose* pose)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = maniSampleClipBonesEntered(clip, skeleton, time, bones, count, pose);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult SampleClipFloatsWork(const maniClip* clip, float time,
                                                     float* values, uint32_t capacity,
                                                     uint32_t* countOut)
{
    if (!maniClipValid(clip) || (values == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    if (countOut != NULL)
    {
        *countOut = clip->floatTrackCount;
    }
    if (capacity < clip->floatTrackCount)
    {
        return mani_errorCapacity;
    }
    maniClipPair pair = maniClipLocate(clip, time);
    maniSampleClipPairFloats(clip, &pair, values);
    return mani_success;
}

maniResult maniClip_SampleFloats(const maniClip* clip, float time, float* valuesOut,
                                 uint32_t capacity, uint32_t* countOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SampleClipFloatsWork(clip, time, valuesOut, capacity, countOut);
    maniFloatEnvLeave(env);
    return result;
}
