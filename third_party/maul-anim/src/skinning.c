// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Skinning jobs. Every method makes each vertex's matrix, then
// applies it to the vertex's streams. Linear: the palette matrices summed
// at their weights in the influences' order (the heaviest first, stopping
// at the first weight of 0). Dual quaternion: the scale and shear parts
// summed the same way, the dual quaternions blended in the first's
// hemisphere and normalized, the matrix [R S | t]. Blended: the two at
// FBX's per-vertex weight. Centers of rotation: the dual quaternion's
// rotation and scale, the translation carrying the scaled center where
// the rigid parts' linear blend takes it. Binary32 in a fixed order, so
// the same bits on every platform.
//
// Four vertices go at once where the target has four-lane vectors
// (skin_lanes.h), to the scalar code's bits; the scalar code serves the
// vertices past the last four, any four with one without weight, and
// the lengths no normal binary32 holds.

#include "maul-anim/skinning.h"

#include "bytes.h"
#include "decompose.h"
#include "fpenv.h"
#include "influence_file.h"
#include "influences_view.h"
#include "simd.h"
#include "skin_lanes.h"
#include "vecmath.h"

#include "maul-anim/base.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static float LoadF32(const uint8_t* p)
{
    float v = 0.0f;
    memcpy(&v, p, sizeof v);
    return v;
}

MANI_NODISCARD static bool StreamValid(const maniSkinStream* s)
{
    size_t width = s->kind == maniStreamTangent ? 16 : 12;
    return s->in != NULL && s->out != NULL && (uint32_t)s->kind <= maniStreamTangent &&
           s->inStride >= width && s->outStride >= width;
}

// The job's arguments checked before anything is written; the palettes
// the method reads given.
MANI_NODISCARD static bool JobValid(const maniSkinJob* job, bool linear, bool dual)
{
    if (job == NULL || !maniInfluencesValid(job->influences) || (linear && job->palette == NULL) ||
        (dual && job->dualQuaternions == NULL) || (job->streams == NULL && job->streamCount > 0) ||
        job->paletteCount != job->influences->skinJointCount ||
        job->first > job->influences->vertexCount ||
        job->count > job->influences->vertexCount - job->first)
    {
        return false;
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

// A vertex's matrix: its influences' palette matrices at their weights;
// false (m untouched) for a vertex without weight.
MANI_NODISCARD static bool Blend(const maniSkinJob* job, uint32_t vertex, float m[12])
{
    const maniInfluences* v = job->influences;
    uint32_t per = v->groupCount * MANI_INFLUENCE_GROUP;
    size_t base = (size_t)vertex * per;
    float w = LoadF32(maniInfluencesSection(v, maniInfluencesWeights) + 4 * base);
    if (w == 0.0f)
    {
        return false;
    }
    const float* p = job->palette[maniInfluencesJoint(v, base)].m;
    for (int k = 0; k < 12; ++k)
    {
        m[k] = p[k] * w;
    }
    for (uint32_t slot = 1; slot < per; ++slot)
    {
        w = LoadF32(maniInfluencesSection(v, maniInfluencesWeights) + 4 * (base + slot));
        if (w == 0.0f)
        {
            break;
        }
        p = job->palette[maniInfluencesJoint(v, base + slot)].m;
        for (int k = 0; k < 12; ++k)
        {
            m[k] += p[k] * w;
        }
    }
    return true;
}

// R times S into m's 3x3 part, S's rows at scale[0..2], [4..6], [8..10].
static void RotateScale(const maniAffine* r, const float scale[12], float m[12])
{
    for (int c = 0; c < 3; ++c)
    {
        for (int k = 0; k < 3; ++k)
        {
            m[3 * c + k] =
                (r->m[k] * scale[c] + r->m[3 + k] * scale[4 + c]) + r->m[6 + k] * scale[8 + c];
        }
    }
}

// A dual quaternion palette entry: real, dual, S's rows.
#define DUAL_FLOATS 20

// A vertex's dual quaternion matrix: S summed at the weights, the dual
// quaternions summed in the first's hemisphere, normalized, as [R S | t];
// false (m untouched) for a vertex without weight.
MANI_NODISCARD static bool DualMatrix(const maniSkinJob* job, uint32_t vertex, float m[12])
{
    const maniInfluences* v = job->influences;
    uint32_t per = v->groupCount * MANI_INFLUENCE_GROUP;
    size_t base = (size_t)vertex * per;
    float real[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float dual[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float scale[12] = {0.0f};
    const float* lead = NULL;
    for (uint32_t slot = 0; slot < per; ++slot)
    {
        float w = LoadF32(maniInfluencesSection(v, maniInfluencesWeights) + 4 * (base + slot));
        if (w == 0.0f)
        {
            break;
        }
        const float* d =
            job->dualQuaternions + DUAL_FLOATS * (size_t)maniInfluencesJoint(v, base + slot);
        lead = lead == NULL ? d : lead;
        float dot = ((d[0] * lead[0] + d[1] * lead[1]) + d[2] * lead[2]) + d[3] * lead[3];
        float sw = dot < 0.0f ? -w : w;
        for (int k = 0; k < 4; ++k)
        {
            real[k] += d[k] * sw;
            dual[k] += d[4 + k] * sw;
        }
        for (int k = 0; k < 12; ++k)
        {
            scale[k] += d[8 + k] * w;
        }
    }
    if (lead == NULL)
    {
        return false;
    }
    float squared =
        ((real[0] * real[0] + real[1] * real[1]) + real[2] * real[2]) + real[3] * real[3];
    // The lead's weight is above 0 and every term agrees with it, so the
    // sum's length is at least that weight's.
    float inverse = 1.0f / sqrtf(squared);
    maniQuat q = {real[0] * inverse, real[1] * inverse, real[2] * inverse, real[3] * inverse};
    float e[4] = {dual[0] * inverse, dual[1] * inverse, dual[2] * inverse, dual[3] * inverse};
    // t = 2 (e q*), the vector part.
    float t[3] = {2.0f * (((e[0] * q.w - e[3] * q.x) - e[1] * q.z) + e[2] * q.y),
                  2.0f * (((e[1] * q.w - e[3] * q.y) - e[2] * q.x) + e[0] * q.z),
                  2.0f * (((e[2] * q.w - e[3] * q.z) - e[0] * q.y) + e[1] * q.x)};
    maniAffine r = maniAffineFromTrs((maniVec3){0.0f, 0.0f, 0.0f}, q, (maniVec3){1.0f, 1.0f, 1.0f});
    RotateScale(&r, scale, m);
    for (int c = 0; c < 3; ++c)
    {
        m[9 + c] = t[c];
    }
    return true;
}

// A vertex's matrix about its center of rotation: R S, and the
// translation sum w_j (R_j S c + t_j) - R S c; false for a vertex without
// weight.
MANI_NODISCARD static bool CenterMatrix(const maniSkinJob* job, uint32_t vertex, float m[12])
{
    const maniInfluences* v = job->influences;
    uint32_t per = v->groupCount * MANI_INFLUENCE_GROUP;
    size_t base = (size_t)vertex * per;
    float real[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float rigid[12] = {0.0f};
    float scale[12] = {0.0f};
    const float* lead = NULL;
    for (uint32_t slot = 0; slot < per; ++slot)
    {
        float w = LoadF32(maniInfluencesSection(v, maniInfluencesWeights) + 4 * (base + slot));
        if (w == 0.0f)
        {
            break;
        }
        uint32_t joint = maniInfluencesJoint(v, base + slot);
        const float* d = job->dualQuaternions + DUAL_FLOATS * (size_t)joint;
        lead = lead == NULL ? d : lead;
        float dot = ((d[0] * lead[0] + d[1] * lead[1]) + d[2] * lead[2]) + d[3] * lead[3];
        float sw = dot < 0.0f ? -w : w;
        for (int k = 0; k < 4; ++k)
        {
            real[k] += d[k] * sw;
        }
        // The rigid part [R_j | t_j] summed at the weights.
        maniAffine r =
            maniAffineFromTrs((maniVec3){0.0f, 0.0f, 0.0f}, (maniQuat){d[0], d[1], d[2], d[3]},
                              (maniVec3){1.0f, 1.0f, 1.0f});
        const float* t = job->palette[joint].m + 9;
        for (int k = 0; k < 9; ++k)
        {
            rigid[k] += r.m[k] * w;
        }
        for (int k = 0; k < 3; ++k)
        {
            rigid[9 + k] += t[k] * w;
        }
        for (int k = 0; k < 12; ++k)
        {
            scale[k] += d[8 + k] * w;
        }
    }
    if (lead == NULL)
    {
        return false;
    }
    float squared =
        ((real[0] * real[0] + real[1] * real[1]) + real[2] * real[2]) + real[3] * real[3];
    float inverse = 1.0f / sqrtf(squared);
    maniQuat q = {real[0] * inverse, real[1] * inverse, real[2] * inverse, real[3] * inverse};
    maniAffine r = maniAffineFromTrs((maniVec3){0.0f, 0.0f, 0.0f}, q, (maniVec3){1.0f, 1.0f, 1.0f});
    const uint8_t* cp = maniInfluencesSection(v, maniInfluencesCenters) + 12 * (size_t)vertex;
    const float c[3] = {LoadF32(cp), LoadF32(cp + 4), LoadF32(cp + 8)};
    float cs[3];
    for (int i = 0; i < 3; ++i)
    {
        cs[i] = (scale[4 * i] * c[0] + scale[4 * i + 1] * c[1]) + scale[4 * i + 2] * c[2];
    }
    RotateScale(&r, scale, m);
    for (int k = 0; k < 3; ++k)
    {
        float carried =
            ((rigid[k] * cs[0] + rigid[3 + k] * cs[1]) + rigid[6 + k] * cs[2]) + rigid[9 + k];
        float turned = (r.m[k] * cs[0] + r.m[3 + k] * cs[1]) + r.m[6 + k] * cs[2];
        m[9 + k] = carried - turned;
    }
    return true;
}

// v to unit length; zero when its length is 0 or not finite. One whose
// squared length is no normal binary32 (a normal under a scale of 2^-40
// is 2^-80 long) is first scaled by the power of two that puts its
// largest component in [0.5, 1), exactly when scaled up.
static void Unit(float v[3])
{
    float squared = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2];
    if (!(squared >= FLT_MIN && squared <= FLT_MAX))
    {
        float largest = 0.0f;
        bool finite = true;
        for (int k = 0; k < 3; ++k)
        {
            float a = fabsf(v[k]);
            finite = finite && a <= FLT_MAX;
            largest = a > largest ? a : largest;
        }
        if (!finite || largest == 0.0f)
        {
            v[0] = 0.0f;
            v[1] = 0.0f;
            v[2] = 0.0f;
            return;
        }
        int e = 0;
        (void)frexpf(largest, &e);
        for (int k = 0; k < 3; ++k)
        {
            v[k] = ldexpf(v[k], -e);
        }
        squared = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2];
    }
    float inverse = 1.0f / sqrtf(squared);
    for (int k = 0; k < 3; ++k)
    {
        v[k] *= inverse;
    }
}

// The 3x3 part's cofactor matrix times its determinant's sign: the
// inverse transpose's direction, without a division.
static void Cofactor(const float m[12], float c[9])
{
    const float* a = m;
    const float* b = m + 3;
    const float* d = m + 6;
    const float bd[3] = {b[1] * d[2] - b[2] * d[1], b[2] * d[0] - b[0] * d[2],
                         b[0] * d[1] - b[1] * d[0]};
    const float da[3] = {d[1] * a[2] - d[2] * a[1], d[2] * a[0] - d[0] * a[2],
                         d[0] * a[1] - d[1] * a[0]};
    const float ab[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                         a[0] * b[1] - a[1] * b[0]};
    float det = (a[0] * bd[0] + a[1] * bd[1]) + a[2] * bd[2];
    float sign = det < 0.0f ? -1.0f : 1.0f;
    for (int k = 0; k < 3; ++k)
    {
        c[k] = sign * bd[k];
        c[3 + k] = sign * da[k];
        c[6 + k] = sign * ab[k];
    }
}

// x times the 3x3 columns of m (and plus its translation for a point).
static void Apply(const float m[12], const float x[3], bool point, float out[3])
{
    for (int k = 0; k < 3; ++k)
    {
        float r = (m[k] * x[0] + m[3 + k] * x[1]) + m[6 + k] * x[2];
        out[k] = point ? r + m[9 + k] : r;
    }
}

// A stream's element: three floats, and a tangent's fourth. Copies of a
// fixed size, which compile to moves where one of the kind's width is a
// call.
static inline void StoreElement(uint8_t* out, const float v[3], float w, maniStreamKind kind)
{
    memcpy(out, v, 12);
    if (kind == maniStreamTangent)
    {
        memcpy(out + 12, &w, 4);
    }
}

// One stream of one vertex: in to out by the vertex's matrix (or copied
// when it has none).
static void SkinStream(const maniSkinStream* s, uint32_t i, const float* m, const float* c)
{
    const uint8_t* in = (const uint8_t*)s->in + (size_t)i * s->inStride;
    uint8_t* out = (uint8_t*)s->out + (size_t)i * s->outStride;
    float x[3];
    memcpy(x, in, sizeof x);
    float y[3] = {x[0], x[1], x[2]};
    float w = s->kind == maniStreamTangent ? LoadF32(in + 12) : 0.0f;
    if (m != NULL)
    {
        Apply(s->kind == maniStreamNormal ? c : m, x, s->kind == maniStreamPoint, y);
        if (s->kind != maniStreamPoint)
        {
            Unit(y);
        }
    }
    StoreElement(out, y, w, s->kind);
}

typedef enum Method
{
    kLinear,
    kDual,
    kBlended,
    kCenters,
} Method;

// A vertex's matrix by the method; false for a vertex without weight.
MANI_NODISCARD static bool VertexMatrix(const maniSkinJob* job, Method method, uint32_t vertex,
                                        float m[12])
{
    if (method == kLinear)
    {
        return Blend(job, vertex, m);
    }
    if (method == kDual)
    {
        return DualMatrix(job, vertex, m);
    }
    if (method == kCenters)
    {
        return CenterMatrix(job, vertex, m);
    }
    float b = maniInfluences_GetDualQuaternionWeight(job->influences, vertex);
    if (b == 0.0f || b == 1.0f)
    {
        return b == 0.0f ? Blend(job, vertex, m) : DualMatrix(job, vertex, m);
    }
    float d[12];
    if (!Blend(job, vertex, m) || !DualMatrix(job, vertex, d))
    {
        return false;
    }
    float a = 1.0f - b;
    for (int k = 0; k < 12; ++k)
    {
        m[k] = m[k] * a + d[k] * b;
    }
    return true;
}

// One vertex by the scalar code.
static void SkinVertex(const maniSkinJob* job, Method method, bool normals, uint32_t i)
{
    float m[12];
    float c[9];
    bool weighed = VertexMatrix(job, method, job->first + i, m);
    if (weighed && normals)
    {
        Cofactor(m, c);
    }
    for (uint32_t s = 0; s < job->streamCount; ++s)
    {
        SkinStream(&job->streams[s], i, weighed ? m : NULL, c);
    }
}

#if !defined(MANI_SIMD4_SCALAR)

// What the lanes read of a job, copied out of it: a stream's bytes may
// be any of the caller's, so the job's own fields would be read again
// after each write.
typedef struct Source
{
    const uint8_t* joints;
    const uint8_t* weights;
    const maniAffine* palette;
    const float* dualQuaternions;
    uint32_t jointCount;
    uint32_t per;
} Source;

static Source SourceOf(const maniSkinJob* job)
{
    const maniInfluences* v = job->influences;
    return (Source){
        .joints = maniInfluencesSection(v, maniInfluencesJoints),
        .weights = maniInfluencesSection(v, maniInfluencesWeights),
        .palette = job->palette,
        .dualQuaternions = job->dualQuaternions,
        .jointCount = v->skinJointCount,
        .per = v->groupCount * MANI_INFLUENCE_GROUP,
    };
}

// maniInfluencesJoint of a slot.
static inline uint32_t JointOf(const Source* v, size_t slot)
{
    uint32_t joint = maniLoadU16(v->joints + 2 * slot);
    return joint < v->jointCount ? joint : 0;
}

// Blend's sum for one vertex with weight, three registers of four
// floats. One copy, called: unrolled over the lanes it is four.
static MANI_NOINLINE void SumMatrices(const Source* v, uint32_t vertex, manif4 out[3])
{
    size_t slot = (size_t)vertex * v->per;
    size_t end = slot + v->per;
    const float* p = v->palette[JointOf(v, slot)].m;
    manif4 w = maniF4Set1(LoadF32(v->weights + 4 * slot));
    manif4 a = maniF4Mul(maniF4Load(p), w);
    manif4 b = maniF4Mul(maniF4Load(p + 4), w);
    manif4 c = maniF4Mul(maniF4Load(p + 8), w);
    for (++slot; slot < end; ++slot)
    {
        float weight = LoadF32(v->weights + 4 * slot);
        if (weight == 0.0f)
        {
            break;
        }
        p = v->palette[JointOf(v, slot)].m;
        w = maniF4Set1(weight);
        a = maniF4Add(a, maniF4Mul(maniF4Load(p), w));
        b = maniF4Add(b, maniF4Mul(maniF4Load(p + 4), w));
        c = maniF4Add(c, maniF4Mul(maniF4Load(p + 8), w));
    }
    out[0] = a;
    out[1] = b;
    out[2] = c;
}

// DualMatrix's sums for one vertex with weight: the real part, the dual
// part, S's rows. The first influence leads the hemisphere, so its dot
// with itself is never below 0 and its weight keeps its sign.
static MANI_NOINLINE void SumDuals(const Source* v, uint32_t vertex, manif4 out[5])
{
    size_t slot = (size_t)vertex * v->per;
    size_t end = slot + v->per;
    const float* lead = v->dualQuaternions + DUAL_FLOATS * (size_t)JointOf(v, slot);
    manif4 zero = maniF4Zero();
    manif4 w = maniF4Set1(LoadF32(v->weights + 4 * slot));
    manif4 real = maniF4Add(zero, maniF4Mul(maniF4Load(lead), w));
    manif4 dual = maniF4Add(zero, maniF4Mul(maniF4Load(lead + 4), w));
    manif4 row0 = maniF4Add(zero, maniF4Mul(maniF4Load(lead + 8), w));
    manif4 row1 = maniF4Add(zero, maniF4Mul(maniF4Load(lead + 12), w));
    manif4 row2 = maniF4Add(zero, maniF4Mul(maniF4Load(lead + 16), w));
    for (++slot; slot < end; ++slot)
    {
        float weight = LoadF32(v->weights + 4 * slot);
        if (weight == 0.0f)
        {
            break;
        }
        const float* d = v->dualQuaternions + DUAL_FLOATS * (size_t)JointOf(v, slot);
        float dot = ((d[0] * lead[0] + d[1] * lead[1]) + d[2] * lead[2]) + d[3] * lead[3];
        manif4 sw = maniF4Set1(dot < 0.0f ? -weight : weight);
        w = maniF4Set1(weight);
        real = maniF4Add(real, maniF4Mul(maniF4Load(d), sw));
        dual = maniF4Add(dual, maniF4Mul(maniF4Load(d + 4), sw));
        row0 = maniF4Add(row0, maniF4Mul(maniF4Load(d + 8), w));
        row1 = maniF4Add(row1, maniF4Mul(maniF4Load(d + 12), w));
        row2 = maniF4Add(row2, maniF4Mul(maniF4Load(d + 16), w));
    }
    out[0] = real;
    out[1] = dual;
    out[2] = row0;
    out[3] = row1;
    out[4] = row2;
}

// Blend for four vertices that all have weight.
static inline void BlendLanes(const Source* v, uint32_t vertex, maniSkinMatrix4* out)
{
    manif4 sums[MANI_SKIN_LANES][3];
    for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
    {
        SumMatrices(v, vertex + lane, sums[lane]);
    }
    for (int k = 0; k < 3; ++k)
    {
        manif4 part[4] = {sums[0][k], sums[1][k], sums[2][k], sums[3][k]};
        maniSkinTranspose(part);
        for (int row = 0; row < 4; ++row)
        {
            out->m[4 * k + row] = part[row];
        }
    }
}

// DualMatrix for four vertices that all have weight.
static inline void DualLanes(const Source* v, uint32_t vertex, maniSkinMatrix4* out)
{
    manif4 sums[MANI_SKIN_LANES][5];
    for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
    {
        SumDuals(v, vertex + lane, sums[lane]);
    }
    manif4 real[4] = {sums[0][0], sums[1][0], sums[2][0], sums[3][0]};
    manif4 dual[4] = {sums[0][1], sums[1][1], sums[2][1], sums[3][1]};
    manif4 scale[3][4];
    maniSkinTranspose(real);
    maniSkinTranspose(dual);
    for (int row = 0; row < 3; ++row)
    {
        for (int lane = 0; lane < 4; ++lane)
        {
            scale[row][lane] = sums[lane][2 + row];
        }
        maniSkinTranspose(scale[row]);
    }
    maniSkinDualMatrix4(real, dual, scale, out);
}

// VertexMatrix for four vertices; false for four with one without
// weight. Blended and centers take the scalar code's matrices: their own
// lanes would put every method's matrices through memory.
MANI_NODISCARD static inline bool LaneMatrices(const maniSkinJob* job, const Source* v,
                                               Method method, uint32_t vertex, maniSkinMatrix4* out)
{
    for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
    {
        if (LoadF32(v->weights + 4 * ((size_t)(vertex + lane) * v->per)) == 0.0f)
        {
            return false;
        }
    }
    if (method == kLinear)
    {
        BlendLanes(v, vertex, out);
        return true;
    }
    if (method == kDual)
    {
        DualLanes(v, vertex, out);
        return true;
    }
    float m[MANI_SKIN_LANES][12];
    for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
    {
        if (!VertexMatrix(job, method, vertex + lane, m[lane]))
        {
            return false;
        }
    }
    for (int k = 0; k < 12; ++k)
    {
        out->m[k] = maniF4Set(m[0][k], m[1][k], m[2][k], m[3][k]);
    }
    return true;
}

// Four directions, a register a component, to unit length by the scalar
// code and stored: for four with a length the lanes do not serve.
static MANI_NOINLINE void StoreUnits(const maniSkinStream* s, uint8_t* out, manif4 v[4])
{
    maniSkinTranspose(v);
    for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
    {
        float element[4];
        maniF4Store(element, v[lane]);
        Unit(element);
        StoreElement(out + lane * s->outStride, element, element[3], s->kind);
    }
}

// SkinStream for four vertices, all with a matrix. Inline: a call takes
// the matrices through memory, a quarter of the job's time where GCC
// builds for NEON.
static inline void StreamLanes(const maniSkinStream* s, uint32_t i, const maniSkinMatrix4* matrix,
                               const manif4 c[9])
{
    const uint8_t* in = (const uint8_t*)s->in + (size_t)i * s->inStride;
    uint8_t* out = (uint8_t*)s->out + (size_t)i * s->outStride;
    int width = s->kind == maniStreamTangent ? 4 : 3;
    // Each float read at its own width: a register loaded over a copy of
    // 12 bytes would wait for the copy to leave the store buffer.
    float buffer[4];
    manif4 x[4] = {maniF4Zero(), maniF4Zero(), maniF4Zero(), maniF4Zero()};
    for (int k = 0; k < width; ++k)
    {
        const uint8_t* p = in + 4 * (size_t)k;
        x[k] = maniF4Set(LoadF32(p), LoadF32(p + s->inStride), LoadF32(p + 2 * s->inStride),
                         LoadF32(p + 3 * s->inStride));
    }
    const manif4* m = s->kind == maniStreamNormal ? c : matrix->m;
    manif4 y[4];
    for (int k = 0; k < 3; ++k)
    {
        y[k] = maniSkinSum3(m[k], x[0], m[3 + k], x[1], m[6 + k], x[2]);
    }
    y[3] = x[3];
    if (s->kind == maniStreamPoint)
    {
        for (int k = 0; k < 3; ++k)
        {
            y[k] = maniF4Add(y[k], matrix->m[9 + k]);
        }
    }
    else
    {
        manif4 unit[4] = {y[0], y[1], y[2], y[3]};
        if (maniSkinUnit4(y, unit) != 0xF)
        {
            StoreUnits(s, out, y);
            return;
        }
        for (int k = 0; k < 3; ++k)
        {
            y[k] = unit[k];
        }
    }
    maniSkinTranspose(y);
    for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
    {
        maniF4Store(buffer, y[lane]);
        StoreElement(out + lane * s->outStride, buffer, buffer[3], s->kind);
    }
}

// The job's vertices in fours; the count of those done.
static inline uint32_t RunLanes(const maniSkinJob* job, Method method, bool normals)
{
    const Source source = SourceOf(job);
    uint32_t count = job->count - job->count % MANI_SKIN_LANES;
    for (uint32_t i = 0; i < count; i += MANI_SKIN_LANES)
    {
        maniSkinMatrix4 matrix;
        if (!LaneMatrices(job, &source, method, job->first + i, &matrix))
        {
            for (uint32_t lane = 0; lane < MANI_SKIN_LANES; ++lane)
            {
                SkinVertex(job, method, normals, i + lane);
            }
            continue;
        }
        manif4 c[9];
        if (normals)
        {
            maniSkinCofactor4(&matrix, c);
        }
        for (uint32_t s = 0; s < job->streamCount; ++s)
        {
            StreamLanes(&job->streams[s], i, &matrix, c);
        }
    }
    return count;
}

#else // MANI_SIMD4_SCALAR

// The scalar backend runs the scalar code for every vertex: the same
// bits in less code than four emulated lanes.
static inline uint32_t RunLanes(const maniSkinJob* job, Method method, bool normals)
{
    (void)job;
    (void)method;
    (void)normals;
    return 0;
}

#endif

static maniResult Run(const maniSkinJob* job, Method method)
{
    if (!JobValid(job, method != kDual, method != kLinear) ||
        (method == kCenters && !maniInfluencesHas(job->influences, maniInfluencesCenters)))
    {
        return mani_errorInvalid;
    }
    bool normals = false;
    for (uint32_t i = 0; i < job->streamCount; ++i)
    {
        normals |= job->streams[i].kind == maniStreamNormal;
    }
    for (uint32_t i = RunLanes(job, method, normals); i < job->count; ++i)
    {
        SkinVertex(job, method, normals, i);
    }
    return mani_success;
}

static MANI_NOINLINE maniResult SkinLinearWork(const maniSkinJob* job)
{
    return Run(job, kLinear);
}

maniResult maniSkinLinear(const maniSkinJob* job)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SkinLinearWork(job);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult SkinDualQuaternionWork(const maniSkinJob* job)
{
    return Run(job, kDual);
}

maniResult maniSkinDualQuaternion(const maniSkinJob* job)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SkinDualQuaternionWork(job);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult SkinBlendedWork(const maniSkinJob* job)
{
    return Run(job, kBlended);
}

maniResult maniSkinBlended(const maniSkinJob* job)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SkinBlendedWork(job);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult SkinCentersWork(const maniSkinJob* job)
{
    return Run(job, kCenters);
}

maniResult maniSkinCenters(const maniSkinJob* job)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = SkinCentersWork(job);
    maniFloatEnvLeave(env);
    return result;
}

// One matrix's dual quaternion entry: the polar rotation R, the dual part
// half (t, 0) times R's quaternion, S = R^T A in binary64 then rounded.
MANI_NODISCARD static bool DualEntry(const maniAffine* a, float* out)
{
    maniTransform split;
    if (!maniDecompose(a, &split))
    {
        return false;
    }
    maniQuat q = split.rotation;
    maniAffine r = maniAffineFromTrs((maniVec3){0.0f, 0.0f, 0.0f}, q, (maniVec3){1.0f, 1.0f, 1.0f});
    const float* t = a->m + 9;
    const float entry[8] = {q.x,
                            q.y,
                            q.z,
                            q.w,
                            0.5f * ((t[0] * q.w + t[1] * q.z) - t[2] * q.y),
                            0.5f * ((t[1] * q.w + t[2] * q.x) - t[0] * q.z),
                            0.5f * ((t[2] * q.w + t[0] * q.y) - t[1] * q.x),
                            -0.5f * ((t[0] * q.x + t[1] * q.y) + t[2] * q.z)};
    memcpy(out, entry, sizeof entry);
    // S's row i, column c: R's column i dotted with A's column c.
    for (int i = 0; i < 3; ++i)
    {
        for (int c = 0; c < 3; ++c)
        {
            double v = (double)r.m[3 * i] * (double)a->m[3 * c] +
                       (double)r.m[3 * i + 1] * (double)a->m[3 * c + 1] +
                       (double)r.m[3 * i + 2] * (double)a->m[3 * c + 2];
            out[8 + 4 * i + c] = (float)v;
        }
        out[8 + 4 * i + 3] = 0.0f;
    }
    return true;
}

static MANI_NOINLINE maniResult PaletteDualQuaternionsWork(const maniAffine* palette,
                                                           uint32_t count, float* out)
{
    if (count > 0 && (palette == NULL || out == NULL))
    {
        return mani_errorInvalid;
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        maniTransform split;
        if (!maniDecompose(&palette[j], &split))
        {
            return mani_errorInvalid;
        }
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        (void)DualEntry(&palette[j], out + DUAL_FLOATS * (size_t)j);
    }
    return mani_success;
}

maniResult maniConvertPaletteToDualQuaternions(const maniAffine* palette, uint32_t count,
                                               float* dualQuaternionsOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = PaletteDualQuaternionsWork(palette, count, dualQuaternionsOut);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult PaletteRowsWork(const maniAffine* palette, uint32_t count,
                                                float* rows)
{
    if (count > 0 && (palette == NULL || rows == NULL))
    {
        return mani_errorInvalid;
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        const float* m = palette[j].m;
        float* r = rows + 12 * (size_t)j;
        for (int row = 0; row < 3; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                r[4 * row + col] = m[3 * col + row];
            }
        }
    }
    return mani_success;
}

maniResult maniConvertPaletteToRows(const maniAffine* palette, uint32_t count, float* rowsOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = PaletteRowsWork(palette, count, rowsOut);
    maniFloatEnvLeave(env);
    return result;
}
