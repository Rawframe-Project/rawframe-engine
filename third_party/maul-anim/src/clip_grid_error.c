// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A source's tracks against themselves sampled: only the bones with keys
// are followed, each carried by the nearest one above it that has some, so
// the work is that of the samples a clip stores.

#include "clip_grid_error.h"

#include "clip_build.h"
#include "vecmath.h"

#include "maul-anim/skeleton.h"

#include <math.h>

enum
{
    kBetween = 8,
    kNone = -1
};

// A metre's 3 cm, as the compressor's shells have.
static const double kShell = 0.03;

// A bone with keys.
typedef struct Moved
{
    const maniBoneTrackSource* track;
    maniTransform rest;
    // From the bone to the one that carries it, which stands before it.
    maniShellMatrix fixed;
    int64_t carrier;
    // 3 cm in its own units at rest.
    double shell;
    // The farthest bone without keys that it carries, in its space.
    double reach;
    double tip[3];
    maniTransform from;
    maniTransform to;
    maniShellMatrix source;
    maniShellMatrix played;
} Moved;

// Where a bone hangs: on one with keys (kNone for none), and its matrix
// there.
typedef struct Hung
{
    maniShellMatrix local;
    int64_t on;
    // Its rest, in the space errors are told in.
    maniShellMatrix rest;
} Hung;

static maniShellMatrix Identity(void)
{
    return (maniShellMatrix){{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
}

// 3 cm in a bone's units, by the longest of its axes; 0 for one shrunk to
// a point.
static double Shell(const maniShellMatrix* rest)
{
    double longest = 0.0;
    for (int c = 0; c < 3; ++c)
    {
        const double* axis = rest->m + 3 * c;
        double length = sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
        longest = length > longest ? length : longest;
    }
    return longest > 0.0 ? kShell / longest : 0.0;
}

// The bones with keys in the skeleton's order; NULL when memory runs out.
static Moved* Follow(maniArena* arena, const maniClipSource* source, const maniShellMatrix* place)
{
    uint32_t bones = maniSkeleton_GetBoneCount(source->skeleton);
    const maniBoneTrackSource** tracks =
        (const maniBoneTrackSource**)maniArenaTake(arena, bones, sizeof *tracks);
    Hung* hung = maniArenaTake(arena, bones, sizeof(Hung));
    Moved* moved = maniArenaTake(arena, source->boneTrackCount, sizeof(Moved));
    if (tracks == NULL || hung == NULL || moved == NULL)
    {
        return NULL;
    }
    for (uint32_t i = 0; i < source->boneTrackCount; ++i)
    {
        tracks[source->boneTracks[i].bone] = &source->boneTracks[i];
    }
    int64_t count = 0;
    for (uint32_t b = 0; b < bones; ++b)
    {
        uint32_t parent = maniSkeleton_GetParent(source->skeleton, b);
        Hung above = parent == MANI_NO_BONE ? (Hung){*place, kNone, *place} : hung[parent];
        maniTransform rest = maniSkeleton_GetRest(source->skeleton, b);
        maniShellMatrix local = maniShellLocal(rest);
        maniShellMatrix stands = maniShellMul(&above.rest, &local);
        if (tracks[b] != NULL)
        {
            moved[count] = (Moved){.track = tracks[b],
                                   .rest = rest,
                                   .fixed = above.local,
                                   .carrier = above.on,
                                   .shell = Shell(&stands)};
            hung[b] = (Hung){Identity(), count++, stands};
            continue;
        }
        hung[b] = (Hung){maniShellMul(&above.local, &local), above.on, stands};
        const double* p = hung[b].local.m + 9;
        double reach = sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (above.on != kNone && reach > moved[above.on].reach)
        {
            Moved* m = &moved[above.on];
            m->reach = reach;
            m->tip[0] = p[0];
            m->tip[1] = p[1];
            m->tip[2] = p[2];
        }
    }
    return moved;
}

static maniVec3 Vector(const double v[4])
{
    return (maniVec3){(float)v[0], (float)v[1], (float)v[2]};
}

static maniTransform At(const Moved* m, double time)
{
    maniTransform t = m->rest;
    double v[4];
    if (m->track->translation.keyCount > 0)
    {
        maniEvaluateChannel(&m->track->translation, 3, time, v);
        t.translation = Vector(v);
    }
    if (m->track->rotation.keyCount > 0)
    {
        maniEvaluateChannel(&m->track->rotation, 4, time, v);
        t.rotation = (maniQuat){(float)v[0], (float)v[1], (float)v[2], (float)v[3]};
    }
    if (m->track->scale.keyCount > 0)
    {
        maniEvaluateChannel(&m->track->scale, 3, time, v);
        t.scale = Vector(v);
    }
    return t;
}

static maniVec3 Between(maniVec3 a, maniVec3 b, float u)
{
    return (maniVec3){a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u, a.z + (b.z - a.z) * u};
}

// The bone as a clip plays it between two samples; now is its source there.
static maniTransform Played(const Moved* m, maniTransform now, float u)
{
    maniTransform t = now;
    if (m->track->translation.interpolation != maniInterpolationStep)
    {
        t.translation = Between(m->from.translation, m->to.translation, u);
    }
    if (m->track->rotation.interpolation != maniInterpolationStep)
    {
        t.rotation = maniQuatNlerp(m->from.rotation, m->to.rotation, u);
    }
    if (m->track->scale.interpolation != maniInterpolationStep)
    {
        t.scale = Between(m->from.scale, m->to.scale, u);
    }
    return t;
}

static maniShellMatrix Carried(const Moved* m, const maniShellMatrix* carrier, maniTransform t)
{
    maniShellMatrix local = maniShellLocal(t);
    local = maniShellMul(&m->fixed, &local);
    return carrier != NULL ? maniShellMul(carrier, &local) : local;
}

static double TipError(const Moved* m)
{
    double squared = 0.0;
    for (int k = 0; k < 3; ++k)
    {
        double d = m->source.m[9 + k] - m->played.m[9 + k];
        for (int c = 0; c < 3; ++c)
        {
            d += (m->source.m[3 * c + k] - m->played.m[3 * c + k]) * m->tip[c];
        }
        squared += d * d;
    }
    return sqrt(squared);
}

static void MeasureAt(Moved* moved, uint32_t count, const maniGridPlace* place, double time,
                      float u, maniGridError* out)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        Moved* m = &moved[i];
        const Moved* carrier = m->carrier != kNone ? &moved[m->carrier] : NULL;
        maniTransform now = At(m, time);
        m->source = Carried(m, carrier != NULL ? &carrier->source : NULL, now);
        m->played = Carried(m, carrier != NULL ? &carrier->played : NULL, Played(m, now, u));
        if (place->at != NULL && m->track->bone == 0)
        {
            place->at(place->context, time, &m->source);
        }
        double shell = maniShellError(&m->source, &m->played, m->shell);
        double tip = TipError(m);
        double error = tip > shell ? tip : shell;
        if (error > out->error)
        {
            *out = (maniGridError){error, time, m->track->bone};
        }
    }
}

bool maniMeasureGrid(maniArena* arena, const maniClipSource* source, uint32_t samples,
                     const maniGridPlace* place, double enough, maniGridError* out)
{
    *out = (maniGridError){0.0, 0.0, 0};
    Moved* moved = Follow(arena, source, &place->above);
    if (moved == NULL)
    {
        return false;
    }
    uint32_t count = source->boneTrackCount;
    double end = maniClipSampleTime(0, samples, source->sampleRate, source->duration);
    for (uint32_t i = 0; i < count; ++i)
    {
        moved[i].to = At(&moved[i], end);
    }
    for (uint32_t k = 1; k < samples && out->error <= enough; ++k)
    {
        double start = end;
        end = maniClipSampleTime(k, samples, source->sampleRate, source->duration);
        for (uint32_t i = 0; i < count; ++i)
        {
            moved[i].from = moved[i].to;
            moved[i].to = At(&moved[i], end);
        }
        for (int j = 1; j < kBetween && count > 0; ++j)
        {
            double u = (double)j / (double)kBetween;
            MeasureAt(moved, count, place, start + (end - start) * u, (float)u, out);
        }
    }
    return true;
}
