// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2021 Daniel Holden (Motion-Matching)
//
// Evaluating a learned model's networks, as Holden's nnet.h:
// the inputs normalized, each layer's outputs started from its biases and
// added each input times its weights (inputs of exactly 0 skipped, as the
// ReLU makes many), input by input with the output innermost, ReLU on
// every layer but the last, the outputs denormalized. Every sum runs in
// that order in binary32 with no contraction, so the bits are the same on
// every target, vectorized or not.
//
// Altered from Holden's Motion-Matching (nnet.h and lmm.h).
// His: the order a network is evaluated in, inputs of 0 skipped, and
// what the three networks take and give.
// Ours: the file's views and checks, 16-bit weights, parts of a layer, and
// the poses.
// His license is in LICENSES/MIT-motion-matching.txt.

#include "learned_eval.h"

#include "bytes.h"
#include "fpenv.h"
#include "learned_file.h"
#include "learned_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/learned.h"
#include "maul-anim/pose.h"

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

// A network's place in the file: its layers, what it takes and gives
// (its role's), where its values and weights start (in values and
// weights), and whether its layers' values and weights lie within the
// file's.
typedef struct Network
{
    uint32_t firstLayer;
    uint32_t layerCount;
    uint32_t in;
    uint32_t out;
    uint64_t values;
    uint64_t weights;
    bool fits;
} Network;

// Network n's layers from layer first, within the layers: in bytes
// changed since the open, a count past them is cut at their end (and a
// network left none does not fit).
static uint32_t LayerCount(const maniLearnedModel* m, uint32_t n, uint32_t first)
{
    uint32_t count = maniLoadU32(maniLearnedSection(m, maniLearnedNetworkSection) +
                                 (size_t)n * MANI_LEARNED_NETWORK_SIZE);
    uint32_t left = m->layerCount - first;
    return count < left ? count : left;
}

// Layer l's outputs; a network's last layer gives its role's, out. Each
// layer takes the outputs of the one before it, the first its role's, as
// the open checked; in bytes changed since the open, a hidden layer's
// width is at most the widest the open saw, which the scratch holds.
static uint32_t LayerOutputs(const maniLearnedModel* m, uint32_t l, bool last, uint32_t out)
{
    if (last)
    {
        return out;
    }
    uint32_t width = maniLoadU32(maniLearnedSection(m, maniLearnedLayerSection) +
                                 (size_t)l * MANI_LEARNED_LAYER_SIZE + 4);
    return width < m->widest ? width : m->widest;
}

// Network n, its offsets summed over the networks and layers before it.
static Network Locate(const maniLearnedModel* m, uint32_t n)
{
    Network w = {0, 0, 0, 0, 0, 0, false};
    bool narrow = m->weightFormat == maniLearnedWeightsInt16;
    for (uint32_t k = 0; k <= n; ++k)
    {
        w.layerCount = LayerCount(m, k, w.firstLayer);
        maniLearnedRole(m, k, &w.in, &w.out);
        uint64_t values = w.values + 2 * (uint64_t)w.in + 2 * (uint64_t)w.out;
        uint64_t weights = w.weights;
        uint32_t inputs = w.in;
        uint32_t end = w.firstLayer + w.layerCount;
        for (uint32_t l = w.firstLayer; l < end; ++l)
        {
            uint32_t outputs = LayerOutputs(m, l, l + 1 == end, w.out);
            values += outputs + (narrow ? inputs : 0u);
            weights += (uint64_t)inputs * outputs;
            inputs = outputs;
        }
        if (k == n)
        {
            w.fits = w.layerCount > 0 && values <= m->valueCount && weights <= m->weightCount;
            break;
        }
        w.values = values;
        w.weights = weights;
        w.firstLayer = end;
    }
    return w;
}

// Outputs first to end of one layer: to = biases + each input of from
// times its weights.
static void Layer(const maniLearnedModel* m, uint32_t inputs, uint32_t outputs, uint32_t first,
                  uint32_t end, const uint8_t* values, uint64_t weights, const float* from,
                  float* to)
{
    for (uint32_t o = first; o < end; ++o)
    {
        to[o] = LoadF32(values + 4 * (size_t)o);
    }
    if (m->weightFormat == maniLearnedWeightsFloat32)
    {
        const uint8_t* w = maniLearnedSection(m, maniLearnedWeightSection) + 4 * weights;
        for (uint32_t i = 0; i < inputs; ++i)
        {
            float x = from[i];
            if (x == 0.0f)
            {
                continue;
            }
            const uint8_t* row = w + 4 * (size_t)i * outputs;
            for (uint32_t o = first; o < end; ++o)
            {
                to[o] += x * LoadF32(row + 4 * (size_t)o);
            }
        }
        return;
    }
    const uint8_t* w = maniLearnedSection(m, maniLearnedWeightSection) + 2 * weights;
    const uint8_t* scales = values + 4 * (size_t)outputs;
    for (uint32_t i = 0; i < inputs; ++i)
    {
        float x = from[i] * LoadF32(scales + 4 * (size_t)i);
        if (x == 0.0f)
        {
            continue;
        }
        const uint8_t* row = w + 2 * (size_t)i * outputs;
        for (uint32_t o = first; o < end; ++o)
        {
            to[o] += x * (float)(int16_t)maniLoadU16(row + 2 * (size_t)o);
        }
    }
}

// ReLU on count values in place.
static void Rectify(float* values, uint32_t count)
{
    for (uint32_t o = 0; o < count; ++o)
    {
        values[o] = values[o] > 0.0f ? values[o] : 0.0f;
    }
}

// Network n on input, its last layer's outputs from first to end only (end
// past them meaning all); returns its outputs (those at their places),
// which lie in the scratch, or NULL for a network whose layers need more
// values or weights than the file holds (bytes changed since the open).
// The last layer's inputs (a network of more than one layer) are kept in
// keep as they are computed, or taken from kept in place of every layer
// before the last.
// Out of line: each public call would otherwise take a copy.
static MANI_NOINLINE float* EvaluatePart(const maniLearnedModel* m, uint32_t n, const float* input,
                                         uint32_t first, uint32_t end, float* scratch, float* keep,
                                         const float* kept)
{
    Network w = Locate(m, n);
    if (!w.fits)
    {
        return NULL;
    }
    end = end < w.out ? end : w.out;
    float* a = scratch;
    float* b = scratch + m->widest;
    const uint8_t* v = maniLearnedSection(m, maniLearnedValueSection) + 4 * w.values;
    for (uint32_t i = 0; i < (kept != NULL ? 0u : w.in); ++i)
    {
        a[i] = (input[i] - LoadF32(v + 4 * (size_t)i)) / LoadF32(v + 4 * ((size_t)w.in + i));
    }
    const uint8_t* outputs = v + 8 * (size_t)w.in;
    v += 8 * ((size_t)w.in + w.out);
    uint64_t weights = w.weights;
    bool narrow = m->weightFormat == maniLearnedWeightsInt16;
    uint32_t last = w.firstLayer + w.layerCount - 1;
    uint32_t inputs = w.in;
    // The hidden layers; reusing, only their places are passed.
    for (uint32_t l = w.firstLayer; l < last; ++l)
    {
        uint32_t count = LayerOutputs(m, l, false, w.out);
        if (kept == NULL)
        {
            Layer(m, inputs, count, 0u, count, v, weights, a, b);
            Rectify(b, count);
        }
        v += 4 * ((size_t)count + (narrow ? inputs : 0u));
        weights += (uint64_t)inputs * count;
        float* t = a;
        a = b;
        b = t;
        inputs = count;
    }
    if (keep != NULL)
    {
        memcpy(keep, a, sizeof(float) * inputs);
    }
    Layer(m, inputs, w.out, first, end, v, weights, kept != NULL ? kept : a, b);
    for (uint32_t o = first; o < end; ++o)
    {
        b[o] = b[o] * LoadF32(outputs + 4 * ((size_t)w.out + o)) + LoadF32(outputs + 4 * (size_t)o);
    }
    return b;
}

static float* Evaluate(const maniLearnedModel* m, uint32_t n, const float* input, float* scratch)
{
    return EvaluatePart(m, n, input, 0, UINT32_MAX, scratch, NULL, NULL);
}

uint32_t maniLearnedHiddenCount(const maniLearnedModel* model)
{
    Network w = Locate(model, MANI_LEARNED_DECOMPRESSOR);
    uint32_t last = w.firstLayer + w.layerCount - 1;
    return w.layerCount > 1 ? LayerOutputs(model, last - 1, false, w.out) : 0u;
}

MANI_NODISCARD static bool AllFinite(const float* values, uint32_t count)
{
    for (uint32_t k = 0; k < count; ++k)
    {
        if (!(fabsf(values[k]) < HUGE_VALF))
        {
            return false;
        }
    }
    return true;
}

bool maniLearnedDecompressMotion(const maniLearnedModel* model, const float* state, float* out,
                                 void* scratch, float* hidden)
{
    uint32_t first = 9 * model->boneCount + 3 * model->scaledBoneCount;
    uint32_t end = model->outputCount;
    const float* a =
        EvaluatePart(model, MANI_LEARNED_DECOMPRESSOR, state, first, end, scratch, hidden, NULL);
    if (a == NULL || !AllFinite(a + first, end - first))
    {
        return false;
    }
    memcpy(out, a + first, sizeof(float) * (size_t)(end - first));
    return true;
}

size_t maniLearnedModel_GetScratchSize(const maniLearnedModel* model)
{
    return maniLearnedModelValid(model) ? 2 * sizeof(float) * (size_t)model->widest : 0;
}

MANI_NODISCARD static bool ScratchFits(const maniLearnedModel* m, const void* scratch, size_t size)
{
    return scratch != NULL && (uintptr_t)scratch % sizeof(float) == 0 &&
           size >= maniLearnedModel_GetScratchSize(m);
}

static MANI_NOINLINE maniResult LearnedProjectWork(const maniLearnedModel* model,
                                                   uint32_t projector, const float* query,
                                                   float* stateOut, uint32_t capacity,
                                                   uint32_t* countOut, void* scratch,
                                                   size_t scratchSize)
{
    if (!maniLearnedModelValid(model) || (stateOut == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    uint32_t count = model->featureCount + model->latentCount;
    if (countOut != NULL)
    {
        *countOut = count;
    }
    // A state is never empty, so a NULL state only measures.
    if (stateOut == NULL || capacity < count)
    {
        return mani_errorCapacity;
    }
    if (query == NULL || projector >= model->projectorCount ||
        !ScratchFits(model, scratch, scratchSize) || !AllFinite(query, model->featureCount))
    {
        return mani_errorInvalid;
    }
    const float* out = Evaluate(model, MANI_LEARNED_PROJECTORS + projector, query, scratch);
    // Finite weights, every one checked at open, can still carry a value
    // past the float range: the model's data, refused.
    if (out == NULL || !AllFinite(out, count))
    {
        return mani_errorFormat;
    }
    memcpy(stateOut, out, sizeof(float) * count);
    return mani_success;
}

maniResult maniLearnedModel_Project(const maniLearnedModel* model, uint32_t projector,
                                    const float* query, float* stateOut, uint32_t capacity,
                                    uint32_t* countOut, void* scratch, size_t scratchSize)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = LearnedProjectWork(model, projector, query, stateOut, capacity, countOut,
                                           scratch, scratchSize);
    maniFloatEnvLeave(env);
    return result;
}

static MANI_NOINLINE maniResult LearnedStepWork(const maniLearnedModel* model, float* state,
                                                void* scratch, size_t scratchSize)
{
    bool valid = maniLearnedModelValid(model);
    uint32_t count = valid ? model->featureCount + model->latentCount : 0;
    if (!valid || state == NULL || !ScratchFits(model, scratch, scratchSize) ||
        !AllFinite(state, count))
    {
        return mani_errorInvalid;
    }
    const float* rate = Evaluate(model, MANI_LEARNED_STEPPER, state, scratch);
    if (rate == NULL)
    {
        return mani_errorFormat;
    }
    float seconds = 1.0f / model->stepRate;
    // Checked whole before any is written, so a refused step leaves the
    // state as it was.
    for (uint32_t k = 0; k < count; ++k)
    {
        if (!(fabsf(state[k] + seconds * rate[k]) < HUGE_VALF))
        {
            return mani_errorFormat;
        }
    }
    for (uint32_t k = 0; k < count; ++k)
    {
        state[k] += seconds * rate[k];
    }
    return mani_success;
}

maniResult maniLearnedModel_Step(const maniLearnedModel* model, float* state, void* scratch,
                                 size_t scratchSize)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = LearnedStepWork(model, state, scratch, scratchSize);
    maniFloatEnvLeave(env);
    return result;
}

// A rotation from the first two columns of its matrix: the first
// normalized, the third the normalized cross of it and the second (any
// axis square to the first when they are parallel), the second their
// cross; then Shepperd's method, w not negative.
static maniQuat FromColumns(maniVec3 x, maniVec3 y)
{
    maniVec3 c0 = maniVec3Normalize(x, maniVec3Make(1.0f, 0.0f, 0.0f));
    maniVec3 least = fabsf(c0.x) <= fabsf(c0.y) && fabsf(c0.x) <= fabsf(c0.z)
                         ? maniVec3Make(1.0f, 0.0f, 0.0f)
                         : (fabsf(c0.y) <= fabsf(c0.z) ? maniVec3Make(0.0f, 1.0f, 0.0f)
                                                       : maniVec3Make(0.0f, 0.0f, 1.0f));
    maniVec3 square = maniVec3Normalize(maniVec3Cross(c0, least), least);
    maniVec3 c2 = maniVec3Normalize(maniVec3Cross(c0, y), square);
    maniVec3 c1 = maniVec3Cross(c2, c0);
    float trace = c0.x + c1.y + c2.z;
    maniQuat q;
    if (trace >= c0.x && trace >= c1.y && trace >= c2.z)
    {
        q = (maniQuat){c1.z - c2.y, c2.x - c0.z, c0.y - c1.x, 1.0f + trace};
    }
    else if (c0.x >= c1.y && c0.x >= c2.z)
    {
        q = (maniQuat){1.0f + c0.x - c1.y - c2.z, c0.y + c1.x, c2.x + c0.z, c1.z - c2.y};
    }
    else if (c1.y >= c2.z)
    {
        q = (maniQuat){c0.y + c1.x, 1.0f + c1.y - c0.x - c2.z, c1.z + c2.y, c2.x - c0.z};
    }
    else
    {
        q = (maniQuat){c2.x + c0.z, c1.z + c2.y, 1.0f + c2.z - c0.x - c1.y, c0.y - c1.x};
    }
    q = maniQuatNormalize(q);
    return q.w < 0.0f ? (maniQuat){-q.x, -q.y, -q.z, -q.w} : q;
}

static maniVec3 Vec3(const float* v)
{
    return maniVec3Make(v[0], v[1], v[2]);
}

// The pose from the outputs: each bone's translation and rotation, its
// scale given (scaled bones, in order) or the model's.
static void Pose(const maniLearnedModel* m, const float* out, maniPose* pose)
{
    const float* scaled = out + 9 * (size_t)m->boneCount;
    const uint8_t* bones = maniLearnedSection(m, maniLearnedBoneSection);
    const uint8_t* scales = bones + 4 * (size_t)m->scaledBoneCount;
    uint32_t next = 0;
    for (uint32_t b = 0; b < m->boneCount; ++b)
    {
        const float* t = out + 9 * (size_t)b;
        maniVec3 scale;
        if (next < m->scaledBoneCount && maniLoadU32(bones + 4 * (size_t)next) == b)
        {
            scale = Vec3(scaled + 3 * (size_t)next++);
        }
        else
        {
            const uint8_t* s = scales + 12 * (size_t)b;
            scale = maniVec3Make(LoadF32(s), LoadF32(s + 4), LoadF32(s + 8));
        }
        maniPose_SetLocal(pose, b,
                          (maniTransform){Vec3(t), FromColumns(Vec3(t + 3), Vec3(t + 6)), scale});
    }
}

static MANI_NOINLINE maniResult LearnedDecompressWork(const maniLearnedModel* model,
                                                      const float* state, maniLearnedOutput* output,
                                                      void* scratch, size_t scratchSize)
{
    return maniLearnedDecompressFrom(model, state, output, scratch, scratchSize, NULL);
}

maniResult maniLearnedModel_Decompress(const maniLearnedModel* model, const float* state,
                                       maniLearnedOutput* resultOut, void* scratch,
                                       size_t scratchSize)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = LearnedDecompressWork(model, state, resultOut, scratch, scratchSize);
    maniFloatEnvLeave(env);
    return result;
}

maniResult maniLearnedDecompressFrom(const maniLearnedModel* model, const float* state,
                                     maniLearnedOutput* output, void* scratch, size_t scratchSize,
                                     const float* hidden)
{
    bool valid = maniLearnedModelValid(model);
    uint32_t count = valid ? model->featureCount + model->latentCount : 0;
    if (!valid || state == NULL || output == NULL || !ScratchFits(model, scratch, scratchSize) ||
        !AllFinite(state, count) ||
        (output->pose != NULL && (maniPose_GetBoneCount(output->pose) != model->boneCount ||
                                  maniPose_IsDifference(output->pose))))
    {
        return mani_errorInvalid;
    }
    if ((output->floatTracks != NULL && output->floatTrackCapacity < model->floatTrackCount) ||
        (output->events != NULL && output->eventCapacity < model->eventCount))
    {
        return mani_errorCapacity;
    }
    const float* out =
        EvaluatePart(model, MANI_LEARNED_DECOMPRESSOR, state, 0, UINT32_MAX, scratch, NULL, hidden);
    // Every output finite before any is written; finite outputs make a
    // finite pose, as the rotation's columns are normalized in binary64.
    if (out == NULL || !AllFinite(out, model->outputCount))
    {
        return mani_errorFormat;
    }
    if (output->pose != NULL)
    {
        Pose(model, out, output->pose);
    }
    const float* root = out + 9 * (size_t)model->boneCount + 3 * (size_t)model->scaledBoneCount;
    output->rootVelocity = Vec3(root);
    output->rootAngularVelocity = Vec3(root + 3);
    if (output->floatTracks != NULL)
    {
        memcpy(output->floatTracks, root + 6, sizeof(float) * model->floatTrackCount);
    }
    if (output->events != NULL)
    {
        memcpy(output->events, root + 6 + model->floatTrackCount,
               sizeof(float) * model->eventCount);
    }
    return mani_success;
}
