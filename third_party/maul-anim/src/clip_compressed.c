// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A compressed clip's samples decoded (its sections are checked at open
// by clip_compressed_open.c). Sub-tracks run in kind order: each kind of bone channel
// (rotation, translation, scale) over the tracks that store it, then the
// float tracks; a bone channel is the rest, constant or animated. An
// animated value at a sample is its bits at its segment's rate, through
// the segment range (with several segments) and the clip range. A kind
// is decoded eight sub-tracks at a time on the lanes, each lane with the
// scalar arithmetic in its order, so every backend gives the same bits.

#include "blend_lanes.h"
#include "bytes.h"
#include "clip_codec.h"
#include "clip_file.h"
#include "clip_lanes.h"
#include "clip_view.h"
#include "fpenv.h"
#include "invariant.h"
#include "pose_memory.h"
#include "simd.h"

#include "maul-anim/clip.h"
#include "maul-anim/pose.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define LANES MANI_POSE_GROUP_BONES

static float LoadF32(const uint8_t* p)
{
    uint32_t bits = maniLoadU32(p);
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

// Where a sample's animated sub-tracks are: its segment's rates and
// ranges, its bits, and how far along them the walk is.
typedef struct Walker
{
    const uint8_t* rates;
    const uint8_t* ranges;
    const uint8_t* stream;
    uint64_t bit;
    // The last bit a read starts at: its 64-bit load ends at the segment
    // data's end, whatever bit the bytes changed since the open give.
    uint64_t limit;
    bool several;
} Walker;

// A rate the codec has; 0 (constant in its segment) for another, from
// bytes changed since the open.
static uint32_t Rate(uint8_t rate)
{
    return rate < MANI_CODEC_RATES ? rate : 0;
}

static uint64_t At(uint64_t bit, uint64_t limit)
{
    return bit < limit ? bit : limit;
}

// The segment holding a sample: segments are about the same length, so
// a division lands on it or next to it.
static const uint8_t* SegmentOf(const maniClip* clip, uint32_t sample)
{
    uint32_t n = clip->segmentCount;
    // The view's check holds the segments to at most the samples.
    MANI_ASSERT(n >= 1 && n <= clip->sampleCount && sample < clip->sampleCount);
    const uint8_t* segments = maniClipSection(clip, maniClipTagSegments);
    uint32_t per = clip->sampleCount / n;
    uint32_t s = sample / per < n ? sample / per : n - 1;
    while (s > 0 && maniLoadU32(segments + (size_t)s * MANI_CLIP_SEGMENT_SIZE) > sample)
    {
        --s;
    }
    while (s + 1 < n && maniLoadU32(segments + (size_t)(s + 1) * MANI_CLIP_SEGMENT_SIZE) <= sample)
    {
        ++s;
    }
    // In bytes changed since the open it may not hold the sample: the
    // walker's reads stay within the segment data whatever bit it gives.
    return segments + (size_t)s * MANI_CLIP_SEGMENT_SIZE;
}

// A walker at a sample's first bone channel, or (floats) its first float.
static Walker WalkerAt(const maniClip* clip, uint32_t sample, bool floats)
{
    const uint8_t* e = SegmentOf(clip, sample);
    // The view's check holds the rates, ranges and eight spare bytes
    // within the data; a data offset in bytes changed since the open is
    // held at the last that keeps them there.
    uint64_t head = maniCompressedSegmentHead(clip);
    uint64_t room = maniClipSectionSize(clip, maniClipTagSegmentData) - head - 8;
    uint64_t offset = maniLoadU32(e + 8) <= room ? maniLoadU32(e + 8) : room;
    const uint8_t* base = maniClipSection(clip, maniClipTagSegmentData) + offset;
    uint64_t channelBits = maniLoadU32(e + 12);
    uint64_t sampleBits = channelBits + maniLoadU32(e + 16);
    uint64_t n = (uint64_t)clip->animatedChannels + clip->animatedFloats;
    Walker w = {base,
                base + n,
                base + head,
                (uint64_t)(sample - maniLoadU32(e)) * sampleBits,
                8 * (room - offset) + 7,
                clip->segmentCount > 1};
    if (floats)
    {
        w.rates += clip->animatedChannels;
        w.ranges += w.several ? 6 * (size_t)clip->animatedChannels : 0;
        w.bit += channelBits;
    }
    return w;
}

// Moves a walker past a sub-track of `width` components unread.
static void Pass(Walker* w, uint32_t width)
{
    uint32_t rate = Rate(*w->rates++);
    w->ranges += w->several ? 2 * (size_t)width : 0;
    w->bit += (uint64_t)width * maniCodecBits(rate);
}

// The next animated float track's value at a walker, through its clip
// range.
static float DecodeFloat(Walker* w, float minimum, float extent)
{
    uint32_t rate = Rate(*w->rates++);
    const uint8_t* segment = w->ranges;
    w->ranges += w->several ? 2 : 0;
    uint32_t bits = maniCodecBits(rate);
    uint32_t q = rate == 0 ? 0 : maniBitRead(w->stream, At(w->bit, w->limit), bits);
    w->bit += bits;
    if (rate == MANI_CODEC_RAW_RATE)
    {
        float raw;
        memcpy(&raw, &q, sizeof q);
        return raw;
    }
    float n = rate == 0 ? maniCodecUnpack16(maniLoadU16(segment)) : maniCodecUnpack(q, bits);
    if (w->several && rate != 0)
    {
        n = maniCodecSegmentValue(n, segment[0], segment[1]);
    }
    return maniCodecValue(n, minimum, extent);
}

// How a group's coded values decode at one sample, lane by lane: the
// rate's step (0 for a raw value), all bits set for a raw value and for
// rate 0, and with several segments the segment range's bytes.
typedef struct Scale
{
    float step[LANES];
    float raw[LANES];
    float constant[LANES];
    float low[3][LANES];
    float span[3][LANES];
} Scale;

// A scale's segment ranges on the lanes: each byte over 255 as
// maniCodecRangeByte gives it, or at rate 0 (the value constant in its
// segment) -0 and 1, which leave a value's bits.
typedef struct Ranges
{
    manif8 low[3];
    manif8 span[3];
} Ranges;

static float Mask(bool set)
{
    uint32_t bits = set ? UINT32_MAX : 0u;
    float mask;
    memcpy(&mask, &bits, sizeof mask);
    return mask;
}

// A lane's scale from its sub-track's rate and segment range.
static void ScaleLane(Scale* s, uint32_t lane, uint32_t rate, const uint8_t* segment, bool several)
{
    // maniCodecInverse[0] is 0, the step of a raw value, never used.
    s->step[lane] = maniCodecInverse[rate == 0 ? 16 : (rate < MANI_CODEC_RAW_RATE ? rate : 0)];
    s->raw[lane] = Mask(rate == MANI_CODEC_RAW_RATE);
    s->constant[lane] = Mask(rate == 0);
    for (uint32_t k = 0; several && k < 3; ++k)
    {
        s->low[k][lane] = (float)segment[k];
        s->span[k][lane] = (float)segment[3 + k];
    }
}

static void RangesOf(const Scale* s, Ranges* r)
{
    manif8 byte = maniF8Set1(maniCodecInverse[8]);
    manif8 constant = maniF8Load(s->constant);
    for (uint32_t k = 0; k < 3; ++k)
    {
        r->low[k] =
            maniF8Select(constant, maniF8Set1(-0.0f), maniF8Mul(maniF8Load(s->low[k]), byte));
        r->span[k] =
            maniF8Select(constant, maniF8Set1(1.0f), maniF8Mul(maniF8Load(s->span[k]), byte));
    }
}

// A sub-track's three components at the walker's bit into a lane, as
// maniBitRead reads them: as floats, a raw value's bits as they are, at rate 0 the
// segment's 16-bit values.
static void Read(const Walker* w, uint32_t rate, const uint8_t* segment, float (*q)[LANES],
                 uint32_t lane)
{
    const uint8_t* stream = w->stream;
    if (rate - 1u < 19u)
    {
        // 1 to 19 bits: the three fields and the first one's place in its
        // byte fit one 64-bit load.
        uint64_t bit = At(w->bit, w->limit);
        uint64_t word = maniLoadU64(stream + (bit >> 3)) >> (bit & 7u);
        uint64_t mask = ((uint64_t)1 << rate) - 1u;
        q[0][lane] = (float)(uint32_t)(word & mask);
        q[1][lane] = (float)(uint32_t)((word >> rate) & mask);
        q[2][lane] = (float)(uint32_t)((word >> (2 * rate)) & mask);
        return;
    }
    uint32_t bits = maniCodecBits(rate);
    for (uint32_t k = 0; k < 3; ++k)
    {
        uint32_t v = rate == 0
                         ? maniLoadU16(segment + 2 * k)
                         : maniBitRead(stream, At(w->bit + (uint64_t)k * bits, w->limit), bits);
        float value = (float)v;
        if (rate == MANI_CODEC_RAW_RATE)
        {
            memcpy(&value, &v, sizeof value);
        }
        q[k][lane] = value;
    }
}

// The next animated sub-track at a walker into a lane (out of line: the
// decoder's path, and random access's when its samples' segments differ).
static MANI_NOINLINE void CodeOne(Walker* w, Scale* scale, float (*q)[LANES], uint32_t lane)
{
    uint32_t rate = Rate(*w->rates++);
    MANI_ASSERT(lane < LANES);
    const uint8_t* segment = w->ranges;
    w->ranges += w->several ? 6 : 0;
    ScaleLane(scale, lane, rate, segment, w->several);
    Read(w, rate, segment, q, lane);
    w->bit += 3 * (uint64_t)maniCodecBits(rate);
}

// A group's values at one sample: q times the step, through the segment
// range, times the clip range's extent plus its minimum; a raw value as
// it is (maniCodecUnpack, maniCodecSegmentValue, maniCodecValue).
static void Values(const float (*q)[LANES], const Scale* scale, const Ranges* ranges,
                   const float (*minimum)[LANES], const float (*extent)[LANES], manif8 out[3])
{
    manif8 step = maniF8Load(scale->step);
    manif8 raw = maniF8Load(scale->raw);
    for (uint32_t k = 0; k < 3; ++k)
    {
        manif8 v = maniF8Load(q[k]);
        manif8 n = maniF8Mul(v, step);
        if (ranges != NULL)
        {
            n = maniF8Add(ranges->low[k], maniF8Mul(n, ranges->span[k]));
        }
        manif8 value = maniF8Add(maniF8Mul(n, maniF8Load(extent[k])), maniF8Load(minimum[k]));
        out[k] = maniF8Select(raw, v, value);
    }
}

// maniCodecRebuild on the lanes: sqrt(|((1 - a*a) - b*b) - c*c|), the
// absolute value as fabsf's bits.
static manif8 Rebuild(manif8 a, manif8 b, manif8 c)
{
    uint32_t bits = 0x7FFFFFFFu;
    float magnitude;
    memcpy(&magnitude, &bits, sizeof magnitude);
    manif8 squared = maniF8Sub(maniF8Set1(1.0f), maniF8Mul(a, a));
    squared = maniF8Sub(squared, maniF8Mul(b, b));
    squared = maniF8Sub(squared, maniF8Mul(c, c));
    return maniF8Sqrt(maniF8And(squared, maniF8Set1(magnitude)));
}

// maniCodecRotation on the lanes: the rebuilt component at its place.
static void Place(const manif8 kept[3], manif8 dropped, manif8 q[4])
{
    manif8 a = kept[0];
    manif8 b = kept[1];
    manif8 c = kept[2];
    manif8 r = Rebuild(a, b, c);
    manif8 d0 = maniF8EQ(dropped, maniF8Zero());
    manif8 d1 = maniF8EQ(dropped, maniF8Set1(1.0f));
    manif8 d2 = maniF8EQ(dropped, maniF8Set1(2.0f));
    manif8 d3 = maniF8EQ(dropped, maniF8Set1(3.0f));
    q[0] = maniF8Select(d0, r, a);
    q[1] = maniF8Select(d0, a, maniF8Select(d1, r, b));
    q[2] = maniF8Select(maniF8LT(dropped, maniF8Set1(2.0f)), b, maniF8Select(d2, r, c));
    q[3] = maniF8Select(d3, r, c);
}

// A group's values at one sample, a rotation rebuilt with its dropped
// component (dropped not NULL; four rows) or a vector as it is (three).
// Out of line: random access and the decoder share it.
static MANI_NOINLINE void Decoded(const float (*q)[LANES], const Scale* scale, const Ranges* ranges,
                                  const float (*minimum)[LANES], const float (*extent)[LANES],
                                  const float* dropped, manif8* out)
{
    manif8 kept[3];
    Values(q, scale, ranges, minimum, extent, kept);
    if (dropped != NULL)
    {
        Place(kept, maniF8Load(dropped), out);
        return;
    }
    memcpy(out, kept, sizeof kept);
}

// Up to eight sub-tracks of one kind on the lanes: each lane's bone and
// slot, its entry among the kind's, its stored rotation's dropped
// component, and its values at the two samples: coded bits and their
// scales, or (constants, caches) the values. Lanes past the count keep
// what an earlier group left, finite values never stored.
typedef struct Group
{
    uint32_t count;
    uint32_t bones[LANES];
    float* slots[LANES];
    uint32_t entries[LANES];
    float dropped[LANES];
    float qa[4][LANES];
    float qb[4][LANES];
    Scale sa;
    Scale sb;
    float minimum[3][LANES];
    float extent[3][LANES];
} Group;

// A group's rows (first to first + count of a slot's components) into
// its slots: one store a row when its lanes are a whole group of the
// pose's bones in order.
static void Scatter(const Group* g, const manif8* rows, uint32_t first, uint32_t count)
{
    MANI_ASSERT(g->count >= 1 && g->count <= LANES && first + count <= MANI_POSE_COMPONENTS);
    if (g->count == LANES && g->bones[0] % LANES == 0 && g->bones[LANES - 1] == g->bones[0] + 7)
    {
        for (uint32_t k = 0; k < count; ++k)
        {
            maniF8Store(g->slots[0] + (size_t)(first + k) * LANES, rows[k]);
        }
        return;
    }
    float values[4][LANES];
    for (uint32_t k = 0; k < count; ++k)
    {
        maniF8Store(values[k], rows[k]);
    }
    for (uint32_t i = 0; i < g->count; ++i)
    {
        for (uint32_t k = 0; k < count; ++k)
        {
            g->slots[i][(first + k) * LANES] = values[k][i];
        }
    }
}

// Two rotations a lane interpolated on the shorter arc and normalized as
// the scalar Nlerp does (both keep their dropped component positive, so
// the second is negated when they point apart), into the slots.
static void Rotations(const Group* g, const manif8 qa[4], const manif8 qb[4], float alpha)
{
    manif8 dot = maniF8Mul(qa[0], qb[0]);
    dot = maniF8Add(dot, maniF8Mul(qa[1], qb[1]));
    dot = maniF8Add(dot, maniF8Mul(qa[2], qb[2]));
    dot = maniF8Add(dot, maniF8Mul(qa[3], qb[3]));
    manif8 s = maniF8Select(maniF8LT(dot, maniF8Zero()), maniF8Set1(-1.0f), maniF8Set1(1.0f));
    manif8 t = maniF8Set1(alpha);
    float group[MANI_POSE_COMPONENTS * LANES];
    for (int k = 0; k < 4; ++k)
    {
        manif8 v = maniF8Add(qa[k], maniF8Mul(maniF8Sub(maniF8Mul(s, qb[k]), qa[k]), t));
        maniF8Store(group + (3 + k) * LANES, v);
    }
    maniBlendLanesNormalize(group);
    manif8 rows[4];
    for (int k = 0; k < 4; ++k)
    {
        rows[k] = maniF8Load(group + (3 + k) * LANES);
    }
    Scatter(g, rows, 3, 4);
}

// Two vectors a lane interpolated, into the slots from first.
static void Vectors(const Group* g, const manif8 va[3], const manif8 vb[3], float alpha,
                    uint32_t first)
{
    manif8 t = maniF8Set1(alpha);
    manif8 rows[3];
    for (int k = 0; k < 3; ++k)
    {
        rows[k] = maniF8Add(va[k], maniF8Mul(maniF8Sub(vb[k], va[k]), t));
    }
    Scatter(g, rows, first, 3);
}

// The walk over the kinds' channels: the pose, the bones listed (or every
// one), the lanes' bones and the skeleton's bone count, the animated
// rotations' dropped components, the two samples' walkers (sharing their
// segment's rates and ranges when both are in it) or caches, how far
// along the lanes, constants and clip ranges it is.
typedef struct Sampling
{
    const maniClip* clip;
    const maniBoneList* list;
    float* locals;
    const uint8_t* lanes;
    uint32_t bones;
    const uint8_t* dropped;
    Walker a;
    Walker b;
    bool shared;
    const float* cacheA;
    const float* cacheB;
    const uint8_t* constant;
    const uint8_t* ranges;
    float alpha;
} Sampling;

MANI_NODISCARD static bool Listed(const Sampling* s, uint32_t bone, uint32_t* next)
{
    return s->list == NULL || maniBoneListed(s->list, bone, next);
}

// The dropped component as a float, by its 2 bits in the forms.
static const float kDropped[4] = {3.0f, 2.0f, 1.0f, 0.0f};

// A group's lane for the entry-th of a kind's animated channels and its
// bone; a rotation's dropped component.
static void Lane(Group* g, const Sampling* s, uint32_t kind, uint32_t bone, uint32_t entry)
{
    MANI_ASSERT(g->count < LANES && bone < s->clip->skeletonBoneCount);
    uint32_t i = g->count++;
    g->bones[i] = bone;
    g->slots[i] = maniPoseSlot(s->locals, bone);
    g->entries[i] = entry;
    if (kind == maniClipKindRotation)
    {
        g->dropped[i] = kDropped[maniCompressedDroppedField(s->dropped, entry)];
    }
}

// The next lane's bone.
static uint32_t NextBone(Sampling* s)
{
    uint32_t bone = maniCompressedLaneBone(s->lanes, s->bones);
    s->lanes += 2;
    return bone;
}

static void LoadRows(const float (*rows)[LANES], uint32_t count, manif8* out)
{
    for (uint32_t k = 0; k < count; ++k)
    {
        out[k] = maniF8Load(rows[k]);
    }
}

// n constants of `width` components from slot component `first` into
// their bones' slots, as the file holds them (what a sample of each is:
// clip_file.h). Inlined at a fixed width a kind.
static inline void ConstantRun(Sampling* s, uint32_t n, uint32_t first, uint32_t width)
{
    uint32_t next = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        uint32_t bone = NextBone(s);
        const uint8_t* value = s->constant;
        s->constant += 4 * (size_t)width;
        if (!Listed(s, bone, &next))
        {
            continue;
        }
        float* slot = maniPoseSlot(s->locals, bone) + (size_t)first * LANES;
        for (uint32_t k = 0; k < width; ++k)
        {
            slot[k * LANES] = LoadF32(value + 4 * k);
        }
    }
}

// One kind's constants into their bones' slots.
static void Constants(Sampling* s, uint32_t kind)
{
    uint32_t n = s->clip->constantKinds[kind];
    if (kind == maniClipKindRotation)
    {
        ConstantRun(s, n, 3, 4);
        return;
    }
    ConstantRun(s, n, maniChannelFirst(maniClipKindChannel(kind)), 3);
}

// A group's clip ranges, its lanes in block `first` of n sub-tracks
// (count of them): as rows when the group is the whole block (per
// component its count minimums, then per component its count extents:
// maniClipRangeAt), else lane by lane.
static void GroupRanges(Group* g, const uint8_t* ranges, uint32_t n, uint32_t first, uint32_t count)
{
    MANI_ASSERT(g->count >= 1 && g->count <= count && first + count <= n);
    const uint8_t* block = ranges + maniClipRangeAt(n, 3, first, 0, 0);
    if (g->count == LANES)
    {
        // A whole block of eight: six rows of a fixed size.
        memcpy(g->minimum, block, sizeof g->minimum);
        memcpy(g->extent, block + sizeof g->minimum, sizeof g->extent);
        return;
    }
    if (g->count == count)
    {
        for (uint32_t k = 0; k < 3; ++k)
        {
            memcpy(g->minimum[k], block + 4 * (size_t)k * count, 4 * (size_t)count);
            memcpy(g->extent[k], block + 4 * (size_t)(3 + k) * count, 4 * (size_t)count);
        }
        return;
    }
    for (uint32_t k = 0; k < 3; ++k)
    {
        for (uint32_t i = 0; i < g->count; ++i)
        {
            g->minimum[k][i] = LoadF32(ranges + maniClipRangeAt(n, 3, g->entries[i], k, 0));
            g->extent[k][i] = LoadF32(ranges + maniClipRangeAt(n, 3, g->entries[i], k, 1));
        }
    }
}

// A group's two samples' values interpolated into its slots.
static void Interpolate(const Group* g, uint32_t kind, const manif8* qa, const manif8* qb,
                        float alpha)
{
    if (kind == maniClipKindRotation)
    {
        Rotations(g, qa, qb, alpha);
        return;
    }
    Vectors(g, qa, qb, alpha, maniChannelFirst(maniClipKindChannel(kind)));
}

// A group whose coded values, scales and clip ranges are in place:
// decoded at both samples, interpolated, into the slots.
static void DecodePlace(const Sampling* s, const Group* g, uint32_t kind)
{
    bool rotation = kind == maniClipKindRotation;
    manif8 qa[4];
    manif8 qb[4];
    Ranges ra;
    Ranges rb;
    bool several = s->a.several;
    if (several)
    {
        RangesOf(&g->sa, &ra);
        if (!s->shared)
        {
            RangesOf(&g->sb, &rb);
        }
    }
    const float* dropped = rotation ? g->dropped : NULL;
    Decoded(g->qa, &g->sa, several ? &ra : NULL, g->minimum, g->extent, dropped, qa);
    Decoded(g->qb, s->shared ? &g->sa : &g->sb, several ? (s->shared ? &ra : &rb) : NULL,
            g->minimum, g->extent, dropped, qb);
    Interpolate(g, kind, qa, qb, s->alpha);
}

// The next animated sub-track at both samples into a lane: a pair in one
// segment shares its rate and ranges, so its scale is coded once.
static void CodePair(Sampling* s, Group* g, uint32_t lane)
{
    if (!s->shared)
    {
        CodeOne(&s->a, &g->sa, g->qa, lane);
        CodeOne(&s->b, &g->sb, g->qb, lane);
        return;
    }
    Walker* a = &s->a;
    uint32_t rate = Rate(*a->rates++);
    MANI_ASSERT(lane < LANES);
    const uint8_t* segment = a->ranges;
    a->ranges += a->several ? 6 : 0;
    ScaleLane(&g->sa, lane, rate, segment, a->several);
    Read(a, rate, segment, g->qa, lane);
    Read(&s->b, rate, segment, g->qb, lane);
    uint64_t bits = 3 * (uint64_t)maniCodecBits(rate);
    a->bit += bits;
    s->b.bit += bits;
}

// Both samples moved past an animated sub-track unread.
static void PassPair(Sampling* s)
{
    if (!s->shared)
    {
        Pass(&s->a, 3);
        Pass(&s->b, 3);
        return;
    }
    uint64_t bits = 3 * (uint64_t)maniCodecBits(Rate(*s->a.rates));
    Pass(&s->a, 3);
    s->b.bit += bits;
}

// The listed lanes of block `first` (count sub-tracks of a kind) into a
// group: their coded values at both samples, or the caches'; an unlisted
// lane's bits passed unread.
static void Collect(Sampling* s, Group* g, uint32_t kind, uint32_t first, uint32_t count,
                    uint32_t* next)
{
    uint32_t width = kind == maniClipKindRotation ? 4 : 3;
    bool cached = s->cacheA != NULL;
    g->count = 0;
    for (uint32_t i = first; i < first + count; ++i)
    {
        uint32_t bone = NextBone(s);
        bool listed = Listed(s, bone, next);
        if (cached)
        {
            for (uint32_t k = 0; listed && k < width; ++k)
            {
                g->qa[k][g->count] = s->cacheA[k];
                g->qb[k][g->count] = s->cacheB[k];
            }
            s->cacheA += width;
            s->cacheB += width;
        }
        else if (listed)
        {
            CodePair(s, g, g->count);
        }
        else
        {
            PassPair(s);
        }
        if (listed)
        {
            Lane(g, s, kind, bone, i);
        }
    }
}

// One kind's animated sub-tracks, a block of eight lanes at a time on a
// group of its own: the block's listed lanes decoded at both samples (or
// as the caches hold them), interpolated, into the slots. Lanes past a
// group's count hold zeros or an earlier block's values, finite and never
// stored.
static void Animated(Sampling* s, uint32_t kind)
{
    uint32_t n = s->clip->animatedKinds[kind];
    bool clean = false;
    uint32_t next = 0;
    Group g;
    for (uint32_t first = 0; first < n; first += LANES)
    {
        uint32_t count = n - first < LANES ? n - first : LANES;
        if (!clean && (count < LANES || s->list != NULL))
        {
            memset(&g, 0, sizeof g);
        }
        clean = true;
        Collect(s, &g, kind, first, count, &next);
        if (g.count == 0)
        {
            continue;
        }
        if (s->cacheA != NULL)
        {
            uint32_t rows = kind == maniClipKindRotation ? 4 : 3;
            manif8 qa[4];
            manif8 qb[4];
            LoadRows(g.qa, rows, qa);
            LoadRows(g.qb, rows, qb);
            Interpolate(&g, kind, qa, qb, s->alpha);
            continue;
        }
        GroupRanges(&g, s->ranges, n, first, count);
        DecodePlace(s, &g, kind);
    }
    s->ranges += 24 * (size_t)n;
}

// Every bone's (or listed bone's) slots at its rest, the identity for a
// difference, as maniSlotRest writes them channel by channel; a whole
// pose's rests copied whole from the skeleton's rest groups (the last
// group's padding lanes the identity, as the pose's are).
static void FillRests(float* locals, const maniSkeleton* skeleton, uint32_t bones, bool identity,
                      const maniBoneList* list)
{
    static const float kIdentity[MANI_POSE_COMPONENTS] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                          0.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    if (list == NULL && !identity)
    {
        size_t groups = ((size_t)bones + MANI_POSE_GROUP_BONES - 1) / MANI_POSE_GROUP_BONES;
        memcpy(locals, maniSkeletonSection(skeleton, maniSkeletonRestGroups),
               groups * MANI_POSE_GROUP_BONES * MANI_POSE_COMPONENTS * sizeof(float));
        return;
    }
    uint32_t next = 0;
    for (uint32_t bone = 0; bone < bones; ++bone)
    {
        if (list != NULL && !maniBoneListed(list, bone, &next))
        {
            continue;
        }
        const float* rest = kIdentity;
        float values[MANI_POSE_COMPONENTS];
        if (!identity)
        {
            memcpy(values,
                   maniSkeletonSection(skeleton, maniSkeletonRests) +
                       MANI_POSE_COMPONENTS * sizeof(float) * (size_t)bone,
                   sizeof values);
            rest = values;
        }
        maniPoseSlotPut(maniPoseSlot(locals, bone), 0, rest, MANI_POSE_COMPONENTS);
    }
}

void maniSampleCompressedBones(const maniClip* clip, const maniSkeleton* skeleton,
                               const maniClipPair* pair, const maniBoneList* list, maniPose* pose)
{
    // The caches hold both samples, or the walkers read them.
    bool cached = pair->cacheA != NULL && pair->cacheB != NULL;
    MANI_ASSERT(skeleton->boneCount == clip->skeletonBoneCount && pair->alpha >= 0.0f &&
                pair->alpha <= 1.0f);
    MANI_ASSERT(cached || (pair->first < clip->sampleCount && pair->second < clip->sampleCount));
    Sampling s = {.clip = clip,
                  .list = list,
                  .locals = maniPoseLocals(pose),
                  .lanes = maniCompressedLanes(clip),
                  .bones = clip->skeletonBoneCount,
                  .dropped = maniCompressedDropped(clip),
                  .cacheA = cached ? pair->cacheA : NULL,
                  .cacheB = cached ? pair->cacheB : NULL,
                  .constant = maniClipSection(clip, maniClipTagConstants),
                  .ranges = maniClipSection(clip, maniClipTagRanges),
                  .alpha = pair->alpha};
    if (!cached)
    {
        s.a = WalkerAt(clip, pair->first, false);
        s.b = WalkerAt(clip, pair->second, false);
        s.shared = s.a.rates == s.b.rates;
    }
    // Every bone (or listed one) at rest, then each kind's stored
    // channels over their rests: an unlisted bone's are passed unread.
    FillRests(s.locals, skeleton, clip->skeletonBoneCount, clip->additive != maniAdditiveNone,
              list);
    for (uint32_t kind = 0; kind < maniClipKinds; ++kind)
    {
        Constants(&s, kind);
        Animated(&s, kind);
    }
    // The walk took every bone channel's lane, constant, clip range and
    // rate, and stopped at the floats'.
    MANI_ASSERT(s.lanes == maniCompressedDropped(clip) &&
                s.constant == maniClipSection(clip, maniClipTagConstants) +
                                  maniCompressedConstantChannelBytes(clip) &&
                s.ranges ==
                    maniClipSection(clip, maniClipTagRanges) + 24 * (size_t)clip->animatedChannels);
    MANI_ASSERT(cached || s.a.rates == WalkerAt(clip, pair->first, true).rates);
    maniPoseMarkStale(pose);
}

void maniSampleCompressedFloats(const maniClip* clip, const maniClipPair* pair, float* values)
{
    const float* cacheA = pair->floatsA;
    const float* cacheB = pair->floatsB;
    bool cached = cacheA != NULL && cacheB != NULL;
    // The bone channels' constants and ranges come first.
    const uint8_t* constant =
        maniClipSection(clip, maniClipTagConstants) + maniCompressedConstantChannelBytes(clip);
    const uint8_t* ranges =
        maniClipSection(clip, maniClipTagRanges) + 24 * (size_t)clip->animatedChannels;
    Walker a = {0};
    Walker b = {0};
    if (!cached)
    {
        a = WalkerAt(clip, pair->first, true);
        b = WalkerAt(clip, pair->second, true);
    }
    // The float constants the section holds past the bone channels', and
    // the animated floats the view counts: forms in bytes changed since
    // the open may claim more of either, which read as 0.
    const uint8_t* forms = maniCompressedFloatForms(clip);
    uint64_t constants = (maniClipSectionSize(clip, maniClipTagConstants) -
                          maniCompressedConstantChannelBytes(clip)) /
                         4;
    const uint8_t* floatTracks = maniClipSection(clip, maniClipTagFloatTracks);
    float alpha = pair->alpha;
    uint32_t n = clip->animatedFloats;
    uint32_t j = 0;
    uint64_t k = 0;
    for (uint32_t i = 0; i < clip->floatTrackCount; ++i)
    {
        float va = 0.0f;
        float vb = 0.0f;
        bool held = forms[i] == maniClipFormConstant;
        bool within = held ? k < constants : j < n;
        if (within && held)
        {
            va = LoadF32(constant + 4 * k++);
            vb = va;
        }
        else if (within && cached)
        {
            va = *cacheA++;
            vb = *cacheB++;
            ++j;
        }
        else if (within)
        {
            float minimum = LoadF32(ranges + maniClipRangeAt(n, 1, j, 0, 0));
            float extent = LoadF32(ranges + maniClipRangeAt(n, 1, j, 0, 1));
            va = DecodeFloat(&a, minimum, extent);
            vb = DecodeFloat(&b, minimum, extent);
            ++j;
        }
        bool step = maniLoadU32(floatTracks + (size_t)i * MANI_CLIP_NAMED_TRACK_SIZE + 16) != 0;
        values[i] = step ? (alpha < 1.0f ? va : vb) : va + (vb - va) * alpha;
    }
}

uint32_t maniCompressedSampleFloats(const maniClip* clip)
{
    uint32_t rotations = clip->animatedKinds[maniClipKindRotation];
    return 4 * rotations + 3 * (clip->animatedChannels - rotations) + clip->animatedFloats;
}

// Decoded rows of a group's lanes into out, a lane's width floats
// together.
static void Together(const Group* g, const manif8* values, uint32_t width, float* out)
{
    float rows[4][LANES];
    for (uint32_t k = 0; k < width; ++k)
    {
        maniF8Store(rows[k], values[k]);
    }
    for (uint32_t i = 0; i < g->count; ++i)
    {
        for (uint32_t k = 0; k < width; ++k)
        {
            out[width * i + k] = rows[k][i];
        }
    }
}

// The next g->count animated sub-tracks at a walker, block `first` of a
// kind's n, decoded: a rotation rebuilt (four rows), a vector (three).
static void DecodeBlock(Walker* w, Group* g, const uint8_t* ranges, uint32_t n, uint32_t first,
                        bool rotation, manif8 q[4])
{
    for (uint32_t i = 0; i < g->count; ++i)
    {
        CodeOne(w, &g->sa, g->qa, i);
    }
    GroupRanges(g, ranges, n, first, g->count);
    Ranges r;
    if (w->several)
    {
        RangesOf(&g->sa, &r);
    }
    Decoded(g->qa, &g->sa, w->several ? &r : NULL, g->minimum, g->extent,
            rotation ? g->dropped : NULL, q);
}

#if defined(MANI_CLIP_LANES)
// Decoded rows of a kind into its lanes' slots of a pose's groups; the
// lanes past them.
static MANI_NOINLINE const uint8_t* Placed(Group* g, const manif8* q, uint32_t kind,
                                           const uint8_t* lanes, uint32_t bones, float* groups)
{
    for (uint32_t i = 0; i < g->count; ++i, lanes += 2)
    {
        g->bones[i] = maniCompressedLaneBone(lanes, bones);
        g->slots[i] = maniPoseSlot(groups, g->bones[i]);
    }
    Scatter(g, q, maniChannelFirst(maniClipKindChannel(kind)),
            kind == maniClipKindRotation ? 4 : 3);
    return lanes;
}
#endif

void maniDecodeCompressedSample(const maniClip* clip, uint32_t sample, float* groups, float* out)
{
    MANI_ASSERT(sample < clip->sampleCount);
    Walker w = WalkerAt(clip, sample, false);
    const uint8_t* ranges = maniClipSection(clip, maniClipTagRanges);
    const uint8_t* dropped = maniCompressedDropped(clip);
#if defined(MANI_CLIP_LANES)
    const uint8_t* lanes = maniCompressedLanes(clip);
#else
    MANI_ASSERT(groups == NULL);
    (void)groups;
#endif
    Group g;
    memset(&g, 0, sizeof g);
    for (uint32_t kind = 0; kind < maniClipKinds; ++kind)
    {
        bool rotation = kind == maniClipKindRotation;
        uint32_t width = rotation ? 4 : 3;
        uint32_t n = clip->animatedKinds[kind];
#if defined(MANI_CLIP_LANES)
        // The kind's constants' lanes come first.
        lanes += 2 * (size_t)clip->constantKinds[kind];
#endif
        for (uint32_t first = 0; first < n; first += LANES)
        {
            g.count = n - first < LANES ? n - first : LANES;
            for (uint32_t i = 0; rotation && i < g.count; ++i)
            {
                g.dropped[i] = kDropped[maniCompressedDroppedField(dropped, first + i)];
            }
            manif8 q[4];
            DecodeBlock(&w, &g, ranges, n, first, rotation, q);
#if defined(MANI_CLIP_LANES)
            if (groups != NULL)
            {
                lanes = Placed(&g, q, kind, lanes, clip->skeletonBoneCount, groups);
                continue;
            }
#endif
            Together(&g, q, width, out);
            out += (size_t)width * g.count;
        }
        ranges += 24 * (size_t)n;
    }
    uint32_t n = clip->animatedFloats;
    for (uint32_t j = 0; j < n; ++j)
    {
        *out++ = DecodeFloat(&w, LoadF32(ranges + maniClipRangeAt(n, 1, j, 0, 0)),
                             LoadF32(ranges + maniClipRangeAt(n, 1, j, 0, 1)));
    }
    // Every sub-track's rate read: the rates end where the ranges begin.
    MANI_ASSERT(w.rates == WalkerAt(clip, sample, false).ranges);
}
