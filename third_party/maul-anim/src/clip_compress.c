// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Compression of a full-precision clip: the sub-tracks
// gathered, folded (float tracks within their precision, bone channels
// by the shell metric), their rates chosen (float tracks each on its
// own, bone channels by the search), the sections written, and the file
// opened and measured for the report.

#include "allocator.h"
#include "builder.h"
#include "bytes.h"
#include "clip_codec.h"
#include "clip_file.h"
#include "clip_plan.h"
#include "clip_search.h"
#include "clip_shell_lanes.h"
#include "clip_view.h"
#include "container.h"
#include "fpenv.h"
#include "invariant.h"
#include "skeleton_view.h"

#include "maul-anim/build.h"
#include "maul-anim/clip.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <float.h>
#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdckdint.h>
#include <stdint.h>
#include <string.h>

static void StoreF32(uint8_t* p, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    maniStoreU32(p, bits);
}

// The bone channels and float tracks as sub-tracks, with each bone's
// first.
static void Gather(maniCompressPlan* p)
{
    const maniClip* c = p->clip;
    const maniCompressOptions* o = p->options;
    uint32_t offset = 0;
    p->subCount = 0;
    for (uint32_t b = 0; b < c->skeletonBoneCount; ++b)
    {
        p->boneSubs[b] = UINT32_MAX;
    }
    for (uint32_t i = 0; i < c->trackCount; ++i)
    {
        uint32_t bone = maniClipTrackBone(c, i);
        uint32_t mask = maniClipTrackMask(c, i, offset);
        p->boneSubs[bone] = p->subCount;
        for (uint32_t ch = 0; ch < 3; ++ch)
        {
            if (((mask >> ch) & 1u) == 0)
            {
                continue;
            }
            p->subs[p->subCount++] = (maniSubTrack){
                .track = i, .channel = ch, .bone = bone, .offset = offset, .dropped = 3};
            offset += ch == maniSubRotation ? 4u : 3u;
        }
    }
    for (uint32_t i = 0; i < c->floatTrackCount; ++i)
    {
        float precision = o->floatPrecisions != NULL ? o->floatPrecisions[i] : o->floatPrecision;
        p->subs[p->subCount++] = (maniSubTrack){
            .track = i, .channel = maniSubFloat, .offset = i, .tolerance = precision};
    }
    // At most three channels a track and a float track each: the room
    // Prepare made.
    MANI_ASSERT(p->subCount <= 3 * c->trackCount + c->floatTrackCount);
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        if (p->subs[i].channel == maniSubRotation)
        {
            maniPlanChooseDropped(p, &p->subs[i]);
        }
        maniPlanRanges(p, &p->subs[i]);
    }
}

// The compressed sections (11 to 15), in one block.
typedef struct Sections
{
    uint8_t* block;
    size_t blockSize;
    uint64_t sizes[5];
    uint8_t* data[5];
} Sections;

// A segment's bits per sample: bone channels and floats.
static void SegmentBits(const maniCompressPlan* p, uint32_t s, uint32_t* channelBits,
                        uint32_t* floatBits)
{
    uint32_t n = p->animatedChannels + p->animatedFloats;
    *channelBits = 0;
    *floatBits = 0;
    for (uint32_t j = 0; j < n; ++j)
    {
        uint32_t bits = maniCodecBits(p->rates[(size_t)s * n + j]);
        *channelBits += j < p->animatedChannels ? 3 * bits : 0;
        *floatBits += j < p->animatedChannels ? 0 : bits;
    }
}

static uint64_t SegmentDataSize(const maniCompressPlan* p)
{
    uint64_t n = (uint64_t)p->animatedChannels + p->animatedFloats;
    uint64_t ranges = 6 * (uint64_t)p->animatedChannels + 2 * (uint64_t)p->animatedFloats;
    uint64_t size = 8;
    for (uint32_t s = 0; s < p->segmentCount; ++s)
    {
        uint32_t channelBits = 0;
        uint32_t floatBits = 0;
        SegmentBits(p, s, &channelBits, &floatBits);
        uint64_t count = p->firsts[s + 1] - p->firsts[s];
        size += n + (p->segmentCount > 1 ? ranges : 0) +
                (((uint64_t)channelBits + floatBits) * count + 7) / 8;
    }
    return size;
}

// The sub-tracks' channels in the order the file stores them: each kind
// of bone channel (rotation, translation, scale), then the float tracks.
static const uint32_t kKindOrder[maniClipKinds + 1] = {maniSubRotation, maniSubTranslation,
                                                       maniSubScale, maniSubFloat};

// A kind's animated sub-tracks.
static uint32_t AnimatedOfKind(const maniCompressPlan* p, uint32_t channel)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        n += p->subs[i].channel == channel && p->subs[i].form == maniClipFormAnimated ? 1 : 0;
    }
    return n;
}

// The lanes (each kind's constant, then animated, channels' bones) and
// the animated rotations' dropped components after them.
static void WriteLanes(const maniCompressPlan* p, uint8_t* lanes)
{
    uint8_t* dropped = lanes + 2 * ((uint64_t)p->constantChannels + p->animatedChannels);
    uint32_t rotations = 0;
    for (uint32_t kind = 0; kind < maniClipKinds; ++kind)
    {
        for (uint32_t form = maniClipFormConstant; form <= maniClipFormAnimated; ++form)
        {
            for (uint32_t i = 0; i < p->subCount; ++i)
            {
                const maniSubTrack* t = &p->subs[i];
                if (t->channel != kKindOrder[kind] || t->form != form)
                {
                    continue;
                }
                maniStoreU16(lanes, (uint16_t)t->bone);
                lanes += 2;
                if (form == maniClipFormAnimated && t->channel == maniSubRotation)
                {
                    dropped[rotations / 4] |= (uint8_t)((3u - t->dropped) << (2 * (rotations % 4)));
                    ++rotations;
                }
            }
        }
    }
}

// The forms: each kind's bitsets, the float tracks' forms, then the lanes.
static void WriteForms(const maniCompressPlan* p, uint8_t* forms)
{
    uint64_t bytes = maniClipBitsetBytes(p->clip->trackCount);
    uint8_t* floats = forms + 2 * maniClipKinds * bytes;
    WriteLanes(p, floats + p->clip->floatTrackCount);
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        const maniSubTrack* t = &p->subs[i];
        if (t->channel == maniSubFloat)
        {
            floats[t->track] = (uint8_t)t->form;
            continue;
        }
        bool stored = t->form == maniClipFormConstant || t->form == maniClipFormAnimated;
        if (!stored)
        {
            continue;
        }
        uint32_t kind = 0;
        while (kKindOrder[kind] != t->channel)
        {
            ++kind;
        }
        // A bone channel: a rotation, a translation or a scale.
        MANI_ASSERT(kind < maniClipKinds && t->track < p->clip->trackCount);
        uint32_t animated = t->form == maniClipFormAnimated ? 1u : 0u;
        forms[(2 * kind + animated) * bytes + t->track / 8] |= (uint8_t)(1u << (t->track % 8));
    }
}

// A constant as a sample holds it: a rotation rebuilt and normalized, a
// vector plus 0 (a -0 made +0); a float track's as it is. The bytes past.
static uint8_t* WriteConstant(const maniSubTrack* t, uint8_t* constant)
{
    float held[4] = {t->constant[0], t->constant[1], t->constant[2], 0.0f};
    uint32_t count = t->channel == maniSubFloat ? 1u : 3u;
    if (t->channel == maniSubRotation)
    {
        maniCodecConstantRotation(t->constant, t->dropped, held);
        count = 4;
    }
    else if (t->channel != maniSubFloat)
    {
        for (uint32_t c = 0; c < 3; ++c)
        {
            held[c] = held[c] + 0.0f;
        }
    }
    for (uint32_t c = 0; c < count; ++c)
    {
        StoreF32(constant + 4 * c, held[c]);
    }
    return constant + 4 * (size_t)count;
}

// Forms, then the constants and the clip ranges in kind order.
static void WriteFront(const maniCompressPlan* p, Sections* out)
{
    uint8_t* constant = out->data[1];
    uint8_t* ranges = out->data[2];
    memset(out->data[0], 0, (size_t)out->sizes[0]);
    WriteForms(p, out->data[0]);
    for (uint32_t kind = 0; kind <= maniClipKinds; ++kind)
    {
        uint32_t channel = kKindOrder[kind];
        uint32_t n = AnimatedOfKind(p, channel);
        uint32_t width = channel == maniSubFloat ? 1u : 3u;
        uint32_t e = 0;
        for (uint32_t i = 0; i < p->subCount; ++i)
        {
            const maniSubTrack* t = &p->subs[i];
            if (t->channel != channel)
            {
                continue;
            }
            if (t->form == maniClipFormConstant)
            {
                constant = WriteConstant(t, constant);
            }
            for (uint32_t c = 0; t->form == maniClipFormAnimated && c < width; ++c)
            {
                StoreF32(ranges + maniClipRangeAt(n, width, e, c, 0), t->minimum[c]);
                StoreF32(ranges + maniClipRangeAt(n, width, e, c, 1), t->extent[c]);
            }
            e += t->form == maniClipFormAnimated ? 1 : 0;
        }
        ranges += 8 * (size_t)width * n;
    }
    // The constants and the ranges fill their sections.
    MANI_ASSERT(constant == out->data[1] + out->sizes[1]);
    MANI_ASSERT(ranges == out->data[2] + out->sizes[2]);
}

// One sample's bits in a segment, the sub-tracks in kind order.
static void WriteSample(const maniCompressPlan* p, uint32_t s, uint32_t k, maniBitWriter* w)
{
    uint32_t n = p->animatedChannels + p->animatedFloats;
    for (uint32_t kind = 0; kind <= maniClipKinds; ++kind)
    {
        for (uint32_t i = 0; i < p->subCount; ++i)
        {
            const maniSubTrack* t = &p->subs[i];
            if (t->channel != kKindOrder[kind] || t->form != maniClipFormAnimated)
            {
                continue;
            }
            size_t at = (size_t)s * n + t->animated;
            MANI_ASSERT(t->animated < n);
            uint32_t rate = p->rates[at];
            const uint8_t* range = p->segmentCount > 1 ? p->segmentRanges + 6 * at : NULL;
            float v[3] = {0.0f, 0.0f, 0.0f};
            maniPlanValue(p, t, k, v);
            for (uint32_t c = 0; rate != 0 && c < maniPlanWidth(t); ++c)
            {
                maniBitWrite(w, maniPlanQuantize(t, c, v[c], rate, range), maniCodecBits(rate));
            }
        }
    }
}

// The segment table and data.
static void WriteSegments(const maniCompressPlan* p, Sections* out)
{
    uint32_t n = p->animatedChannels + p->animatedFloats;
    uint8_t* data = out->data[4];
    memset(data, 0, (size_t)out->sizes[4]);
    uint64_t offset = 0;
    for (uint32_t s = 0; s < p->segmentCount; ++s)
    {
        uint32_t channelBits = 0;
        uint32_t floatBits = 0;
        SegmentBits(p, s, &channelBits, &floatBits);
        uint8_t* e = out->data[3] + (size_t)s * MANI_CLIP_SEGMENT_SIZE;
        maniStoreU32(e, p->firsts[s]);
        maniStoreU32(e + 4, p->firsts[s + 1] - p->firsts[s]);
        maniStoreU32(e + 8, (uint32_t)offset);
        maniStoreU32(e + 12, channelBits);
        maniStoreU32(e + 16, floatBits);
        uint8_t* head = data + offset;
        uint8_t* ranges = head + n;
        for (uint32_t kind = 0; kind <= maniClipKinds; ++kind)
        {
            for (uint32_t i = 0; i < p->subCount; ++i)
            {
                const maniSubTrack* t = &p->subs[i];
                if (t->channel != kKindOrder[kind] || t->form != maniClipFormAnimated)
                {
                    continue;
                }
                size_t at = (size_t)s * n + t->animated;
                *head++ = p->rates[at];
                size_t width = maniPlanWidth(t);
                if (p->segmentCount > 1)
                {
                    memcpy(ranges, p->segmentRanges + 6 * at, 2 * width);
                    ranges += 2 * width;
                }
            }
        }
        head = ranges;
        maniBitWriter w = {head, 0};
        for (uint32_t k = p->firsts[s]; k < p->firsts[s + 1]; ++k)
        {
            WriteSample(p, s, k, &w);
        }
        offset = (uint64_t)(head - data) + (w.bit + 7) / 8;
        MANI_ASSERT(offset <= out->sizes[4]);
    }
    // The segments fill the data SegmentDataSize counted, and 8 zero
    // bytes after them.
    MANI_ASSERT(offset + 8 == out->sizes[4]);
}

// The named sections (4 to 10) as the clip holds them, the float samples
// left out; empty sections point at a byte so no copy sees NULL.
static const uint8_t kEmpty = 0;

static void NamedSections(const maniClip* c, const uint8_t* data[7], uint64_t sizes[7])
{
    const uint8_t* d[7] = {
        maniClipSection(c, maniClipTagFloatTracks),    &kEmpty,
        maniClipSection(c, maniClipTagDiscreteTracks), maniClipSection(c, maniClipTagDiscreteKeys),
        maniClipSection(c, maniClipTagEvents),         maniClipSection(c, maniClipTagMarkers),
        maniClipSection(c, maniClipTagNames)};
    uint64_t s[7] = {(uint64_t)c->floatTrackCount * MANI_CLIP_NAMED_TRACK_SIZE,
                     0,
                     (uint64_t)c->discreteTrackCount * MANI_CLIP_NAMED_TRACK_SIZE,
                     maniClipSectionSize(c, maniClipTagDiscreteKeys),
                     (uint64_t)c->eventCount * MANI_CLIP_EVENT_SIZE,
                     (uint64_t)c->markerCount * MANI_CLIP_EVENT_SIZE,
                     maniClipSectionSize(c, maniClipTagNames)};
    for (uint32_t i = 0; i < 7; ++i)
    {
        data[i] = s[i] > 0 && d[i] != NULL ? d[i] : &kEmpty;
        sizes[i] = s[i];
    }
}

static void Header(const maniClip* c, uint32_t segments, uint8_t h[MANI_CLIP_HEADER_SIZE])
{
    memset(h, 0, MANI_CLIP_HEADER_SIZE);
    maniStoreU64(h, c->skeletonIdentity);
    maniStoreU32(h + 8, c->skeletonBoneCount);
    maniStoreU32(h + 12, c->sampleCount);
    StoreF32(h + 16, c->sampleRate);
    StoreF32(h + 20, c->duration);
    const uint32_t fields[7] = {c->trackCount,
                                c->floatsPerSample,
                                c->floatTrackCount,
                                c->discreteTrackCount,
                                c->eventCount,
                                c->markerCount,
                                segments};
    for (uint32_t i = 0; i < 7; ++i)
    {
        maniStoreU32(h + 24 + 4 * i, fields[i]);
    }
}

// The root motion, as the clip has it, and each option off its default
// (its u32 in options).
static void LastSections(const maniClip* c, uint8_t options[2][MANI_CLIP_OPTION_SIZE],
                         const uint8_t** sections, uint64_t* sizes)
{
    sections[maniClipTagRootMotion - 1] = maniClipSectionSize(c, maniClipTagRootMotion) != 0
                                              ? maniClipSection(c, maniClipTagRootMotion)
                                              : &kEmpty;
    sizes[maniClipTagRootMotion - 1] =
        maniClipSectionSize(c, maniClipTagRootMotion) != 0 ? maniRootMotionSize(c->sampleCount) : 0;
    maniStoreU32(options[0], (uint32_t)c->loop);
    maniStoreU32(options[1], (uint32_t)c->additive);
    for (uint32_t k = 0; k < 2; ++k)
    {
        sections[maniClipTagLoop - 1 + k] = options[k];
        sizes[maniClipTagLoop - 1 + k] = maniLoadU32(options[k]) != 0 ? MANI_CLIP_OPTION_SIZE : 0;
    }
}

// The compressed sections' sizes: forms, constants, ranges, segments and
// segment data.
static void CompressedSizes(const maniCompressPlan* p, uint64_t sizes[5])
{
    uint32_t rotations[2] = {0, 0};
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        const maniSubTrack* t = &p->subs[i];
        rotations[0] += t->channel == maniSubRotation && t->form == maniClipFormConstant ? 1 : 0;
        rotations[1] += t->channel == maniSubRotation && t->form == maniClipFormAnimated ? 1 : 0;
    }
    sizes[0] = maniClipFormsSize(p->clip->trackCount, p->clip->floatTrackCount,
                                 (uint64_t)p->constantChannels + p->animatedChannels, rotations[1]);
    sizes[1] = maniClipConstantChannelBytes(rotations[0], p->constantChannels) +
               4 * (uint64_t)p->constantFloats;
    sizes[2] = 24 * (uint64_t)p->animatedChannels + 8 * (uint64_t)p->animatedFloats;
    sizes[3] = (uint64_t)p->segmentCount * MANI_CLIP_SEGMENT_SIZE;
    sizes[4] = SegmentDataSize(p);
}

// The file from a planned clip, kept in the builder.
static maniResult Emit(maniBuilder* builder, const maniCompressPlan* p)
{
    Sections out = {0};
    CompressedSizes(p, out.sizes);
    uint64_t total = 0;
    for (uint32_t i = 0; i < 5; ++i)
    {
        total += out.sizes[i];
    }
    if (total > SIZE_MAX)
    {
        return mani_errorCapacity;
    }
    out.blockSize = (size_t)total;
    out.block = maniAllocate(&builder->allocator, out.blockSize + 1, 1, 8);
    if (out.block == NULL)
    {
        return mani_errorCapacity;
    }
    uint8_t* at = out.block;
    for (uint32_t i = 0; i < 5; ++i)
    {
        out.data[i] = at;
        at += out.sizes[i];
    }
    MANI_ASSERT(at == out.block + out.blockSize);
    WriteFront(p, &out);
    WriteSegments(p, &out);
    uint8_t header[MANI_CLIP_HEADER_SIZE] = {0};
    Header(p->clip, p->segmentCount, header);
    const uint8_t* sections[MANI_CLIP_ALL_SECTIONS] = {
        header, maniClipSection(p->clip, maniClipTagTracks), &kEmpty};
    uint64_t sizes[MANI_CLIP_ALL_SECTIONS] = {
        MANI_CLIP_HEADER_SIZE, (uint64_t)p->clip->trackCount * MANI_CLIP_TRACK_SIZE, 0};
    NamedSections(p->clip, sections + 3, sizes + 3);
    for (uint32_t i = 0; i < 5; ++i)
    {
        sections[10 + i] = out.sizes[i] > 0 ? out.data[i] : &kEmpty;
        sizes[10 + i] = out.sizes[i];
    }
    uint8_t options[2][MANI_CLIP_OPTION_SIZE];
    LastSections(p->clip, options, sections, sizes);
    // Empty sections are left out of the table.
    maniSectionSource table[MANI_CLIP_ALL_SECTIONS];
    uint32_t count = 0;
    for (uint32_t i = 0; i < MANI_CLIP_ALL_SECTIONS; ++i)
    {
        table[count] = (maniSectionSource){i + 1, sections[i], sizes[i]};
        count += sizes[i] > 0 ? 1 : 0;
    }
    uint64_t fileSize = 0;
    uint8_t* file = NULL;
    if (maniContainerSize(table, count, &fileSize) && fileSize <= SIZE_MAX)
    {
        file = maniAllocate(&builder->allocator, (size_t)fileSize, 1, 8);
    }
    if (file != NULL)
    {
        maniWriteContainer(file, maniKindClip, MANI_CLIP_FORMAT_VERSION,
                           maniClipComputeIdentity(sections, sizes, MANI_CLIP_ALL_SECTIONS), table,
                           count);
    }
    maniRelease(&builder->allocator, out.block, out.blockSize + 1, 1, 8);
    if (file == NULL)
    {
        return mani_errorCapacity;
    }
    maniBuilderKeep(builder, maniKindClip, file, (size_t)fileSize, NULL, 0);
    return mani_success;
}

// Scratch for measuring: a pose (aligned by hand, as allocators promise 8
// bytes) and its locals, each clip's locals and matrices over eight samples,
// the bones' errors, and two float rows.
typedef struct Measure
{
    uint32_t bones;
    uint8_t* poseBlock;
    size_t poseBlockSize;
    maniPose* pose;
    maniTransform* sample;
    maniShellParts* parts;
    maniShellLanes* models;
    double (*errors)[MANI_SHELL_LANES];
    float* floats;
    size_t floatCount;
} Measure;

static void ReleaseMeasure(const maniAllocator* a, Measure* m)
{
    maniRelease(a, m->poseBlock, m->poseBlockSize, 1, 8);
    maniRelease(a, m->sample, m->bones, sizeof(maniTransform), alignof(maniTransform));
    maniRelease(a, m->parts, m->bones, sizeof(maniShellParts), alignof(maniShellParts));
    maniRelease(a, m->models, 2 * (size_t)m->bones, sizeof(maniShellLanes),
                alignof(maniShellLanes));
    maniRelease(a, m->errors, m->bones, sizeof *m->errors, alignof(double));
    maniRelease(a, m->floats, m->floatCount, sizeof(float), alignof(float));
}

static maniResult MakeMeasure(const maniAllocator* a, const maniSkeleton* skeleton, uint32_t floats,
                              Measure* m)
{
    size_t pose = maniSkeleton_GetPoseSize(skeleton);
    m->bones = maniSkeleton_GetBoneCount(skeleton);
    m->poseBlockSize = pose + MANI_POSE_ALIGNMENT;
    m->floatCount = 2 * ((size_t)floats + 1);
    m->poseBlock = maniAllocate(a, m->poseBlockSize, 1, 8);
    m->sample = maniAllocate(a, m->bones, sizeof(maniTransform), alignof(maniTransform));
    m->parts = maniAllocate(a, m->bones, sizeof(maniShellParts), alignof(maniShellParts));
    m->models =
        maniAllocate(a, 2 * (size_t)m->bones, sizeof(maniShellLanes), alignof(maniShellLanes));
    m->errors = maniAllocate(a, m->bones, sizeof *m->errors, alignof(double));
    m->floats = maniAllocate(a, m->floatCount, sizeof(float), alignof(float));
    if (m->poseBlock == NULL || m->sample == NULL || m->parts == NULL || m->models == NULL ||
        m->errors == NULL || m->floats == NULL)
    {
        return mani_errorCapacity;
    }
    uint8_t* at = m->poseBlock;
    at += (MANI_POSE_ALIGNMENT - (uintptr_t)at % MANI_POSE_ALIGNMENT) % MANI_POSE_ALIGNMENT;
    return maniInitPose(skeleton, at, pose, &m->pose);
}

// A clip's matrices over the eight samples from first on, those past its
// last that one.
static void Models(const maniClip* clip, const maniSkeleton* skeleton, uint32_t first, Measure* m,
                   maniShellLanes* out)
{
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        uint32_t k = first + l < clip->sampleCount ? first + l : clip->sampleCount - 1;
        maniSampleClipAt(clip, skeleton, k, m->pose, NULL);
        (void)maniPose_ReadLocals(m->pose, 0, m->bones, m->sample);
        for (uint32_t b = 0; b < m->bones; ++b)
        {
            maniShellSetPart(&m->parts[b], l, &m->sample[b]);
        }
    }
    for (uint32_t b = 0; b < m->bones; ++b)
    {
        maniShellLanes local;
        maniShellBoneLanes(skeleton, b, clip->additive != 0, &m->parts[b], &local);
        maniShellUnderLanes(skeleton, out, b, &local, &out[b]);
    }
}

// The largest float error of sample k.
static void ReportFloats(const maniClip* full, const maniClip* packed, uint32_t k, Measure* m,
                         maniCompressReport* report)
{
    float* fullFloats = m->floats;
    float* packedFloats = m->floats + m->floatCount / 2;
    maniClipPair pair = {.first = k, .second = k};
    maniSampleClipPairFloats(full, &pair, fullFloats);
    maniSampleClipPairFloats(packed, &pair, packedFloats);
    for (uint32_t i = 0; i < full->floatTrackCount; ++i)
    {
        double e = fabs((double)fullFloats[i] - (double)packedFloats[i]);
        if (e > report->floatError)
        {
            report->floatError = e;
            report->floatSample = k;
            report->floatTrack = i;
        }
    }
}

// The largest shell and float errors of the compressed clip against the
// full one at every sample.
static void Report(const maniClip* full, const maniClip* packed, const maniSkeleton* skeleton,
                   const maniCompressOptions* o, Measure* m, maniCompressReport* report)
{
    maniShellLanes* fullModels = m->models;
    maniShellLanes* packedModels = m->models + m->bones;
    for (uint32_t k = 0; k < full->sampleCount; ++k)
    {
        uint32_t l = k % MANI_SHELL_LANES;
        if (l == 0)
        {
            Models(full, skeleton, k, m, fullModels);
            Models(packed, skeleton, k, m, packedModels);
            for (uint32_t b = 0; b < m->bones; ++b)
            {
                double shell = o->boneShellDistances != NULL ? (double)o->boneShellDistances[b]
                                                             : (double)o->shellDistance;
                maniShellPoints goal;
                maniShellPointLanes(&fullModels[b], shell, &goal);
                maniShellErrorLanes(&goal, &packedModels[b], shell, 0.0, m->errors[b]);
            }
        }
        for (uint32_t b = 0; b < m->bones; ++b)
        {
            if (m->errors[b][l] > report->shellError)
            {
                report->shellError = m->errors[b][l];
                report->shellSample = k;
                report->shellBone = b;
            }
        }
        ReportFloats(full, packed, k, m, report);
    }
}

MANI_NODISCARD static bool Positive(float value)
{
    return value > 0.0f && value <= FLT_MAX;
}

MANI_NODISCARD static bool OptionsValid(const maniCompressOptions* o, uint32_t bones,
                                        uint32_t floats)
{
    bool valid =
        Positive(o->precision) && Positive(o->shellDistance) && Positive(o->floatPrecision);
    for (uint32_t b = 0; valid && b < bones; ++b)
    {
        valid = (o->bonePrecisions == NULL || Positive(o->bonePrecisions[b])) &&
                (o->boneShellDistances == NULL || Positive(o->boneShellDistances[b]));
    }
    for (uint32_t i = 0; valid && o->floatPrecisions != NULL && i < floats; ++i)
    {
        valid = Positive(o->floatPrecisions[i]);
    }
    return valid;
}

maniCompressOptions maniDefaultCompressOptions(void)
{
    return (maniCompressOptions){
        .precision = 0.0001f,
        .shellDistance = 0.03f,
        .floatPrecision = 0.00001f,
    };
}

static void ReleasePlan(maniCompressPlan* p, uint32_t subs)
{
    size_t cells = (size_t)p->segmentCount * subs;
    maniRelease(p->allocator, p->subs, (size_t)subs + 1, sizeof(maniSubTrack),
                alignof(maniSubTrack));
    maniRelease(p->allocator, p->firsts, (size_t)p->segmentCount + 1, sizeof(uint32_t),
                alignof(uint32_t));
    maniRelease(p->allocator, p->rates, 7 * cells + 1, 1, 1);
    maniRelease(p->allocator, p->boneSubs, p->clip->skeletonBoneCount, sizeof(uint32_t),
                alignof(uint32_t));
}

// The plan's arrays: sub-tracks, segment starts, and per segment and
// sub-track a rate and six range bytes.
static maniResult Prepare(maniCompressPlan* p, uint32_t subs)
{
    p->segmentCount = maniPlanSegmentCount(p->clip->sampleCount);
    size_t cells = (size_t)p->segmentCount * subs;
    // One more of each, so no count is 0.
    p->subs =
        maniAllocate(p->allocator, (size_t)subs + 1, sizeof(maniSubTrack), alignof(maniSubTrack));
    p->firsts = maniAllocate(p->allocator, (size_t)p->segmentCount + 1, sizeof(uint32_t),
                             alignof(uint32_t));
    p->rates = maniAllocate(p->allocator, 7 * cells + 1, 1, 1);
    p->boneSubs =
        maniAllocate(p->allocator, p->clip->skeletonBoneCount, sizeof(uint32_t), alignof(uint32_t));
    if (p->subs == NULL || p->firsts == NULL || p->rates == NULL || p->boneSubs == NULL)
    {
        return mani_errorCapacity;
    }
    p->segmentRanges = p->rates + cells;
    maniPlanSplit(p->clip->sampleCount, p->segmentCount, p->firsts);
    // The segments cover every sample, from the first.
    MANI_ASSERT(p->firsts[0] == 0 && p->firsts[p->segmentCount] == p->clip->sampleCount);
    return mani_success;
}

// The compressed clip opened from a copy of the builder's file (opening
// wants the container's alignment, more than allocators promise), and
// measured.
static maniResult Check(maniBuilder* builder, const maniClip* clip, const maniSkeleton* skeleton,
                        const maniCompressOptions* o, maniCompressReport* report)
{
    size_t copySize = builder->fileSize + MANI_CONTAINER_ALIGNMENT;
    uint8_t* copy = maniAllocate(&builder->allocator, copySize, 1, 8);
    if (copy == NULL)
    {
        return mani_errorCapacity;
    }
    uint8_t* at = copy + (MANI_CONTAINER_ALIGNMENT - (uintptr_t)copy % MANI_CONTAINER_ALIGNMENT) %
                             MANI_CONTAINER_ALIGNMENT;
    memcpy(at, builder->file, builder->fileSize);
    maniClip packed;
    maniResult r = maniOpenClip(at, builder->fileSize, &packed).result == mani_success
                       ? mani_success
                       : mani_errorInvalid;
    *report = (maniCompressReport){.bytes = builder->fileSize};
    Measure m = {0};
    r = r == mani_success ? MakeMeasure(&builder->allocator, skeleton, clip->floatTrackCount, &m)
                          : r;
    if (r == mani_success)
    {
        Report(clip, &packed, skeleton, o, &m, report);
    }
    ReleaseMeasure(&builder->allocator, &m);
    maniRelease(&builder->allocator, copy, copySize, 1, 8);
    return r;
}

static MANI_NOINLINE maniResult CompressClipWork(maniBuilder* builder, const maniClip* clip,
                                                 const maniSkeleton* skeleton,
                                                 const maniCompressOptions* options,
                                                 maniCompressReport* reportOut)
{
    if (maniBuilderCalledBack(builder))
    {
        return mani_errorBusy;
    }
    if (reportOut != NULL)
    {
        memset(reportOut, 0, sizeof *reportOut);
    }
    if (builder == NULL)
    {
        return mani_errorInvalid;
    }
    if (!maniClipValid(clip) || !maniSkeletonValid(skeleton) || options == NULL)
    {
        maniBuilderMisuse(builder);
        return mani_errorInvalid;
    }
    // A clip already compressed or built for another skeleton is the
    // opened file's doing, not the program's, so it counts no misuse.
    if (clip->compressed || clip->skeletonIdentity != maniSkeleton_GetIdentity(skeleton) ||
        clip->skeletonBoneCount != maniSkeleton_GetBoneCount(skeleton))
    {
        return mani_errorInvalid;
    }
    if (!OptionsValid(options, clip->skeletonBoneCount, clip->floatTrackCount))
    {
        maniBuilderMisuse(builder);
        return mani_errorInvalid;
    }
    uint32_t subs = 3 * clip->trackCount + clip->floatTrackCount;
    maniCompressPlan p = {
        .clip = clip, .skeleton = skeleton, .options = options, .allocator = &builder->allocator};
    maniResult r = Prepare(&p, subs);
    if (r == mani_success)
    {
        Gather(&p);
        for (uint32_t i = 0; i < p.subCount; ++i)
        {
            if (p.subs[i].channel == maniSubFloat)
            {
                maniPlanFoldFloat(&p, &p.subs[i]);
            }
        }
        r = maniSearchPlan(&p);
    }
    r = r == mani_success ? Emit(builder, &p) : r;
    ReleasePlan(&p, subs);
    maniCompressReport report = {0};
    r = r == mani_success ? Check(builder, clip, skeleton, options, &report) : r;
    if (r == mani_success && reportOut != NULL)
    {
        *reportOut = report;
    }
    return r;
}

maniResult maniCompressClip(maniBuilder* builder, const maniClip* clip,
                            const maniSkeleton* skeleton, const maniCompressOptions* options,
                            maniCompressReport* reportOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = CompressClipWork(builder, clip, skeleton, options, reportOut);
    maniFloatEnvLeave(env);
    return result;
}
