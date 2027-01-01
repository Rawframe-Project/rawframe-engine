// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Curves: float tracks of a graph's clips, by name, blended as the
// graph blends its clips' poses. A plan maps each name to each clip
// slot's track once; an evaluation walks the nodes in order from the
// instance's last update (weights, playheads, machine and one-shot
// blocks), each node's values in the scratch, the output's last.

#include "bytes.h"
#include "clip_view.h"
#include "fpenv.h"
#include "graph_evaluation.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_machine.h"
#include "graph_match.h"
#include "graph_shot.h"
#include "graph_space.h"
#include "invariant.h"

#include "maul-anim/base.h"
#include "maul-anim/blend.h"
#include "maul-anim/clip.h"
#include "maul-anim/graph.h"
#include "maul-anim/match.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MANI_GRAPH_CURVES_STAMP 0x4D474356u

struct maniGraphCurves
{
    uint32_t stamp;
    uint32_t count;
    const maniGraphBinding* binding;
    uint64_t identity;
    // The scratch an evaluation takes: each node's values, a weight per
    // input (the binding's most inputs), then the room a clip's tracks
    // are sampled into (the most float tracks a bound clip has).
    size_t scratchSize;
    uint32_t maxTracks;
    uint32_t clipCount;
    // Per clip slot, per curve: the clip's track of the curve's name, or
    // MANI_NO_TRACK.
    uint32_t tracks[];
};

// a times b plus c elements of size bytes each, or 0 when it overflows.
static size_t Bytes(uint32_t a, uint32_t b, size_t c, size_t size)
{
    if (b != 0 && a > SIZE_MAX / b)
    {
        return 0;
    }
    size_t n = (size_t)a * b;
    if (n > SIZE_MAX - c || n + c > SIZE_MAX / size)
    {
        return 0;
    }
    return (n + c) * size;
}

// The plan's bytes for count curves, or 0 when they overflow.
static size_t PlanSize(uint32_t clips, uint32_t count)
{
    size_t tracks = Bytes(clips, count, 0, sizeof(uint32_t));
    if ((tracks == 0 && clips != 0 && count != 0) || tracks > SIZE_MAX - sizeof(maniGraphCurves))
    {
        return 0;
    }
    return sizeof(maniGraphCurves) + tracks;
}

MANI_NODISCARD static bool BindingValid(const maniGraphBinding* binding)
{
    return binding != NULL && binding->stamp == MANI_GRAPH_BINDING_STAMP;
}

size_t maniGraphBinding_GetCurvesSize(const maniGraphBinding* binding, uint32_t count)
{
    return BindingValid(binding) ? PlanSize(binding->graph.clipCount, count) : 0;
}

maniResult maniPlanGraphCurves(const maniGraphBinding* binding, const char* const* names,
                               const size_t* lengths, uint32_t count, void* memory, size_t size,
                               maniGraphCurves** curvesOut)
{
    if (curvesOut != NULL)
    {
        *curvesOut = NULL;
    }
    if (!BindingValid(binding) || (names == NULL && count > 0) || (lengths == NULL && count > 0) ||
        memory == NULL || curvesOut == NULL || (uintptr_t)memory % MANI_GRAPH_CURVES_ALIGNMENT != 0)
    {
        return mani_errorInvalid;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (names[i] == NULL && lengths[i] > 0)
        {
            return mani_errorInvalid;
        }
    }
    uint32_t clips = binding->graph.clipCount;
    size_t need = PlanSize(clips, count);
    if (need == 0 || size < need)
    {
        return mani_errorCapacity;
    }
    maniGraphCurves* c = memory;
    c->stamp = 0;
    c->count = count;
    c->binding = binding;
    c->identity = binding->graph.identity;
    c->scratchSize = 0;
    c->maxTracks = 0;
    c->clipCount = clips;
    for (uint32_t slot = 0; slot < clips; ++slot)
    {
        const maniClip* clip = binding->clips[slot];
        uint32_t tracks = maniClip_GetFloatTrackCount(clip);
        c->maxTracks = tracks > c->maxTracks ? tracks : c->maxTracks;
        for (uint32_t i = 0; i < count; ++i)
        {
            c->tracks[(size_t)slot * count + i] =
                maniClip_FindFloatTrack(clip, names[i], lengths[i]);
        }
    }
    // The scratch (Walk); none for no curves. A graph has a node, so 0
    // otherwise is too many curves for a size_t.
    if (count > 0)
    {
        c->scratchSize = Bytes(binding->graph.nodeCount, count,
                               (size_t)c->maxTracks + binding->maxInputs, sizeof(float));
        if (c->scratchSize == 0)
        {
            return mani_errorCapacity;
        }
    }
    c->stamp = MANI_GRAPH_CURVES_STAMP;
    *curvesOut = c;
    return mani_success;
}

uint32_t maniGraphCurves_GetCount(const maniGraphCurves* curves)
{
    return curves != NULL && curves->stamp == MANI_GRAPH_CURVES_STAMP ? curves->count : 0;
}

size_t maniGraphCurves_GetScratchSize(const maniGraphCurves* curves)
{
    if (curves == NULL || curves->stamp != MANI_GRAPH_CURVES_STAMP)
    {
        return 0;
    }
    return curves->scratchSize;
}

typedef struct Walk
{
    maniGraphEvaluation e;
    const maniGraphCurves* curves;
    // Each node's values, then a weight per input (the binding's most
    // inputs), then the room a clip's tracks are sampled into.
    float* values;
    float* weights;
    float* room;
} Walk;

static float* ValuesOf(const Walk* w, uint32_t p)
{
    return w->values + (size_t)p * w->curves->count;
}

// Input k's values, or NULL for none and an input its last update left
// unweighed (maniGraphEvalInput).
static const float* InputValues(const Walk* w, const uint8_t* record, uint32_t k)
{
    uint32_t input = maniGraphEvalInputOf(&w->e, record, k);
    if (input == MANI_GRAPH_NO_NODE || !(maniGraphEvalState(&w->e, input)->weight > 0.0f))
    {
        return NULL;
    }
    return ValuesOf(w, input);
}

static void Zero(const Walk* w, float* out)
{
    for (uint32_t i = 0; i < w->curves->count; ++i)
    {
        out[i] = 0.0f;
    }
}

static void Copy(const Walk* w, const float* from, float* out)
{
    if (from == NULL)
    {
        Zero(w, out);
        return;
    }
    memcpy(out, from, (size_t)w->curves->count * sizeof(float));
}

// Inputs at their weights, as maniSkeleton_BlendPoses weighs a bone: the
// total of the weights above 0 of inputs present, in order; each such
// input's values times its weight times the reciprocal of the total (of
// MANI_BLEND_THRESHOLD when the total is under it), summed from 0 in
// order; all 0 for none. Input order[k] (k without an order) takes
// weights[k].
static void Weighed(const Walk* w, const uint8_t* record, const float* weights,
                    const uint32_t* order, uint32_t n, float* out)
{
    float total = 0.0f;
    uint32_t used = 0;
    for (uint32_t k = 0; k < n; ++k)
    {
        if (weights[k] > 0.0f && InputValues(w, record, order != NULL ? order[k] : k) != NULL)
        {
            total += weights[k];
            ++used;
        }
    }
    Zero(w, out);
    if (used == 0)
    {
        return;
    }
    float inverse = 1.0f / (total < MANI_BLEND_THRESHOLD ? MANI_BLEND_THRESHOLD : total);
    for (uint32_t k = 0; k < n; ++k)
    {
        const float* input = InputValues(w, record, order != NULL ? order[k] : k);
        if (weights[k] > 0.0f && input != NULL)
        {
            float share = weights[k] * inverse;
            for (uint32_t i = 0; i < w->curves->count; ++i)
            {
                out[i] += input[i] * share;
            }
        }
    }
}

// A blend node's weights as its pose takes them: each scalar times
// 1 / the total of those above 0 (1 for a direct blend or a total under
// MANI_BLEND_THRESHOLD), clamped to [0, 1].
static void Blend(const Walk* w, const uint8_t* record, float* out)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t n = maniGraphEvalInputCount(&w->e, record);
    bool direct = maniGraphEvalWord(&w->e, d) != 0;
    float total = 0.0f;
    for (uint32_t k = 0; k < n; ++k)
    {
        float v = maniGraphEvalScalar(&w->e, d + 1 + 2 * k);
        total += v > 0.0f ? v : 0.0f;
    }
    float scale = direct || total < MANI_BLEND_THRESHOLD ? 1.0f : 1.0f / total;
    for (uint32_t k = 0; k < n; ++k)
    {
        float v = maniGraphEvalScalar(&w->e, d + 1 + 2 * k) * scale;
        w->weights[k] = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
    }
    Weighed(w, record, w->weights, NULL, n, out);
}

static void Space(const Walk* w, const uint8_t* record, float* out)
{
    uint32_t n = maniGraphEvalInputCount(&w->e, record);
    n = n < MANI_MAX_GRAPH_SPACE_POINTS ? n : MANI_MAX_GRAPH_SPACE_POINTS;
    maniGraphSpaceWeights(w->e.graph, w->e.instance->cells, maniLoadU16(record),
                          maniLoadU32(record + 12), n, w->weights);
    Weighed(w, record, w->weights, NULL, n, out);
}

// A state machine: its states at their weights; none without a block
// that fits.
static void Machine(const Walk* w, uint32_t p, const uint8_t* record, float* out)
{
    maniGraphMachine m = {w->e.graph, maniLoadU32(record + 12), maniLoadU32(record + 8)};
    const uint32_t* block = maniGraphNodeBlockRead(w->e.instance, p);
    uint32_t n = maniGraphEvalInputCount(&w->e, record);
    n = block != NULL && m.states < n ? m.states : (block != NULL ? n : 0u);
    for (uint32_t k = 0; k < n; ++k)
    {
        w->weights[k] = maniGraphMachineWeight(block, k);
    }
    Weighed(w, record, w->weights, NULL, n, out);
}

// A one-shot: the shot at its weight, then the base at 1 less it (a mask
// weighs bones, not curves); the shot at 0 without a block that fits.
static void Shot(const Walk* w, uint32_t p, const uint8_t* record, float* out)
{
    const uint32_t* block = maniGraphNodeBlockRead(w->e.instance, p);
    float weight = 0.0f;
    if (block != NULL)
    {
        memcpy(&weight, &block[maniGraphShotWeight], sizeof weight);
    }
    static const uint32_t order[2] = {1, 0};
    float weights[2] = {weight, 1.0f - weight};
    Weighed(w, record, weights, order, 2, out);
}

// A mask: the inside's curves, or the outside's without it.
static void Mask(const Walk* w, const uint8_t* record, float* out)
{
    const float* inside = InputValues(w, record, 0);
    Copy(w, inside != NULL ? inside : InputValues(w, record, 1), out);
}

// An additive node: the base's curves plus each layer's at its weight;
// 0 without a base, as the pose is the neutral one.
static void Additive(const Walk* w, const uint8_t* record, float* out)
{
    uint32_t d = maniLoadU32(record + 12);
    uint32_t n = maniGraphEvalInputCount(&w->e, record);
    const float* base = InputValues(w, record, 0);
    Copy(w, base, out);
    for (uint32_t k = 1; base != NULL && k < n; ++k)
    {
        float v = maniGraphEvalScalar(&w->e, d + 2 * (k - 1));
        v = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;
        const float* layer = InputValues(w, record, k);
        for (uint32_t i = 0; v > 0.0f && layer != NULL && i < w->curves->count; ++i)
        {
            out[i] += layer[i] * v;
        }
    }
}

// A clip slot's tracks at a time, picked by the plan, the slot clamped
// as the pose's (maniGraphBoundClip); 0 for a curve the clip lacks, and
// all 0 without clips or for a clip with more tracks than the plan
// counted (its view since changed).
static void SampleSlot(const Walk* w, uint32_t slot, float time, float* out)
{
    const maniGraphCurves* c = w->curves;
    Zero(w, out);
    if (c->clipCount == 0)
    {
        return;
    }
    slot = maniGraphBoundSlot(slot, c->clipCount);
    const maniClip* clip = maniGraphBoundClip(w->e.binding, slot);
    if (!maniClipValid(clip) || clip->floatTrackCount > c->maxTracks)
    {
        return;
    }
    maniClipPair pair = maniClipLocate(clip, time);
    maniSampleClipPairFloats(clip, &pair, w->room);
    for (uint32_t i = 0; i < c->count; ++i)
    {
        uint32_t track = c->tracks[(size_t)slot * c->count + i];
        out[i] = track < clip->floatTrackCount ? w->room[track] : 0.0f;
    }
}

static void Clip(const Walk* w, uint32_t p, const uint8_t* record, float* out)
{
    uint32_t word = maniGraphEvalWord(&w->e, maniLoadU32(record + 12));
    SampleSlot(w, word, (float)maniGraphEvalState(&w->e, p)->time, out);
}

// A matching node: its entry's clip at its playhead (a mirrored entry's
// curves as they are).
static void Match(const Walk* w, uint32_t p, const uint8_t* record, float* out)
{
    const maniGraph* g = w->e.graph;
    uint32_t word = maniGraphEvalWord(&w->e, maniLoadU32(record + 12) + maniGraphMatchDatabase);
    const maniMotionDatabase* database = maniGraphBoundDatabase(w->e.binding, word);
    const uint32_t* block = maniGraphNodeBlockRead(w->e.instance, p);
    maniMatchEntry m;
    if (database == NULL || block == NULL ||
        maniMotionDatabase_GetEntry(database, block[maniGraphMatchEntry], &m) != mani_success)
    {
        Zero(w, out);
        return;
    }
    uint32_t slot = maniGraphBoundSlot(word, g->databaseCount);
    uint32_t run = maniLoadU32(g->databases + (size_t)slot * MANI_GRAPH_DATABASE_SIZE + 24);
    if (!(run < g->databaseClipCount && m.clip < g->databaseClipCount - run))
    {
        Zero(w, out);
        return;
    }
    uint32_t clip = maniLoadU32(g->databaseClips + 4 * (size_t)(run + m.clip));
    SampleSlot(w, clip, (float)maniGraphEvalState(&w->e, p)->time, out);
}

static void Node(const Walk* w, uint32_t p)
{
    const uint8_t* record = maniGraphEvalRecord(&w->e, p);
    float* out = ValuesOf(w, p);
    switch (maniLoadU16(record))
    {
    case maniGraphNodeClip:
        Clip(w, p, record, out);
        return;
    case maniGraphNodeMatch:
        Match(w, p, record, out);
        return;
    case maniGraphNodeBlend:
        Blend(w, record, out);
        return;
    case maniGraphNodeBlendSpace1D:
    case maniGraphNodeBlendSpaceTriangles:
    case maniGraphNodeBlendSpaceBands:
        Space(w, record, out);
        return;
    case maniGraphNodeMachine:
        Machine(w, p, record, out);
        return;
    case maniGraphNodeOneShot:
        Shot(w, p, record, out);
        return;
    case maniGraphNodeMask:
        Mask(w, record, out);
        return;
    case maniGraphNodeAdditive:
        Additive(w, record, out);
        return;
    case maniGraphNodeLearned:
    case maniGraphNodePose:
        Zero(w, out);
        return;
    case maniGraphNodeSelect:
        Copy(w, InputValues(w, record, maniGraphEvalState(&w->e, p)->word), out);
        return;
    default:
        // The pose's own nodes (IK, springs, mirroring, turn limits,
        // inertialization, time scales, seeks) pass their input's on.
        Copy(w, InputValues(w, record, 0), out);
        return;
    }
}

static MANI_NOINLINE maniResult EvaluateCurvesWork(maniGraphInstance* instance,
                                                   const maniGraphCurves* curves, void* scratch,
                                                   size_t size, float* values)
{
    if (instance == NULL || instance->stamp != MANI_GRAPH_INSTANCE_STAMP || curves == NULL ||
        curves->stamp != MANI_GRAPH_CURVES_STAMP || curves->binding != instance->binding ||
        curves->identity != instance->binding->graph.identity ||
        (values == NULL && curves->count > 0) || (scratch == NULL && size > 0) ||
        (uintptr_t)scratch % sizeof(float) != 0)
    {
        return mani_errorInvalid;
    }
    if (size < curves->scratchSize)
    {
        return mani_errorCapacity;
    }
    if (curves->count == 0)
    {
        return mani_success;
    }
    // Curves need scratch (their scratch size is above 0), so a NULL one
    // was refused above; this says so to the analyzer.
    if (scratch == NULL)
    {
        return mani_errorInvalid;
    }
    const maniGraphBinding* binding = instance->binding;
    // The walk reads the instance only; the evaluation's fields it uses
    // are those reading the graph, the binding and the instance's cells.
    Walk w = {{instance, binding, &binding->graph, NULL, (maniGraphEvalParts){0}, NULL, NULL, NULL,
               NULL, NULL, NULL, NULL, 0},
              curves,
              scratch,
              NULL,
              NULL};
    w.weights = w.values + (size_t)binding->graph.nodeCount * curves->count;
    w.room = w.weights + binding->maxInputs;
    MANI_ASSERT(binding->graph.nodeCount >= 1);
    uint32_t last = binding->graph.nodeCount - 1;
    for (uint32_t p = 0; p <= last; ++p)
    {
        if (maniGraphEvalState(&w.e, p)->weight > 0.0f)
        {
            Node(&w, p);
        }
    }
    const float* output = maniGraphEvalState(&w.e, last)->weight > 0.0f ? ValuesOf(&w, last) : NULL;
    for (uint32_t i = 0; i < curves->count; ++i)
    {
        values[i] = output != NULL ? output[i] : 0.0f;
    }
    return mani_success;
}

maniResult maniGraphInstance_EvaluateCurves(maniGraphInstance* instance,
                                            const maniGraphCurves* curves, void* scratch,
                                            size_t size, float* valuesOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = EvaluateCurvesWork(instance, curves, scratch, size, valuesOut);
    maniFloatEnvLeave(env);
    return result;
}
