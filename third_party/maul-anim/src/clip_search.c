// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2017 Nicholas Frechette & Animation Compression Library contributors (ACL)
//
// Folding and the bit rate search by the shell metric, after
// ACL's v2. Each bone has its own shell (distance and precision) and a
// dominant one, grown leaves first to reach its descendants. A bone
// channel folds to the rest or to its first value when the bone, under
// its unchanged parent, stays within both shells at every sample. Then
// per segment, leaves first, each bone's rate combinations are tried in
// increasing size; one passes when the bone and every descendant (with
// their rates already chosen) stay within both their shells at every
// sample of the segment. The first size that passes ends the search, and
// of its combinations the one with the least room left wins; when none
// passes, the one that misses by least. Errors are measured in binary64
// on exactly what the sampler decodes.
//
// Altered from ACL's bit rate search (quantize.transform.h).
// Theirs: the shells grown leaves first, the combinations tried by size,
// and the choice among those of one size.
// Ours: both shells tested at every descendant, binary64, the folding, and
// the tables.
// Their license is in LICENSES/MIT-acl.txt.

#include "clip_search.h"

#include "bytes.h"
#include "clip_codec.h"
#include "clip_file.h"
#include "clip_plan.h"
#include "clip_shell_lanes.h"
#include "clip_view.h"
#include "skeleton_view.h"

#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <float.h>
#include <math.h>
#include <stdalign.h>
#include <stdckdint.h>
#include <stdint.h>
#include <string.h>

enum
{
    // The blocks of lanes a segment takes.
    kBlocks = (MANI_CLIP_SEGMENT_MAX + MANI_SHELL_LANES - 1) / MANI_SHELL_LANES,
};

// Where a channel's components are in maniShellParts.
static const uint32_t kPartOf[3] = {4, 0, 7};
static const uint32_t kPartSize[3] = {3, 4, 3};

typedef struct Shell
{
    double own;
    double ownPrecision;
    double dominant;
    double dominantPrecision;
    // The farthest its translation reaches from its parent.
    double reach;
} Shell;

// Where the full clip has the points of a bone's two shells.
typedef struct Goal
{
    maniShellPoints own;
    maniShellPoints dominant;
} Goal;

// What the channels of the bone searched play at each rate, each worked out
// once: its combinations share them.
typedef struct Played
{
    // The channels' own values, a rotation's three kept.
    float raw[3][kBlocks][3][MANI_SHELL_LANES];
    bool ready[3][MANI_CODEC_RAW_RATE + 1][kBlocks];
    double values[3][MANI_CODEC_RAW_RATE + 1][kBlocks][4][MANI_SHELL_LANES];
} Played;

// Rate combinations for 1, 2 and 3 sub-tracks, by increasing size.
#define TABLE_SIZES (25u + 625u + 15625u)

typedef struct Search
{
    maniCompressPlan* plan;
    uint32_t bones;
    Shell* shells;
    // A pose, in a block aligned by hand, and its locals.
    uint8_t* poseBlock;
    size_t poseBlockSize;
    maniPose* pose;
    maniTransform* sample;
    // The full clip's locals and matrices at eight samples from a multiple of
    // eight, and which eight.
    uint32_t rawBlock;
    maniShellParts* rawParts;
    maniShellLanes* rawModels;
    // Of the current segment, kBlocks blocks a bone, a block past its last
    // sample filled with that one: where the full clip has the points, the
    // decoded locals, their matrices, their models' and those relative to
    // the bone searched.
    Goal* goals;
    maniShellParts* decoded;
    maniShellLanes* locals;
    maniShellLanes* models;
    maniShellLanes* relative;
    // Per sub-track of the current segment: range bytes and the 16-bit
    // values of rate 0, six each.
    uint8_t* ranges;
    uint8_t* table;
    Played* played;
} Search;

static const uint32_t kTableStart[3] = {0, 25, 25 + 2 * 625};
static const uint32_t kTableCount[3] = {25, 625, 15625};

// The tables: every combination of rates 0 to 24 for 1, 2 and 3
// sub-tracks, stably sorted by their bits (a counting sort).
static void FillTables(uint8_t* table)
{
    for (uint32_t m = 1; m <= 3; ++m)
    {
        uint32_t count[97] = {0};
        uint32_t total = kTableCount[m - 1];
        for (uint32_t e = 0; e < total; ++e)
        {
            uint32_t bits = 0;
            for (uint32_t i = 0, v = e; i < m; ++i, v /= 25)
            {
                bits += maniCodecBits(v % 25);
            }
            ++count[bits];
        }
        uint32_t at = 0;
        for (uint32_t b = 0; b < 97; ++b)
        {
            uint32_t n = count[b];
            count[b] = at;
            at += n;
        }
        for (uint32_t e = 0; e < total; ++e)
        {
            uint8_t rates[3] = {0, 0, 0};
            uint32_t bits = 0;
            for (uint32_t i = 0, v = e; i < m; ++i, v /= 25)
            {
                rates[m - 1 - i] = (uint8_t)(v % 25);
                bits += maniCodecBits(v % 25);
            }
            memcpy(table + kTableStart[m - 1] + (size_t)m * count[bits]++, rates, m);
        }
    }
}

static size_t SegmentCells(const Search* s)
{
    return (size_t)kBlocks * s->bones;
}

static void Release(Search* s)
{
    const maniAllocator* a = s->plan->allocator;
    size_t cells = SegmentCells(s);
    maniRelease(a, s->shells, s->bones, sizeof(Shell), alignof(Shell));
    maniRelease(a, s->poseBlock, s->poseBlockSize, 1, 8);
    maniRelease(a, s->sample, s->bones, sizeof(maniTransform), alignof(maniTransform));
    maniRelease(a, s->rawParts, s->bones, sizeof(maniShellParts), alignof(maniShellParts));
    maniRelease(a, s->rawModels, s->bones, sizeof(maniShellLanes), alignof(maniShellLanes));
    maniRelease(a, s->goals, cells, sizeof(Goal), alignof(Goal));
    maniRelease(a, s->locals, 3 * cells, sizeof(maniShellLanes), alignof(maniShellLanes));
    maniRelease(a, s->decoded, cells, sizeof(maniShellParts), alignof(maniShellParts));
    maniRelease(a, s->ranges, 12 * (size_t)s->plan->subCount + 1, 1, 1);
    maniRelease(a, s->table, TABLE_SIZES * 3, 1, 1);
    maniRelease(a, s->played, 1, sizeof(Played), alignof(Played));
}

static maniResult Make(maniCompressPlan* p, Search* s)
{
    const maniAllocator* a = p->allocator;
    *s = (Search){
        .plan = p, .bones = maniSkeleton_GetBoneCount(p->skeleton), .rawBlock = UINT32_MAX};
    size_t pose = maniSkeleton_GetPoseSize(p->skeleton);
    s->poseBlockSize = pose + MANI_POSE_ALIGNMENT;
    size_t cells = SegmentCells(s);
    s->shells = maniAllocate(a, s->bones, sizeof(Shell), alignof(Shell));
    s->poseBlock = maniAllocate(a, s->poseBlockSize, 1, 8);
    s->sample = maniAllocate(a, s->bones, sizeof(maniTransform), alignof(maniTransform));
    s->rawParts = maniAllocate(a, s->bones, sizeof(maniShellParts), alignof(maniShellParts));
    s->rawModels = maniAllocate(a, s->bones, sizeof(maniShellLanes), alignof(maniShellLanes));
    s->goals = maniAllocate(a, cells, sizeof(Goal), alignof(Goal));
    s->locals = maniAllocate(a, 3 * cells, sizeof(maniShellLanes), alignof(maniShellLanes));
    s->decoded = maniAllocate(a, cells, sizeof(maniShellParts), alignof(maniShellParts));
    s->ranges = maniAllocate(a, 12 * (size_t)p->subCount + 1, 1, 1);
    s->table = maniAllocate(a, TABLE_SIZES * 3, 1, 1);
    s->played = maniAllocate(a, 1, sizeof(Played), alignof(Played));
    if (s->shells == NULL || s->poseBlock == NULL || s->sample == NULL || s->rawParts == NULL ||
        s->rawModels == NULL || s->goals == NULL || s->locals == NULL || s->decoded == NULL ||
        s->ranges == NULL || s->table == NULL || s->played == NULL)
    {
        return mani_errorCapacity;
    }
    s->models = s->locals + cells;
    s->relative = s->locals + 2 * cells;
    uint8_t* at = s->poseBlock;
    at += (MANI_POSE_ALIGNMENT - (uintptr_t)at % MANI_POSE_ALIGNMENT) % MANI_POSE_ALIGNMENT;
    FillTables(s->table);
    return maniInitPose(p->skeleton, at, pose, &s->pose);
}

// Whether a bone has one shell, its own, which nothing on it outgrew.
MANI_NODISCARD static bool OneShell(const Shell* shell)
{
    return shell->dominant == shell->own && shell->dominantPrecision == shell->ownPrecision;
}

static void GoalOf(const Shell* shell, const maniShellLanes* m, Goal* out)
{
    maniShellPointLanes(m, shell->dominant, &out->dominant);
    if (!OneShell(shell))
    {
        maniShellPointLanes(m, shell->own, &out->own);
    }
}

// How far matrices miss a goal by a bone's shells, a lane: the larger of the
// two errors less their precisions (at most 0 within both).
static void Excess(const Shell* shell, const Goal* goal, const maniShellLanes* m,
                   double out[restrict MANI_SHELL_LANES])
{
    maniShellErrorLanes(&goal->dominant, m, shell->dominant, shell->dominantPrecision, out);
    if (!OneShell(shell))
    {
        double own[MANI_SHELL_LANES];
        maniShellErrorLanes(&goal->own, m, shell->own, shell->ownPrecision, own);
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            out[l] = own[l] > out[l] ? own[l] : out[l];
        }
    }
}

// The full clip's samples of a block into the raw locals and matrices, where
// they do not hold it yet.
static void LoadRaw(Search* s, uint32_t block)
{
    const maniCompressPlan* p = s->plan;
    if (s->rawBlock == block)
    {
        return;
    }
    s->rawBlock = block;
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        uint32_t k = block * MANI_SHELL_LANES + l;
        uint32_t last = p->clip->sampleCount - 1;
        maniSampleClipAt(p->clip, p->skeleton, k < last ? k : last, s->pose, NULL);
        (void)maniPose_ReadLocals(s->pose, 0, s->bones, s->sample);
        for (uint32_t b = 0; b < s->bones; ++b)
        {
            maniShellSetPart(&s->rawParts[b], l, &s->sample[b]);
        }
    }
    for (uint32_t b = 0; b < s->bones; ++b)
    {
        maniShellLanes local;
        maniShellBoneLanes(s->plan->skeleton, b, s->plan->clip->additive != 0, &s->rawParts[b],
                           &local);
        maniShellUnderLanes(s->plan->skeleton, s->rawModels, b, &local, &s->rawModels[b]);
    }
}

// Each bone's shells: its own from the options, its dominant grown
// leaves first by each child's dominant shell and the farthest the
// child's translation reaches over the clip.
static void Shells(Search* s)
{
    const maniCompressPlan* p = s->plan;
    for (uint32_t b = 0; b < s->bones; ++b)
    {
        double own = (double)maniPlanShell(p, b);
        double precision = (double)maniPlanPrecision(p, b);
        s->shells[b] = (Shell){own, precision, own, precision, 0.0};
    }
    for (uint32_t k = 0; k < p->clip->sampleCount; k += MANI_SHELL_LANES)
    {
        LoadRaw(s, k / MANI_SHELL_LANES);
        for (uint32_t b = 0; b < s->bones; ++b)
        {
            for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
            {
                maniVec3 t = maniShellAbsolute(p->skeleton, b, p->clip->additive != 0,
                                               maniShellGetPart(&s->rawParts[b], l))
                                 .translation;
                double x = (double)t.x;
                double y = (double)t.y;
                double z = (double)t.z;
                double reach = sqrt(x * x + y * y + z * z);
                s->shells[b].reach = reach > s->shells[b].reach ? reach : s->shells[b].reach;
            }
        }
    }
    // Children come after their parents: walking back, a bone's children
    // have all grown it before it grows its parent.
    for (uint32_t b = s->bones; b-- > 0;)
    {
        uint32_t parent = maniSkeletonParentInline(p->skeleton, b);
        double reach = s->shells[b].dominant + s->shells[b].reach;
        if (parent != MANI_NO_BONE && reach > s->shells[parent].dominant)
        {
            s->shells[parent].dominant = reach;
            s->shells[parent].dominantPrecision = s->shells[b].dominantPrecision;
        }
    }
}

// A sub-track's folded value in every lane of its bone's locals.
static void SetFolded(const Search* s, const maniSubTrack* t, maniShellParts* out)
{
    maniTransform local = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    maniPlanSetChannel(s->plan, t, 0, MANI_CODEC_RAW_RATE, NULL, &local);
    maniShellParts one;
    maniShellSetPart(&one, 0, &local);
    for (uint32_t i = 0; i < kPartSize[t->channel]; ++i)
    {
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            out->v[kPartOf[t->channel] + i][l] = one.v[kPartOf[t->channel] + i][0];
        }
    }
}

// Whether a sub-track's folding to a form keeps its bone within its shells
// at the samples loaded, its sub-tracks before as decided.
MANI_NODISCARD static bool Holds(const Search* s, const maniShellParts* base, maniSubTrack t,
                                 uint32_t form)
{
    maniShellParts parts = *base;
    t.form = form;
    SetFolded(s, &t, &parts);
    maniShellLanes local;
    maniShellLanes m;
    maniShellBoneLanes(s->plan->skeleton, t.bone, s->plan->clip->additive != 0, &parts, &local);
    maniShellUnderLanes(s->plan->skeleton, s->rawModels, t.bone, &local, &m);
    double e[MANI_SHELL_LANES];
    Goal goal;
    GoalOf(&s->shells[t.bone], &s->rawModels[t.bone], &goal);
    Excess(&s->shells[t.bone], &goal, &m, e);
    bool holds = true;
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        holds = holds && e[l] <= 0.0;
    }
    return holds;
}

// For each sub-track marked in holds, whether its folding to a form keeps
// its bone within its shells over the whole clip.
static void FoldTo(Search* s, uint32_t form, bool* holds)
{
    const maniCompressPlan* p = s->plan;
    uint32_t left = 0;
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        left += holds[i] ? 1 : 0;
    }
    for (uint32_t k = 0; k < p->clip->sampleCount && left > 0; k += MANI_SHELL_LANES)
    {
        LoadRaw(s, k / MANI_SHELL_LANES);
        for (uint32_t i = 0; i < p->subCount; ++i)
        {
            if (!holds[i])
            {
                continue;
            }
            const maniSubTrack* t = &p->subs[i];
            maniShellParts parts = s->rawParts[t->bone];
            for (uint32_t before = p->boneSubs[t->bone]; before < i; ++before)
            {
                if (p->subs[before].form != maniClipFormAnimated)
                {
                    SetFolded(s, &p->subs[before], &parts);
                }
            }
            holds[i] = Holds(s, &parts, *t, form);
            left -= holds[i] ? 0 : 1;
        }
    }
}

// Folding one channel of every bone track: to the rest where that holds,
// else to its first value where that does.
static void FoldChannel(Search* s, uint32_t channel, bool* holds)
{
    static const uint32_t kForms[2] = {maniClipFormDefault, maniClipFormConstant};
    maniCompressPlan* p = s->plan;
    for (uint32_t f = 0; f < 2; ++f)
    {
        for (uint32_t i = 0; i < p->subCount; ++i)
        {
            holds[i] = p->subs[i].channel == channel && p->subs[i].form == maniClipFormAnimated;
        }
        FoldTo(s, kForms[f], holds);
        for (uint32_t i = 0; i < p->subCount; ++i)
        {
            p->subs[i].form = holds[i] ? kForms[f] : p->subs[i].form;
        }
    }
}

static maniResult Fold(Search* s)
{
    maniCompressPlan* p = s->plan;
    size_t flags = (size_t)p->subCount + 1;
    bool* holds = maniAllocate(p->allocator, flags, sizeof(bool), 1);
    if (holds == NULL)
    {
        return mani_errorCapacity;
    }
    // Animated until decided, so that undecided ones are left alone.
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        p->subs[i].form =
            p->subs[i].channel == maniSubFloat ? p->subs[i].form : maniClipFormAnimated;
    }
    for (uint32_t channel = 0; channel < 3; ++channel)
    {
        FoldChannel(s, channel, holds);
    }
    maniRelease(p->allocator, holds, flags, sizeof(bool), 1);
    return mani_success;
}

// The bone being searched in a segment: its animated sub-tracks and the
// end of its subtree.
typedef struct Bone
{
    uint32_t bone;
    uint32_t end;
    uint32_t count;
    uint32_t subs[3];
    uint32_t first;
    uint32_t samples;
    uint32_t blocks;
    // The block and the bone of the subtree that turned down the last rates:
    // the likeliest to turn down the next.
    uint32_t hardBlock;
    uint32_t hardBone;
} Bone;

static const uint8_t* RangeOf(const Search* s, uint32_t sub, uint32_t rate)
{
    if (rate == 0)
    {
        return s->ranges + 12 * (size_t)sub + 6;
    }
    return s->plan->segmentCount > 1 ? s->ranges + 12 * (size_t)sub : NULL;
}

// The sample of a lane: the segment's last past its end.
static uint32_t SampleOf(const Bone* b, uint32_t block, uint32_t lane)
{
    uint32_t j = block * MANI_SHELL_LANES + lane;
    return b->first + (j < b->samples ? j : b->samples - 1);
}

// maniPlanPlayed a lane, for the rates from 1 to 23.
static void PlayLanes(const maniSubTrack* t, uint32_t c, const float v[restrict MANI_SHELL_LANES],
                      uint32_t rate, const uint8_t* range, float out[restrict MANI_SHELL_LANES])
{
    float minimum = t->minimum[c];
    float extent = t->extent[c];
    float low = range != NULL ? maniCodecRangeByte(range[c]) : 0.0f;
    float size = range != NULL ? maniCodecRangeByte(range[3 + c]) : 1.0f;
    float most = (float)((1u << rate) - 1u);
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        float n = extent > 0.0f ? (v[l] - minimum) / extent : 0.0f;
        n = range == NULL ? n : size > 0.0f ? (n - low) / size : 0.0f;
        // maniCodecPack, its whole number left in binary32, which holds it.
        float q = n * most + 0.5f;
        q = q > 0.0f ? q : 0.0f;
        q = q < most ? (float)(int32_t)q : most;
        q = q * maniCodecInverse[rate];
        q = range == NULL ? q : low + q * size;
        out[l] = q * extent + minimum;
    }
}

// A rotation's four components a lane from the three kept, as
// maniCodecRotation and maniCodecNormalize.
static void RotationLanes(float kept[3][MANI_SHELL_LANES], uint32_t dropped,
                          double out[4][MANI_SHELL_LANES])
{
    float q[4][MANI_SHELL_LANES];
    float squared[MANI_SHELL_LANES];
    for (uint32_t i = 0, k = 0; i < 4; ++i)
    {
        if (i != dropped)
        {
            memcpy(q[i], kept[k++], sizeof q[i]);
        }
    }
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        q[dropped][l] = maniCodecRebuild(kept[0][l], kept[1][l], kept[2][l]);
    }
    bool usual = true;
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        squared[l] =
            ((q[0][l] * q[0][l] + q[1][l] * q[1][l]) + q[2][l] * q[2][l]) + q[3][l] * q[3][l];
        usual = usual && squared[l] >= FLT_MIN && squared[l] <= FLT_MAX;
    }
    for (uint32_t l = 0; l < MANI_SHELL_LANES && !usual; ++l)
    {
        float one[4] = {q[0][l], q[1][l], q[2][l], q[3][l]};
        maniCodecNormalize(one);
        for (uint32_t i = 0; i < 4; ++i)
        {
            out[i][l] = (double)one[i];
        }
    }
    for (uint32_t i = 0; i < 4 && usual; ++i)
    {
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            out[i][l] = (double)(q[i][l] * (1.0f / sqrtf(squared[l])));
        }
    }
}

// What sub-track i of the bone plays in a block at a rate.
static const double (*PlayedAt(const Search* s, const Bone* b, uint32_t i, uint32_t rate,
                               uint32_t block)) [MANI_SHELL_LANES]
{
    double (*out)[MANI_SHELL_LANES] = s->played->values[i][rate][block];
    if (!s->played->ready[i][rate][block])
    {
        const maniSubTrack* t = &s->plan->subs[b->subs[i]];
        const uint8_t* range = RangeOf(s, b->subs[i], rate);
        float v[3][MANI_SHELL_LANES];
        for (uint32_t c = 0; c < 3; ++c)
        {
            const float* raw = s->played->raw[i][block][c];
            if (rate > 0 && rate < MANI_CODEC_RAW_RATE)
            {
                PlayLanes(t, c, raw, rate, range, v[c]);
                continue;
            }
            for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
            {
                v[c][l] = maniPlanPlayed(t, c, raw[l], rate, range);
            }
        }
        if (t->channel == maniSubRotation)
        {
            RotationLanes(v, t->dropped, out);
        }
        for (uint32_t c = 0; c < 3 && t->channel != maniSubRotation; ++c)
        {
            for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
            {
                out[c][l] = (double)v[c][l];
            }
        }
        s->played->ready[i][rate][block] = true;
    }
    return (const double (*)[MANI_SHELL_LANES])out;
}

// Begins on a bone: its channels' own values, and none played yet.
static void BeginPlayed(const Search* s, const Bone* b)
{
    memset(s->played->ready, 0, sizeof s->played->ready);
    for (uint32_t i = 0; i < b->count; ++i)
    {
        for (uint32_t j = 0; j < b->blocks * MANI_SHELL_LANES; ++j)
        {
            float v[3];
            maniPlanValue(s->plan, &s->plan->subs[b->subs[i]],
                          SampleOf(b, j / MANI_SHELL_LANES, j % MANI_SHELL_LANES), v);
            for (uint32_t c = 0; c < 3; ++c)
            {
                s->played->raw[i][j / MANI_SHELL_LANES][c][j % MANI_SHELL_LANES] = v[c];
            }
        }
    }
}

// A block's decoded locals of the bone with the given rates.
static void Candidate(const Search* s, const Bone* b, const uint8_t* rates, uint32_t block,
                      maniShellParts* out)
{
    *out = s->decoded[(size_t)block * s->bones + b->bone];
    for (uint32_t i = 0; i < b->count; ++i)
    {
        uint32_t channel = s->plan->subs[b->subs[i]].channel;
        memcpy(out->v[kPartOf[channel]], PlayedAt(s, b, i, rates[i], block),
               kPartSize[channel] * sizeof out->v[0]);
    }
}

// The bone's matrices in a block at the rates.
static void Top(const Search* s, const Bone* b, const uint8_t* rates, uint32_t block,
                maniShellLanes* out)
{
    maniShellParts parts;
    maniShellLanes local;
    Candidate(s, b, rates, block, &parts);
    maniShellBoneLanes(s->plan->skeleton, b->bone, s->plan->clip->additive != 0, &parts, &local);
    maniShellUnderLanes(s->plan->skeleton, s->models + (size_t)block * s->bones, b->bone, &local,
                        out);
}

// How far a bone of the subtree misses its shells in a block at worst, the
// searched bone at top. An error that is no number counts for none.
static double Miss(const Search* s, const Bone* b, const maniShellLanes* top, uint32_t block,
                   uint32_t c)
{
    size_t at = (size_t)block * s->bones + c;
    maniShellLanes m;
    if (c != b->bone)
    {
        maniShellMulLanes(top, &s->relative[at], &m);
    }
    double e[MANI_SHELL_LANES];
    Excess(&s->shells[c], &s->goals[at], c == b->bone ? top : &m, e);
    double worst = -DBL_MAX;
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        worst = e[l] > worst ? e[l] : worst;
    }
    return worst;
}

// How far the bone and its subtree miss their shells at the rates, worst
// over the segment. Past the bound it is any miss that is past it: where
// the last rates failed is looked at first, as most rates fail there too.
static double Evaluate(const Search* s, Bone* b, const uint8_t* rates, double bound)
{
    maniShellLanes top;
    Top(s, b, rates, b->hardBlock, &top);
    double worst = Miss(s, b, &top, b->hardBlock, b->hardBone);
    for (uint32_t block = 0; block < b->blocks && worst <= bound; ++block)
    {
        Top(s, b, rates, block, &top);
        for (uint32_t c = b->bone; c < b->end && worst <= bound; ++c)
        {
            double e = Miss(s, b, &top, block, c);
            if (e > worst)
            {
                worst = e;
                b->hardBlock = block;
                b->hardBone = c;
            }
        }
    }
    return worst;
}

MANI_NODISCARD static bool Allowed(const Search* s, const uint8_t* rates, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        if (rates[i] == 0 && s->plan->segmentCount == 1)
        {
            return false;
        }
    }
    return true;
}

static uint32_t Bits(const uint8_t* rates, uint32_t count)
{
    uint32_t bits = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        bits += maniCodecBits(rates[i]);
    }
    return bits;
}

// The chosen combination's index in the bone's table.
static uint32_t Choose(const Search* s, Bone* b)
{
    const uint8_t* table = s->table + kTableStart[b->count - 1];
    uint32_t total = kTableCount[b->count - 1];
    uint32_t best = total - 1;
    double bestExcess = -DBL_MAX;
    uint32_t bestBits = UINT32_MAX;
    for (uint32_t e = 0; e < total; ++e)
    {
        const uint8_t* rates = table + (size_t)e * b->count;
        uint32_t bits = Bits(rates, b->count);
        if (bits > bestBits)
        {
            return best;
        }
        double excess = Allowed(s, rates, b->count) ? Evaluate(s, b, rates, 0.0) : DBL_MAX;
        // Least room left: the passing excess nearest 0.
        if (excess <= 0.0 && excess > bestExcess)
        {
            best = e;
            bestExcess = excess;
            bestBits = bits;
        }
    }
    if (bestBits != UINT32_MAX)
    {
        return best;
    }
    bestExcess = DBL_MAX;
    for (uint32_t e = 0; e < total; ++e)
    {
        const uint8_t* rates = table + (size_t)e * b->count;
        double excess = Allowed(s, rates, b->count) ? Evaluate(s, b, rates, bestExcess) : DBL_MAX;
        if (excess < bestExcess)
        {
            best = e;
            bestExcess = excess;
        }
    }
    return best;
}

// Sample k of the full clip into a lane of a segment's block: its matrices,
// gathered where the relative ones go later, and the decoded locals, each
// channel as it plays at the raw rate.
static void LoadLane(Search* s, uint32_t k, size_t at, uint32_t lane)
{
    const maniCompressPlan* p = s->plan;
    LoadRaw(s, k / MANI_SHELL_LANES);
    uint32_t from = k % MANI_SHELL_LANES;
    for (uint32_t b = 0; b < s->bones; ++b)
    {
        for (uint32_t i = 0; i < 10; ++i)
        {
            s->decoded[at + b].v[i][lane] = s->rawParts[b].v[i][from];
        }
        for (uint32_t i = 0; i < 12; ++i)
        {
            s->relative[at + b].m[i][lane] = s->rawModels[b].m[i][from];
        }
    }
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        const maniSubTrack* t = &p->subs[i];
        if (t->channel != maniSubFloat)
        {
            maniTransform local = maniShellGetPart(&s->decoded[at + t->bone], lane);
            maniPlanSetChannel(p, t, k, MANI_CODEC_RAW_RATE, NULL, &local);
            maniShellSetPart(&s->decoded[at + t->bone], lane, &local);
        }
    }
}

// A segment's blocks: the full clip's points, the decoded locals and their
// matrices, and each sub-track's ranges.
static void LoadSegment(Search* s, uint32_t segment)
{
    const maniCompressPlan* p = s->plan;
    Bone all = {.first = p->firsts[segment],
                .samples = p->firsts[segment + 1] - p->firsts[segment]};
    for (uint32_t block = 0; block * MANI_SHELL_LANES < all.samples; ++block)
    {
        size_t at = (size_t)block * s->bones;
        for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
        {
            LoadLane(s, SampleOf(&all, block, l), at, l);
        }
        for (uint32_t b = 0; b < s->bones; ++b)
        {
            GoalOf(&s->shells[b], &s->relative[at + b], &s->goals[at + b]);
            maniShellBoneLanes(p->skeleton, b, p->clip->additive != 0, &s->decoded[at + b],
                               &s->locals[at + b]);
            maniShellUnderLanes(p->skeleton, s->models + at, b, &s->locals[at + b],
                                &s->models[at + b]);
        }
    }
    for (uint32_t i = 0; i < p->subCount; ++i)
    {
        if (p->subs[i].form == maniClipFormAnimated && p->subs[i].channel != maniSubFloat)
        {
            uint8_t* r = s->ranges + 12 * (size_t)i;
            maniPlanSegmentRange(p, &p->subs[i], segment, r, r + 6);
        }
    }
}

// The bone's animated sub-tracks, or a count of 0.
static Bone BoneAt(const Search* s, uint32_t bone, uint32_t segment)
{
    const maniCompressPlan* p = s->plan;
    Bone b = {.bone = bone,
              .hardBone = bone,
              .end = maniSkeleton_GetSubtreeEnd(p->skeleton, bone),
              .first = p->firsts[segment],
              .samples = p->firsts[segment + 1] - p->firsts[segment]};
    b.blocks = (b.samples + MANI_SHELL_LANES - 1) / MANI_SHELL_LANES;
    for (uint32_t i = p->boneSubs[bone];
         i < p->subCount && p->subs[i].bone == bone && p->subs[i].channel != maniSubFloat; ++i)
    {
        if (p->subs[i].form == maniClipFormAnimated)
        {
            b.subs[b.count++] = i;
        }
    }
    return b;
}

// The subtree's matrices relative to the bone, from the decoded locals.
static void Relative(Search* s, const Bone* b)
{
    for (uint32_t block = 0; block < b->blocks; ++block)
    {
        size_t at = (size_t)block * s->bones;
        for (uint32_t c = b->bone + 1; c < b->end; ++c)
        {
            uint32_t parent = maniSkeletonParentInline(s->plan->skeleton, c);
            if (parent == b->bone)
            {
                s->relative[at + c] = s->locals[at + c];
            }
            else
            {
                maniShellMulLanes(&s->relative[at + parent], &s->locals[at + c],
                                  &s->relative[at + c]);
            }
        }
    }
}

// The chosen rates stored, and the bone's decoded locals updated.
static void Keep(Search* s, const Bone* b, const uint8_t* rates, uint32_t segment)
{
    maniCompressPlan* p = s->plan;
    uint32_t n = p->animatedChannels + p->animatedFloats;
    for (uint32_t i = 0; i < b->count; ++i)
    {
        const maniSubTrack* t = &p->subs[b->subs[i]];
        size_t at = (size_t)segment * n + t->animated;
        p->rates[at] = rates[i];
        memcpy(p->segmentRanges + 6 * at,
               s->ranges + 12 * (size_t)b->subs[i] + (rates[i] == 0 ? 6 : 0), 6);
    }
    for (uint32_t block = 0; block < b->blocks; ++block)
    {
        size_t at = (size_t)block * s->bones + b->bone;
        maniShellParts parts;
        Candidate(s, b, rates, block, &parts);
        s->decoded[at] = parts;
        maniShellBoneLanes(s->plan->skeleton, b->bone, s->plan->clip->additive != 0, &parts,
                           &s->locals[at]);
    }
}

static void Rates(Search* s)
{
    maniCompressPlan* p = s->plan;
    for (uint32_t segment = 0; segment < p->segmentCount; ++segment)
    {
        LoadSegment(s, segment);
        for (uint32_t bone = s->bones; bone-- > 0;)
        {
            Bone b = BoneAt(s, bone, segment);
            if (b.count == 0)
            {
                continue;
            }
            BeginPlayed(s, &b);
            Relative(s, &b);
            uint32_t e = Choose(s, &b);
            Keep(s, &b, s->table + kTableStart[b.count - 1] + (size_t)e * b.count, segment);
        }
    }
}

maniResult maniSearchPlan(maniCompressPlan* p)
{
    Search s;
    maniResult r = Make(p, &s);
    if (r == mani_success)
    {
        Shells(&s);
        r = Fold(&s);
    }
    if (r == mani_success)
    {
        maniPlanNumber(p);
        maniPlanFloatRates(p);
        Rates(&s);
    }
    Release(&s);
    return r;
}
