// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The morph job: streams copied, their attributes' weighted deltas added
// in target order, directions renormalized. On targets with four-lane
// vectors dense deltas over tightly packed streams go four floats at a
// time and directions four vertices at a time, to the scalar code's bits.

#include "bytes.h"
#include "fpenv.h"
#include "invariant.h"
#include "morph_file.h"
#include "morph_view.h"
#include "simd.h"
#include "skin_lanes.h"

#include "maul-anim/base.h"
#include "maul-anim/morph.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static float LoadF32(const uint8_t* p)
{
    float v = 0.0f;
    memcpy(&v, p, sizeof v);
    return v;
}

MANI_NODISCARD static bool Finite(float value)
{
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7F800000u) != 0x7F800000u;
}

// The components a stream of the semantic may have: positions and
// normals 3, tangents 4, texture coordinates 2, colors 3 or 4.
MANI_NODISCARD static bool Components(maniMorphSemantic semantic, uint32_t components)
{
    switch (semantic)
    {
    case maniMorphPosition:
    case maniMorphNormal:
        return components == 3;
    case maniMorphTangent:
        return components == 4;
    case maniMorphTexcoord:
        return components == 2;
    case maniMorphColor:
        return components == 3 || components == 4;
    default:
        return false;
    }
}

// A stream the job takes: pointers, a known semantic and set, its
// components, strides wide enough.
MANI_NODISCARD static bool StreamValid(const maniMorphStream* s)
{
    size_t width = 4 * (size_t)s->components;
    return s->in != NULL && s->out != NULL && Components(s->semantic, s->components) &&
           ((uint32_t)s->semantic > maniMorphTangent || s->set == 0) && s->inStride >= width &&
           s->outStride >= width;
}

MANI_NODISCARD static bool JobValid(const maniMorphJob* job)
{
    if (job == NULL || !maniMorphTargetsValid(job->targets) || job->weights == NULL ||
        (job->streams == NULL && job->streamCount > 0) || job->first > job->targets->vertexCount ||
        job->count > job->targets->vertexCount - job->first)
    {
        return false;
    }
    for (uint32_t t = 0; t < job->targets->targetCount; ++t)
    {
        if (!Finite(job->weights[t]))
        {
            return false;
        }
    }
    for (uint32_t i = 0; i < job->streamCount; ++i)
    {
        if (!StreamValid(&job->streams[i]))
        {
            return false;
        }
    }
    return true;
}

// The table's entry for a stream's semantic and set, or
// MANI_MAX_MORPH_ATTRIBUTES for none.
static uint32_t Slot(const maniMorphTargets* m, const maniMorphStream* s)
{
    for (uint32_t a = 0; a < m->attributeCount; ++a)
    {
        uint32_t set = 0;
        if (maniMorphAttribute(m, a, &set) == s->semantic && set == s->set)
        {
            return a;
        }
    }
    return MANI_MAX_MORPH_ATTRIBUTES;
}

// Where a target's deltas for one table entry begin, in floats from the
// deltas' start: past the entries below it that it holds. UINT64_MAX for
// a start in bytes changed since the open past what 64 bits hold.
static uint64_t SlotDeltas(const maniMorphTargets* m, const uint8_t* e, uint32_t slot)
{
    uint32_t mask = maniLoadU32(e + 4);
    uint64_t count = maniLoadU32(e + 8);
    uint64_t at = maniLoadU64(e + 24);
    MANI_ASSERT(slot < m->attributeCount);
    for (uint32_t a = 0; a < slot; ++a)
    {
        uint32_t semantic = maniMorphAttribute(m, a, NULL);
        uint64_t floats = ((mask >> a) & 1u) != 0 ? count * maniMorphWidth(semantic) : 0;
        at = at <= UINT64_MAX - floats ? at + floats : UINT64_MAX;
    }
    return at;
}

// The first of a sparse target's indices at or past vertex.
static uint32_t LowerBound(const uint8_t* indices, uint32_t count, uint32_t vertex)
{
    uint32_t low = 0;
    uint32_t high = count;
    while (low < high)
    {
        uint32_t mid = low + (high - low) / 2;
        if (maniLoadU32(indices + 4 * (size_t)mid) < vertex)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    return low;
}

// One target's deltas for one stream, read once so the stores through
// the output (bytes, which may alias anything) reload nothing: the
// deltas and, for a sparse target, the vertices they are for (NULL for a
// dense one, vertex v's deltas at v), the next delta to add, the deltas'
// stride and the weight.
typedef struct Run
{
    const uint8_t* deltas;
    const uint8_t* indices;
    size_t stride;
    uint32_t count;
    uint32_t next;
    float weight;
} Run;

// A stream's vertices in a block: where the block's first is written, the
// stride and the floats a vertex takes.
typedef struct Block
{
    uint8_t* out;
    size_t stride;
    uint32_t floats;
    uint32_t first;
    uint32_t count;
} Block;

static void AddFloat(uint8_t* out, const uint8_t* delta, float weight)
{
    float x = LoadF32(out) + LoadF32(delta) * weight;
    memcpy(out, &x, sizeof x);
}

static inline void AddDelta(uint8_t* out, const uint8_t* delta, float weight, uint32_t floats)
{
    if (floats == 3)
    {
        // Written out: positions and normals, unrolled at every level. Not
        // a register: three floats go into one through the stack where
        // GCC builds for NEON, which costs more than it saves.
        AddFloat(out, delta, weight);
        AddFloat(out + 4, delta + 4, weight);
        AddFloat(out + 8, delta + 8, weight);
        return;
    }
    for (uint32_t k = 0; k < floats; ++k)
    {
        AddFloat(out + 4 * k, delta + 4 * k, weight);
    }
}

// A sparse target's deltas from the run's next to stop onto the block's
// vertices. Indices in bytes changed since the open may be out of order:
// one outside the block is held at its last vertex, within the stream.
static inline void AddSparse(Block b, Run r, uint32_t stop, uint32_t floats)
{
    uint32_t last = b.count - 1;
    for (uint32_t i = r.next; i < stop; ++i)
    {
        uint32_t at = maniLoadU32(r.indices + 4 * (size_t)i) - b.first;
        at = at < last ? at : last;
        AddDelta(b.out + (size_t)at * b.stride, r.deltas + r.stride * i, r.weight, floats);
    }
}

// Dense deltas over a stream as tightly packed as they are, as one run of
// floats; the count of the vertices done, the rest the caller's.
static uint32_t AddPacked(Block b, Run r, const uint8_t* deltas)
{
#if !defined(MANI_SIMD4_SCALAR)
    if (b.stride == r.stride && r.stride == 4 * (size_t)b.floats)
    {
        manif4 weight = maniF4Set1(r.weight);
        // Four vertices are as many registers as a vertex has floats.
        uint32_t done = b.count - b.count % 4;
        size_t bytes = (size_t)done * r.stride;
        for (size_t at = 0; at < bytes; at += 16)
        {
            float x[4];
            float d[4];
            memcpy(x, b.out + at, sizeof x);
            memcpy(d, deltas + at, sizeof d);
            maniF4Store(x, maniF4Add(maniF4Load(x), maniF4Mul(maniF4Load(d), weight)));
            memcpy(b.out + at, x, sizeof x);
        }
        return done;
    }
#endif
    (void)b;
    (void)r;
    (void)deltas;
    return 0;
}

// A run's deltas onto the block's vertices; the run's next after them.
static MANI_NOINLINE uint32_t AddRun(Block b, Run r)
{
    if (r.indices == NULL)
    {
        const uint8_t* deltas = r.deltas + r.stride * b.first;
        for (uint32_t i = AddPacked(b, r, deltas); i < b.count; ++i)
        {
            AddDelta(b.out + (size_t)i * b.stride, deltas + r.stride * i, r.weight, b.floats);
        }
        return 0;
    }
    // The first index at or past the block's end, searched from next on.
    uint32_t stop =
        r.next + LowerBound(r.indices + 4 * (size_t)r.next, r.count - r.next, b.first + b.count);
    // Positions and normals apart, so their loop knows its width.
    if (b.floats == 3)
    {
        AddSparse(b, r, stop, 3);
    }
    else
    {
        AddSparse(b, r, stop, b.floats);
    }
    return stop;
}

// One target's run over the job's range for a stream in a slot; false
// for a target that adds nothing to it.
MANI_NODISCARD static bool RunOf(const maniMorphJob* job, uint32_t t, uint32_t slot, uint32_t width,
                                 Run* out)
{
    const maniMorphTargets* m = job->targets;
    const uint8_t* e = maniMorphTargetEntry(m, t);
    if (job->weights[t] == 0.0f || ((maniLoadU32(e + 4) >> slot) & 1u) == 0)
    {
        return false;
    }
    bool dense = maniLoadU32(e + 12) == MANI_MORPH_DENSE;
    uint64_t index = maniLoadU64(e + 16);
    uint32_t count = maniLoadU32(e + 8);
    // In bytes changed since the open a target may claim deltas or indices
    // past their sections, or a dense count other than the vertices: such
    // a target adds nothing.
    uint64_t at = SlotDeltas(m, e, slot);
    uint64_t deltaBytes = maniMorphSectionSize(m, maniMorphTagDeltas);
    uint64_t indexBytes = maniMorphSectionSize(m, maniMorphTagIndices);
    if (at > deltaBytes / 4 || !maniViewFits(4 * at, (uint64_t)count * 4 * width, deltaBytes) ||
        (dense
             ? count != m->vertexCount
             : index > indexBytes / 4 || !maniViewFits(4 * index, 4 * (uint64_t)count, indexBytes)))
    {
        return false;
    }
    const uint8_t* indices = dense ? NULL : maniMorphSection(m, maniMorphTagIndices) + 4 * index;
    *out = (Run){.deltas = maniMorphSection(m, maniMorphTagDeltas) + 4 * at,
                 .indices = indices,
                 .stride = 4 * (size_t)width,
                 .count = count,
                 .next = dense ? 0 : LowerBound(indices, count, job->first),
                 .weight = job->weights[t]};
    return true;
}

// x, y, z to unit length; zero when the length is 0 or past binary32's
// range.
static void Renormalize(uint8_t* p)
{
    float v[3];
    memcpy(v, p, sizeof v);
    float squared = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2];
    bool usable = squared > 0.0f && squared <= FLT_MAX;
    float inverse = usable ? 1.0f / sqrtf(squared) : 0.0f;
    for (int k = 0; k < 3; ++k)
    {
        v[k] = usable ? v[k] * inverse : 0.0f;
    }
    memcpy(p, v, sizeof v);
}

// Renormalize for the vertices of a range in fours; the count of those
// done.
static uint32_t RenormalizeLanes(uint8_t* out, size_t stride, uint32_t count)
{
#if !defined(MANI_SIMD4_SCALAR)
    uint32_t done = count - count % MANI_SKIN_LANES;
    manif4 zero = maniF4Zero();
    manif4 one = maniF4Set1(1.0f);
    manif4 past = maniF4Set1(INFINITY);
    for (uint32_t i = 0; i < done; i += MANI_SKIN_LANES)
    {
        uint8_t* p = out + (size_t)i * stride;
        manif4 v[4];
        for (int k = 0; k < 3; ++k)
        {
            const uint8_t* q = p + 4 * (size_t)k;
            v[k] = maniF4Set(LoadF32(q), LoadF32(q + stride), LoadF32(q + 2 * stride),
                             LoadF32(q + 3 * stride));
        }
        manif4 squared = maniSkinSum3(v[0], v[0], v[1], v[1], v[2], v[2]);
        manif4 usable = maniF4And(maniF4GT(squared, zero), maniF4LT(squared, past));
        manif4 inverse = maniF4Div(one, maniF4Sqrt(squared));
        for (int k = 0; k < 3; ++k)
        {
            v[k] = maniF4And(usable, maniF4Mul(v[k], inverse));
        }
        v[3] = zero;
        maniSkinTranspose(v);
        for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
        {
            float lanes[4];
            maniF4Store(lanes, v[lane]);
            memcpy(p + lane * stride, lanes, 12);
        }
    }
    return done;
#else
    (void)out;
    (void)stride;
    (void)count;
    return 0;
#endif
}

// A vertex's floats from in to out, read whole before written (as
// memmove, for a vertex that overlaps itself).
static void CopyVertex(uint8_t* out, const uint8_t* in, uint32_t floats)
{
    MANI_ASSERT(floats >= 2 && floats <= 4);
    float v[4];
    memcpy(v, in, 4 * (size_t)floats);
    memcpy(out, v, 4 * (size_t)floats);
}

// The vertices of a stream taken through a group of targets before the
// next vertices are: 24 KiB of positions packed tight, which a first
// cache holds from target to target.
#define BLOCK 2048u
// The targets of a group, their runs on the stack.
#define RUNS 32u

// A group's runs over the job's range, block by block: a vertex takes
// its targets in the same order whatever the blocks and the groups, so
// they change no bit.
static void AddRuns(const maniMorphJob* job, const maniMorphStream* s, uint32_t floats, Run* runs,
                    uint32_t runCount)
{
    Block b = {(uint8_t*)s->out, s->outStride, floats, job->first, 0};
    uint32_t left = job->count;
    for (; left > 0; left -= b.count, b.first += b.count, b.out += (size_t)b.count * b.stride)
    {
        b.count = left < BLOCK ? left : BLOCK;
        for (uint32_t k = 0; k < runCount; ++k)
        {
            runs[k].next = AddRun(b, runs[k]);
        }
    }
}

// Every target's deltas for the stream's slot, in target order.
static void AddTargets(const maniMorphJob* job, const maniMorphStream* s, uint32_t slot)
{
    uint32_t width = maniMorphWidth(s->semantic);
    // JobValid took only streams of 2 to 4 components; a table entry's
    // width is that of its semantic.
    MANI_ASSERT(width > 0 && width <= 4 && s->components <= 4);
    MANI_ASSERT(job->first + job->count <= job->targets->vertexCount);
    uint32_t floats = s->components < width ? s->components : width;
    uint32_t targetCount = job->targets->targetCount;
    Run runs[RUNS];
    uint32_t n = 0;
    for (uint32_t t = 0; t < targetCount; ++t)
    {
        n += RunOf(job, t, slot, width, &runs[n]) ? 1 : 0;
        if (n == RUNS)
        {
            AddRuns(job, s, floats, runs, n);
            n = 0;
        }
    }
    AddRuns(job, s, floats, runs, n);
}

// One stream over the range: copied, its attribute's targets added in
// order, directions renormalized. The stream's fields are read once: the
// stores go through bytes, which may alias them.
static void ApplyStream(const maniMorphJob* job, const maniMorphStream* s)
{
    uint8_t* out = (uint8_t*)s->out;
    const uint8_t* in = (const uint8_t*)s->in;
    size_t inStride = s->inStride;
    size_t outStride = s->outStride;
    uint32_t floats = s->components;
    uint32_t count = job->count;
    for (uint32_t i = 0; i < count && in != out; ++i)
    {
        if (floats == 3)
        {
            CopyVertex(out + (size_t)i * outStride, in + (size_t)i * inStride, 3);
        }
        else
        {
            CopyVertex(out + (size_t)i * outStride, in + (size_t)i * inStride, floats);
        }
    }
    uint32_t slot = Slot(job->targets, s);
    if (slot < MANI_MAX_MORPH_ATTRIBUTES)
    {
        AddTargets(job, s, slot);
    }
    bool direction = s->semantic == maniMorphNormal || s->semantic == maniMorphTangent;
    for (uint32_t i = direction ? RenormalizeLanes(out, outStride, count) : count; i < count; ++i)
    {
        Renormalize(out + (size_t)i * outStride);
    }
}

static MANI_NOINLINE maniResult ApplyMorphTargetsWork(const maniMorphJob* job)
{
    if (!JobValid(job))
    {
        return mani_errorInvalid;
    }
    for (uint32_t k = 0; k < job->streamCount; ++k)
    {
        ApplyStream(job, &job->streams[k]);
    }
    return mani_success;
}

maniResult maniApplyMorphTargets(const maniMorphJob* job)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = ApplyMorphTargetsWork(job);
    maniFloatEnvLeave(env);
    return result;
}
