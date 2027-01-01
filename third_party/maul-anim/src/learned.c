// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A learned model file's view: every section checked once as
// hostile input (the networks' shapes against their roles, every value
// and name), then read in place.

#include "maul-anim/learned.h"

#include "bytes.h"
#include "container.h"
#include "fpenv.h"
#include "invariant.h"
#include "learned_file.h"
#include "learned_view.h"
#include "match_file.h"
#include "match_view.h"
#include "text.h"
#include "view.h"

#include "maul-anim/base.h"
#include "maul-anim/match.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

uint64_t maniLearnedComputeIdentity(const uint8_t* const data[MANI_LEARNED_SECTIONS],
                                    const uint64_t sizes[MANI_LEARNED_SECTIONS])
{
    uint64_t hash = MANI_HASH_INIT;
    for (uint32_t i = 0; i < MANI_LEARNED_SECTIONS; ++i)
    {
        hash = maniHashBytes(hash, data[i], sizes[i]);
    }
    return hash;
}

static maniFileResult Fail(uint64_t offset)
{
    return (maniFileResult){mani_errorFormat, 0, offset};
}

static const maniFileResult kOk = {mani_success, 0, 0};

static float LoadF32(const uint8_t* p)
{
    float v = 0.0f;
    memcpy(&v, p, sizeof v);
    return v;
}

MANI_NODISCARD static bool Finite(float v)
{
    return fabsf(v) < HUGE_VALF;
}

typedef struct Sections
{
    const uint8_t* data[MANI_LEARNED_SECTIONS];
    uint64_t sizes[MANI_LEARNED_SECTIONS];
    uint64_t at[MANI_LEARNED_SECTIONS];
    // Where each one's size is in the table; 12 (the header's section
    // count) for an absent one.
    uint64_t entry[MANI_LEARNED_SECTIONS];
} Sections;

static const uint8_t kEmpty = 0;

static maniFileResult LoadSections(const maniContainer* c, Sections* s)
{
    for (uint32_t i = 0; i < MANI_LEARNED_SECTIONS; ++i)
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
        MANI_ASSERT(tag >= 1 && tag <= MANI_LEARNED_SECTIONS);
        uint64_t size = maniLoadU64(entry + 16);
        // The container refuses an empty entry: an empty section is left out.
        MANI_ASSERT(size > 0);
        uint64_t offset = maniLoadU64(entry + 8);
        s->data[tag - 1] = c->bytes + offset;
        s->sizes[tag - 1] = size;
        s->at[tag - 1] = offset;
        s->entry[tag - 1] = entryAt + 16;
    }
    return kOk;
}

// The header's counts within their limits, the rate, the axes on two
// different lines; the weight format, 16-bit when its section is there
// (CheckSizes checks it), else binary32.
static maniFileResult CheckHeader(const Sections* s, maniLearnedModel* m)
{
    if (s->sizes[0] != MANI_LEARNED_HEADER_SIZE)
    {
        return Fail(s->entry[0]);
    }
    const uint8_t* h = s->data[0];
    uint64_t at = s->at[0];
    uint32_t counts[10];
    // Bones, features, channels, times, latent, scaled bones (at most the
    // bones), float tracks, events, Projectors; then the layers, at least
    // one a network.
    const uint32_t lows[9] = {1, 1, 1, 1, 1, 0, 0, 0, 1};
    uint32_t highs[9] = {MANI_MAX_BONES,
                         MANI_MAX_MATCH_FEATURES,
                         MANI_MAX_MATCH_CHANNELS,
                         MANI_MAX_MATCH_CHANNELS * MANI_MAX_MATCH_TIMES,
                         MANI_MAX_LEARNED_LATENT,
                         MANI_MAX_BONES,
                         MANI_MAX_LEARNED_FLOAT_TRACKS,
                         MANI_MAX_LEARNED_EVENTS,
                         MANI_MAX_LEARNED_PROJECTORS};
    for (uint32_t k = 0; k < 10; ++k)
    {
        counts[k] = maniLoadU32(h + 16 + 4 * k);
        uint32_t networks = k == 9 ? MANI_LEARNED_PROJECTORS + counts[8] : 0u;
        uint32_t low = k < 9 ? lows[k] : networks;
        uint32_t high = k < 9 ? highs[k] : networks * MANI_MAX_LEARNED_LAYERS;
        high = k == 5 ? counts[0] : high;
        if (counts[k] < low || counts[k] > high)
        {
            return Fail(at + 16 + 4 * k);
        }
    }
    float rate = LoadF32(h + 56);
    const bool valid[3] = {rate > 0.0f && rate <= MANI_MAX_LEARNED_RATE,
                           maniLoadU32(h + 60) <= maniMatchAxisNegativeZ,
                           maniLoadU32(h + 64) <= maniMatchAxisNegativeZ &&
                               maniLoadU32(h + 64) % 3 != maniLoadU32(h + 60) % 3};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (!valid[k])
        {
            return Fail(at + 56 + 4 * k);
        }
    }
    uint32_t format = maniLearnedTagWeightFormat - 1;
    *m = (maniLearnedModel){.skeletonIdentity = maniLoadU64(h),
                            .databaseIdentity = maniLoadU64(h + 8),
                            .boneCount = counts[0],
                            .featureCount = counts[1],
                            .channelCount = counts[2],
                            .timeCount = counts[3],
                            .latentCount = counts[4],
                            .scaledBoneCount = counts[5],
                            .floatTrackCount = counts[6],
                            .eventCount = counts[7],
                            .projectorCount = counts[8],
                            .layerCount = counts[9],
                            .weightFormat = s->sizes[format] != 0 ? maniLearnedWeightsInt16
                                                                  : maniLearnedWeightsFloat32,
                            .stepRate = rate,
                            .up = maniLoadU32(h + 60),
                            .forward = maniLoadU32(h + 64)};
    m->outputCount = (uint32_t)maniLearnedOutputCount(m->boneCount, m->scaledBoneCount,
                                                      m->floatTrackCount, m->eventCount);
    return kOk;
}

// A section of an exact size: absent when that size is 0.
static maniFileResult CheckSize(const Sections* s, uint32_t tag, uint64_t size)
{
    return s->sizes[tag - 1] == size ? kOk : Fail(s->entry[tag - 1]);
}

// The sections the header's counts size.
static maniFileResult CheckSizes(const Sections* s, maniLearnedModel* m)
{
    const uint64_t sizes[8] = {
        (uint64_t)m->channelCount * MANI_LEARNED_CHANNEL_SIZE,
        4 * (uint64_t)m->timeCount,
        8 * (uint64_t)m->featureCount,
        4 * (uint64_t)m->scaledBoneCount + 12 * (uint64_t)m->boneCount,
        (uint64_t)(MANI_LEARNED_PROJECTORS + m->projectorCount) * MANI_LEARNED_NETWORK_SIZE,
        (uint64_t)m->layerCount * MANI_LEARNED_LAYER_SIZE,
        (uint64_t)(m->floatTrackCount + m->eventCount) * MANI_LEARNED_NAME_SIZE,
        m->weightFormat == maniLearnedWeightsInt16 ? 4u : 0u};
    const uint32_t tags[8] = {maniLearnedTagChannels,      maniLearnedTagTimes,
                              maniLearnedTagNormalization, maniLearnedTagBones,
                              maniLearnedTagNetworks,      maniLearnedTagLayers,
                              maniLearnedTagNames,         maniLearnedTagWeightFormat};
    for (uint32_t k = 0; k < 8; ++k)
    {
        maniFileResult r = CheckSize(s, tags[k], sizes[k]);
        if (r.result != mani_success)
        {
            return r;
        }
    }
    m->nameBytesSize = s->sizes[maniLearnedTagNameBytes - 1];
    // The weight format's section, there for 16-bit weights alone.
    const uint32_t format = maniLearnedTagWeightFormat - 1;
    return m->weightFormat == maniLearnedWeightsInt16 &&
                   maniLoadU32(s->data[format]) != maniLearnedWeightsInt16
               ? Fail(s->at[format])
               : kOk;
}

// One channel's words in order (kind, bone, axis, times, first time,
// first feature, features, weight), the first wrong one's place.
static uint32_t ChannelWrong(const maniLearnedModel* m, const uint8_t* e, uint32_t timeAt,
                             uint32_t featureAt)
{
    uint32_t kind = maniLoadU32(e);
    uint32_t times = maniLoadU32(e + 12);
    bool bone = (uint32_t)kind <= maniMatchBoneFacing;
    float weight = LoadF32(e + 28);
    const bool valid[8] = {(uint32_t)kind <= maniMatchFloatTrack,
                           bone ? maniLoadU32(e + 4) < m->boneCount : maniLoadU32(e + 4) == 0,
                           kind == maniMatchBoneFacing
                               ? maniLoadU32(e + 8) <= maniMatchAxisNegativeZ
                               : maniLoadU32(e + 8) == 0,
                           times >= 1 && times <= MANI_MAX_MATCH_TIMES,
                           maniLoadU32(e + 16) == timeAt,
                           maniLoadU32(e + 20) == featureAt,
                           maniLoadU32(e + 24) == maniMatchChannelWidth(kind) * times,
                           weight > 0.0f && weight < HUGE_VALF};
    for (uint32_t k = 0; k < 8; ++k)
    {
        if (!valid[k])
        {
            return 4 * k;
        }
    }
    return UINT32_MAX;
}

static maniFileResult CheckChannels(const maniLearnedModel* m, const Sections* s)
{
    uint32_t timeAt = 0;
    uint32_t featureAt = 0;
    for (uint32_t c = 0; c < m->channelCount; ++c)
    {
        const uint8_t* e =
            s->data[maniLearnedTagChannels - 1] + (size_t)c * MANI_LEARNED_CHANNEL_SIZE;
        uint64_t here = s->at[maniLearnedTagChannels - 1] + (uint64_t)c * MANI_LEARNED_CHANNEL_SIZE;
        uint32_t wrong = ChannelWrong(m, e, timeAt, featureAt);
        if (wrong != UINT32_MAX)
        {
            return Fail(here + wrong);
        }
        timeAt += maniLoadU32(e + 12);
        featureAt += maniLoadU32(e + 24);
        if (timeAt > m->timeCount || featureAt > m->featureCount)
        {
            return Fail(here + (timeAt > m->timeCount ? 12 : 24));
        }
    }
    if (timeAt != m->timeCount || featureAt != m->featureCount)
    {
        return Fail(s->at[0] + (timeAt != m->timeCount ? 28 : 20));
    }
    for (uint32_t t = 0; t < m->timeCount; ++t)
    {
        if (!(fabsf(LoadF32(s->data[maniLearnedTagTimes - 1] + 4 * (size_t)t)) <=
              MANI_MAX_MATCH_REACH))
        {
            return Fail(s->at[maniLearnedTagTimes - 1] + 4 * (uint64_t)t);
        }
    }
    return kOk;
}

// The normalization's offsets finite, its scales finite and above 0; the
// scaled bones increasing within the bones, every bone's scale finite.
static maniFileResult CheckFeaturesAndBones(const maniLearnedModel* m, const Sections* s)
{
    for (uint32_t f = 0; f < 2 * m->featureCount; ++f)
    {
        float v = LoadF32(s->data[maniLearnedTagNormalization - 1] + 4 * (size_t)f);
        if (!(f < m->featureCount ? Finite(v) : v > 0.0f && v < HUGE_VALF))
        {
            return Fail(s->at[maniLearnedTagNormalization - 1] + 4 * (uint64_t)f);
        }
    }
    uint64_t at = s->at[maniLearnedTagBones - 1];
    for (uint32_t k = 0; k < m->scaledBoneCount; ++k)
    {
        uint32_t bone = maniLoadU32(s->data[maniLearnedTagBones - 1] + 4 * (size_t)k);
        if (bone >= m->boneCount ||
            (k > 0 && bone <= maniLoadU32(s->data[maniLearnedTagBones - 1] + 4 * (size_t)k - 4)))
        {
            return Fail(at + 4 * (uint64_t)k);
        }
    }
    const uint8_t* scales = s->data[maniLearnedTagBones - 1] + 4 * (size_t)m->scaledBoneCount;
    for (uint32_t k = 0; k < 3 * m->boneCount; ++k)
    {
        if (!Finite(LoadF32(scales + 4 * (size_t)k)))
        {
            return Fail(at + 4 * (uint64_t)m->scaledBoneCount + 4 * (uint64_t)k);
        }
    }
    return kOk;
}

// The values and weights the shapes give, counted as the networks are
// checked.
typedef struct Totals
{
    uint64_t values;
    uint64_t weights;
} Totals;

// Network n's record and layers from layer first on: its layer count,
// tags (0 for the Decompressor and Stepper), each layer's sizes within
// the width and chained, the first input and last output its role's.
static maniFileResult CheckNetwork(maniLearnedModel* m, const Sections* s, uint32_t n,
                                   uint32_t first, Totals* t)
{
    const uint8_t* e = s->data[maniLearnedTagNetworks - 1] + (size_t)n * MANI_LEARNED_NETWORK_SIZE;
    uint64_t here = s->at[maniLearnedTagNetworks - 1] + (uint64_t)n * MANI_LEARNED_NETWORK_SIZE;
    uint32_t count = maniLoadU32(e);
    bool projector = n >= MANI_LEARNED_PROJECTORS;
    const bool valid[3] = {
        count >= 1 && count <= MANI_MAX_LEARNED_LAYERS && count <= m->layerCount - first,
        projector || maniLoadU32(e + 4) == 0, projector || maniLoadU32(e + 8) == 0};
    for (uint32_t k = 0; k < 3; ++k)
    {
        if (!valid[k])
        {
            return Fail(here + 4 * k);
        }
    }
    uint32_t in = 0;
    uint32_t out = 0;
    maniLearnedRole(m, n, &in, &out);
    t->values += 2 * (uint64_t)in + 2 * (uint64_t)out;
    uint32_t previous = in;
    for (uint32_t l = first; l < first + count; ++l)
    {
        const uint8_t* layer =
            s->data[maniLearnedTagLayers - 1] + (size_t)l * MANI_LEARNED_LAYER_SIZE;
        uint64_t at = s->at[maniLearnedTagLayers - 1] + (uint64_t)l * MANI_LEARNED_LAYER_SIZE;
        uint32_t inputs = maniLoadU32(layer);
        uint32_t outputs = maniLoadU32(layer + 4);
        if (inputs != previous)
        {
            return Fail(at);
        }
        bool last = l + 1 == first + count;
        if (outputs < 1 || outputs > MANI_MAX_LEARNED_WIDTH || (last && outputs != out))
        {
            return Fail(at + 4);
        }
        t->values += outputs + (m->weightFormat == maniLearnedWeightsInt16 ? inputs : 0u);
        t->weights += (uint64_t)inputs * outputs;
        if (t->weights > MANI_MAX_LEARNED_WEIGHTS)
        {
            return Fail(at + 4);
        }
        m->widest = inputs > m->widest ? inputs : m->widest;
        m->widest = outputs > m->widest ? outputs : m->widest;
        previous = outputs;
    }
    return kOk;
}

static maniFileResult CheckNetworks(maniLearnedModel* m, const Sections* s, Totals* t)
{
    uint32_t first = 0;
    for (uint32_t n = 0; n < MANI_LEARNED_PROJECTORS + m->projectorCount; ++n)
    {
        maniFileResult r = CheckNetwork(m, s, n, first, t);
        if (r.result != mani_success)
        {
            return r;
        }
        first += maniLoadU32(s->data[maniLearnedTagNetworks - 1] +
                             (size_t)n * MANI_LEARNED_NETWORK_SIZE);
    }
    return first == m->layerCount ? kOk : Fail(s->at[0] + 52);
}

// Every value finite; each network's input scales not 0, and with 16-bit
// weights each layer's input scales not below 0.
static maniFileResult CheckValues(const maniLearnedModel* m, const Sections* s, uint64_t count)
{
    maniFileResult r = CheckSize(s, maniLearnedTagValues, 4 * count);
    uint64_t base = s->at[maniLearnedTagValues - 1];
    uint64_t v = 0;
    uint32_t layer = 0;
    for (uint32_t n = 0;
         r.result == mani_success && n < MANI_LEARNED_PROJECTORS + m->projectorCount; ++n)
    {
        uint32_t in = 0;
        uint32_t out = 0;
        maniLearnedRole(m, n, &in, &out);
        for (uint64_t k = 0; k < 2 * (uint64_t)in + 2 * (uint64_t)out; ++k, ++v)
        {
            float x = LoadF32(s->data[maniLearnedTagValues - 1] + 4 * v);
            bool scale = k >= in && k < 2 * (uint64_t)in;
            if (!Finite(x) || (scale && x == 0.0f))
            {
                return Fail(base + 4 * v);
            }
        }
        uint32_t layers = maniLoadU32(s->data[maniLearnedTagNetworks - 1] +
                                      (size_t)n * MANI_LEARNED_NETWORK_SIZE);
        for (uint32_t l = layer; l < layer + layers; ++l)
        {
            const uint8_t* e =
                s->data[maniLearnedTagLayers - 1] + (size_t)l * MANI_LEARNED_LAYER_SIZE;
            uint64_t biases = maniLoadU32(e + 4);
            uint64_t scales = m->weightFormat == maniLearnedWeightsInt16 ? maniLoadU32(e) : 0u;
            for (uint64_t k = 0; k < biases + scales; ++k, ++v)
            {
                float x = LoadF32(s->data[maniLearnedTagValues - 1] + 4 * v);
                if (!Finite(x) || (k >= biases && x < 0.0f))
                {
                    return Fail(base + 4 * v);
                }
            }
        }
        layer += layers;
    }
    return r;
}

// binary32 weights finite; 16-bit ones any, their padding 0.
static maniFileResult CheckWeights(const maniLearnedModel* m, const Sections* s, uint64_t count)
{
    bool wide = m->weightFormat == maniLearnedWeightsFloat32;
    uint64_t size = wide ? 4 * count : (2 * count + 3) / 4 * 4;
    maniFileResult r = CheckSize(s, maniLearnedTagWeights, size);
    uint64_t base = s->at[maniLearnedTagWeights - 1];
    for (uint64_t k = 0; wide && r.result == mani_success && k < count; ++k)
    {
        if (!Finite(LoadF32(s->data[maniLearnedTagWeights - 1] + 4 * k)))
        {
            return Fail(base + 4 * k);
        }
    }
    if (!wide && r.result == mani_success && count % 2 != 0 &&
        maniLoadU16(s->data[maniLearnedTagWeights - 1] + 2 * count) != 0)
    {
        return Fail(base + 2 * count);
    }
    return r;
}

// The names end to end over the name bytes, not empty, UTF-8, unique
// within their list (float tracks, events).
static maniFileResult CheckNames(const maniLearnedModel* m, const Sections* s)
{
    uint32_t count = m->floatTrackCount + m->eventCount;
    uint64_t base = s->at[maniLearnedTagNames - 1];
    uint64_t at = 0;
    for (uint32_t k = 0; k < count; ++k)
    {
        const uint8_t* e = s->data[maniLearnedTagNames - 1] + (size_t)k * MANI_LEARNED_NAME_SIZE;
        uint32_t length = maniLoadU32(e + 4);
        if (maniLoadU32(e) != at)
        {
            return Fail(base + (uint64_t)k * MANI_LEARNED_NAME_SIZE);
        }
        bool fits = length >= 1 && length <= m->nameBytesSize - at;
        if (!fits || !maniValidUtf8(s->data[maniLearnedTagNameBytes - 1] + at, length))
        {
            return Fail(base + (uint64_t)k * MANI_LEARNED_NAME_SIZE + 4);
        }
        uint32_t listStart = k < m->floatTrackCount ? 0u : m->floatTrackCount;
        for (uint32_t j = listStart; j < k; ++j)
        {
            const uint8_t* o =
                s->data[maniLearnedTagNames - 1] + (size_t)j * MANI_LEARNED_NAME_SIZE;
            if (maniLoadU32(o + 4) == length &&
                memcmp(s->data[maniLearnedTagNameBytes - 1] + maniLoadU32(o),
                       s->data[maniLearnedTagNameBytes - 1] + at, length) == 0)
            {
                return Fail(base + (uint64_t)k * MANI_LEARNED_NAME_SIZE + 4);
            }
        }
        at += length;
    }
    return at == m->nameBytesSize ? kOk : Fail(s->entry[maniLearnedTagNameBytes - 1]);
}

static MANI_NOINLINE maniFileResult OpenLearnedModelWork(const void* bytes, size_t size, void* out)
{
    maniLearnedModel* modelOut = out;
    if (modelOut == NULL)
    {
        return (maniFileResult){mani_errorInvalid, 0, 0};
    }
    maniContainer c;
    maniFileResult r = maniOpenContainer(bytes, size, maniKindLearnedModel,
                                         MANI_LEARNED_FORMAT_VERSION, MANI_LEARNED_SECTIONS, &c);
    if (r.result != mani_success)
    {
        return r;
    }
    Sections s;
    maniLearnedModel m;
    Totals t = {0, 0};
    r = LoadSections(&c, &s);
    r = r.result == mani_success ? CheckHeader(&s, &m) : r;
    r = r.result == mani_success ? CheckSizes(&s, &m) : r;
    r = r.result == mani_success ? CheckChannels(&m, &s) : r;
    r = r.result == mani_success ? CheckFeaturesAndBones(&m, &s) : r;
    r = r.result == mani_success ? CheckNetworks(&m, &s, &t) : r;
    r = r.result == mani_success ? CheckValues(&m, &s, t.values) : r;
    r = r.result == mani_success ? CheckWeights(&m, &s, t.weights) : r;
    r = r.result == mani_success ? CheckNames(&m, &s) : r;
    if (r.result != mani_success)
    {
        return r;
    }
    if (maniLearnedComputeIdentity(s.data, s.sizes) != c.identity)
    {
        return Fail(40);
    }
    m.identity = c.identity;
    m.base = bytes;
    m.size = size;
    for (uint32_t k = 0; k < 10; ++k)
    {
        m.sections[k] = s.at[maniLearnedTagChannels - 1 + k];
    }
    m.valueCount = t.values;
    m.weightCount = t.weights;
    m.cookie = MANI_VIEW_COOKIE(maniKindLearnedModel);
    *modelOut = m;
    return kOk;
}

maniFileResult maniOpenLearnedModel(const void* bytes, size_t size, maniLearnedModel* modelOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniFileResult result = maniContainerOpenTagged(bytes, size, modelOut, OpenLearnedModelWork);
    maniFloatEnvLeave(env);
    return result;
}

MANI_NOINLINE bool maniLearnedModelValid(const maniLearnedModel* model)
{
    const maniLearnedModel* m = model;
    if (m == NULL || m->cookie != MANI_VIEW_COOKIE(maniKindLearnedModel) || m->base == NULL ||
        m->featureCount == 0 ||
        (m->weightFormat != maniLearnedWeightsFloat32 &&
         m->weightFormat != maniLearnedWeightsInt16) ||
        !(m->stepRate > 0.0f && m->stepRate <= MANI_MAX_LEARNED_RATE))
    {
        return false;
    }
    // The widest layer holds a state, the features and the outputs, which
    // the evaluation lays in its scratch; the outputs are the bones' and
    // the rest the Decompressor gives, which bounds the bones the pose
    // takes.
    uint64_t state = (uint64_t)m->featureCount + m->latentCount;
    uint64_t outputs =
        maniLearnedOutputCount(m->boneCount, m->scaledBoneCount, m->floatTrackCount, m->eventCount);
    if (m->widest > MANI_MAX_LEARNED_WIDTH || state > m->widest || m->outputCount != outputs ||
        outputs > m->widest ||
        m->layerCount < MANI_LEARNED_PROJECTORS + (uint64_t)m->projectorCount)
    {
        return false;
    }
    bool narrow = m->weightFormat == maniLearnedWeightsInt16;
    const uint64_t bytes[10] = {
        (uint64_t)m->channelCount * MANI_LEARNED_CHANNEL_SIZE,
        4 * (uint64_t)m->timeCount,
        8 * (uint64_t)m->featureCount,
        4 * (uint64_t)m->scaledBoneCount + 12 * (uint64_t)m->boneCount,
        (MANI_LEARNED_PROJECTORS + (uint64_t)m->projectorCount) * MANI_LEARNED_NETWORK_SIZE,
        (uint64_t)m->layerCount * MANI_LEARNED_LAYER_SIZE,
        4 * m->valueCount,
        (narrow ? 2 : 4) * m->weightCount,
        ((uint64_t)m->floatTrackCount + m->eventCount) * MANI_LEARNED_NAME_SIZE,
        m->nameBytesSize};
    bool fits = m->valueCount <= UINT64_MAX / 4 && m->weightCount <= UINT64_MAX / 4;
    for (uint32_t k = 0; k < 10; ++k)
    {
        fits = fits && maniViewFits(m->sections[k], bytes[k], m->size);
    }
    return fits;
}

uint64_t maniLearnedModel_GetIdentity(const maniLearnedModel* model)
{
    return maniLearnedModelValid(model) ? model->identity : 0;
}

uint64_t maniLearnedModel_GetSkeletonIdentity(const maniLearnedModel* model)
{
    return maniLearnedModelValid(model) ? model->skeletonIdentity : 0;
}

uint64_t maniLearnedModel_GetDatabaseIdentity(const maniLearnedModel* model)
{
    return maniLearnedModelValid(model) ? model->databaseIdentity : 0;
}

maniResult maniLearnedModel_GetChannel(const maniLearnedModel* model, uint32_t channel,
                                       maniMatchChannel* channelOut)
{
    if (!maniLearnedModelValid(model) || channelOut == NULL || channel >= model->channelCount)
    {
        return mani_errorInvalid;
    }
    maniMatchChannelOf(maniLearnedSection(model, maniLearnedChannelSection) +
                           (size_t)channel * MANI_LEARNED_CHANNEL_SIZE,
                       maniLearnedSection(model, maniLearnedTimeSection), model->timeCount,
                       model->featureCount, model->boneCount, channelOut);
    return mani_success;
}

maniResult maniLearnedModel_GetNormalization(const maniLearnedModel* model, float* offsetsOut,
                                             float* scalesOut, uint32_t capacity,
                                             uint32_t* countOut)
{
    if (!maniLearnedModelValid(model) || (offsetsOut == NULL && scalesOut == NULL && capacity > 0))
    {
        return mani_errorInvalid;
    }
    if (countOut != NULL)
    {
        *countOut = model->featureCount;
    }
    if (capacity < model->featureCount)
    {
        return mani_errorCapacity;
    }
    size_t bytes = 4 * (size_t)model->featureCount;
    if (offsetsOut != NULL)
    {
        memcpy(offsetsOut, maniLearnedSection(model, maniLearnedNormalizationSection), bytes);
    }
    if (scalesOut != NULL)
    {
        memcpy(scalesOut, maniLearnedSection(model, maniLearnedNormalizationSection) + bytes,
               bytes);
    }
    return mani_success;
}

maniResult maniLearnedModel_GetProjector(const maniLearnedModel* model, uint32_t projector,
                                         uint32_t* requiredOut, uint32_t* excludedOut)
{
    if (!maniLearnedModelValid(model) || projector >= model->projectorCount)
    {
        return mani_errorInvalid;
    }
    const uint8_t* e = maniLearnedSection(model, maniLearnedNetworkSection) +
                       (size_t)(MANI_LEARNED_PROJECTORS + projector) * MANI_LEARNED_NETWORK_SIZE;
    if (requiredOut != NULL)
    {
        *requiredOut = maniLoadU32(e + 4);
    }
    if (excludedOut != NULL)
    {
        *excludedOut = maniLoadU32(e + 8);
    }
    return mani_success;
}

// Name k; in bytes changed since the open, one past the name bytes is
// empty, at their start.
static const char* Name(const maniLearnedModel* model, uint32_t k, size_t* lengthOut)
{
    const uint8_t* e =
        maniLearnedSection(model, maniLearnedNameSection) + (size_t)k * MANI_LEARNED_NAME_SIZE;
    uint64_t offset = maniLoadU32(e);
    uint64_t length = maniLoadU32(e + 4);
    bool named = maniViewFits(offset, length, model->nameBytesSize);
    if (lengthOut != NULL)
    {
        *lengthOut = named ? (size_t)length : 0;
    }
    return (const char*)maniLearnedSection(model, maniLearnedNameByteSection) +
           (named ? offset : 0);
}

uint32_t maniLearnedModel_GetFloatTrackCount(const maniLearnedModel* model)
{
    return maniLearnedModelValid(model) ? model->floatTrackCount : 0;
}

uint32_t maniLearnedModel_GetEventCount(const maniLearnedModel* model)
{
    return maniLearnedModelValid(model) ? model->eventCount : 0;
}

const char* maniLearnedModel_GetFloatTrackName(const maniLearnedModel* model, uint32_t track,
                                               size_t* lengthOut)
{
    if (!maniLearnedModelValid(model) || track >= model->floatTrackCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return Name(model, track, lengthOut);
}

const char* maniLearnedModel_GetEventName(const maniLearnedModel* model, uint32_t event,
                                          size_t* lengthOut)
{
    if (!maniLearnedModelValid(model) || event >= model->eventCount)
    {
        if (lengthOut != NULL)
        {
            *lengthOut = 0;
        }
        return NULL;
    }
    return Name(model, model->floatTrackCount + event, lengthOut);
}
