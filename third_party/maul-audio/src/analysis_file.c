// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Signal analyses as bytes (analysis_file.h, and maul-audio/analysis.h's
// loading and reading): a header, then tagged fields, each value written
// little-endian one at a time. The reader checks the size, the checksum,
// every count against the limits and the counting rules, and every value
// against its range before it allocates or keeps anything.

#include "analysis_file.h"

#include "allocator.h"
#include "analysis_rhythm.h"
#include "crc32.h"
#include "file_fields.h"
#include "fpenv.h"

#include "maul-audio/analysis.h"

#include <string.h>

enum
{
    MIN_RATE = 8000,
    MAX_RATE = 384000,
    FORMAT_VERSION = 1,
    // The header's bytes, and the head field's payload.
    HEADER = 16,
    HEAD = 48
};

static const float SILENT = MAUD_ANALYSIS_SILENT_DB;
static const float LOUDEST = 200.0f;
static const uint8_t MAGIC[8] = {'M', 'A', 'U', 'D', 'A', 'N', 'L', 'S'};

#define TAG_HEAD       MAUD_FIELD_TAG('h', 'e', 'a', 'd')
#define TAG_MOMENTARY  MAUD_FIELD_TAG('m', 'o', 'm', 'e')
#define TAG_SHORT_TERM MAUD_FIELD_TAG('s', 'h', 'r', 't')
#define TAG_ONSETS     MAUD_FIELD_TAG('o', 'n', 's', 't')
#define TAG_BEATS      MAUD_FIELD_TAG('b', 'e', 'a', 't')

MAUD_NODISCARD static bool FiniteIn(float x, float low, float high)
{
    return x >= low && x <= high;
}

static uint8_t* PutU32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
    return p + 4;
}

static uint8_t* PutF32(uint8_t* p, float v)
{
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    return PutU32(p, bits);
}

static uint32_t GetU32(const uint8_t* p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static float GetF32(const uint8_t* p)
{
    uint32_t bits = GetU32(p);
    float v;
    memcpy(&v, &bits, sizeof v);
    return v;
}

uint64_t maudAnalysisFileSize(const maudAnalysisContent* c)
{
    uint64_t size = HEADER + maudFieldSize(HEAD);
    size += c->curvePointCount > 0 ? 2u * maudFieldSize((uint64_t)c->curvePointCount * 4u) : 0u;
    size += c->onsetCount > 0 ? maudFieldSize((uint64_t)c->onsetCount * 8u) : 0u;
    size += c->beatCount > 0 ? maudFieldSize((uint64_t)c->beatCount * 4u) : 0u;
    return size;
}

static uint8_t* PutHead(uint8_t* p, const maudAnalysisContent* c)
{
    maudPutFieldFrame(p, TAG_HEAD, HEAD);
    uint8_t* q = p + MAUD_FIELD_FRAME;
    q = PutU32(q, c->sampleRate);
    q = PutU32(q, c->channelCount);
    q = PutU32(q, c->frameCount);
    q = PutU32(q, c->curvePointCount);
    q = PutU32(q, c->onsetCount);
    q = PutU32(q, c->beatCount);
    q = PutF32(q, c->integratedLoudness);
    q = PutF32(q, c->loudnessRange);
    q = PutF32(q, c->samplePeak);
    q = PutF32(q, c->truePeak);
    q = PutF32(q, c->tempo);
    (void)PutF32(q, c->tempoConfidence);
    return p + maudFieldSize(HEAD);
}

static uint8_t* PutFloats(uint8_t* p, uint32_t tag, const float* values, uint32_t count)
{
    maudPutFieldFrame(p, tag, count * 4u);
    uint8_t* q = p + MAUD_FIELD_FRAME;
    for (uint32_t i = 0; i < count; ++i)
    {
        q = PutF32(q, values[i]);
    }
    return p + maudFieldSize((uint64_t)count * 4u);
}

void maudWriteAnalysisFile(const maudAnalysisContent* c, uint8_t* out, size_t size)
{
    memcpy(out, MAGIC, sizeof MAGIC);
    (void)PutU32(out + 8, FORMAT_VERSION);
    uint8_t* p = PutHead(out + HEADER, c);
    if (c->curvePointCount > 0)
    {
        p = PutFloats(p, TAG_MOMENTARY, c->momentary, c->curvePointCount);
        p = PutFloats(p, TAG_SHORT_TERM, c->shortTerm, c->curvePointCount);
    }
    if (c->onsetCount > 0)
    {
        maudPutFieldFrame(p, TAG_ONSETS, c->onsetCount * 8u);
        uint8_t* q = p + MAUD_FIELD_FRAME;
        for (uint32_t i = 0; i < c->onsetCount; ++i)
        {
            q = PutU32(q, c->onsetFrames[i]);
            q = PutF32(q, c->onsetStrengths[i]);
        }
        p += maudFieldSize((uint64_t)c->onsetCount * 8u);
    }
    if (c->beatCount > 0)
    {
        maudPutFieldFrame(p, TAG_BEATS, c->beatCount * 4u);
        uint8_t* q = p + MAUD_FIELD_FRAME;
        for (uint32_t i = 0; i < c->beatCount; ++i)
        {
            q = PutU32(q, c->beats[i]);
        }
    }
    (void)PutU32(out + 12, maudCrc32(out + HEADER, size - HEADER));
}

struct maudSignalAnalysis
{
    maudAllocator allocator;
    maudSignalAnalysisInfo info;
    float* momentary;
    float* shortTerm;
    maudOnset* onsets;
    uint32_t* beats;
    size_t bytes;
};

// Checks a field's presence and length against its count: present with
// count * width bytes when count is above 0, absent otherwise.
MAUD_NODISCARD static bool FieldFits(const maudField* field, uint32_t count, uint32_t width)
{
    return count == 0 ? !field->present
                      : field->present && field->length == (uint64_t)count * width;
}

MAUD_NODISCARD static bool LevelValid(float x)
{
    return FiniteIn(x, SILENT, LOUDEST);
}

// Reads and checks the head and the fields' sizes; maud_success leaves
// the info filled.
static maudResult ReadHead(const maudField* fields, maudSignalAnalysisInfo* info)
{
    const maudField* head = &fields[0];
    if (!head->present || head->length != HEAD)
    {
        return maud_errorFormat;
    }
    const uint8_t* p = head->bytes;
    *info = (maudSignalAnalysisInfo){
        .sampleRate = GetU32(p),
        .channelCount = GetU32(p + 4),
        .frameCount = GetU32(p + 8),
        .curvePointCount = GetU32(p + 12),
        .onsetCount = GetU32(p + 16),
        .beatCount = GetU32(p + 20),
        .integratedLoudness = GetF32(p + 24),
        .loudnessRange = GetF32(p + 28),
        .samplePeak = GetF32(p + 32),
        .truePeak = GetF32(p + 36),
        .tempo = GetF32(p + 40),
        .tempoConfidence = GetF32(p + 44),
    };
    if (info->sampleRate < MIN_RATE || info->sampleRate > MAX_RATE || info->channelCount < 1 ||
        info->channelCount > MAUD_MAX_ANALYSIS_CHANNELS ||
        info->frameCount > MAUD_MAX_ANALYSIS_FRAMES)
    {
        return maud_errorFormat;
    }
    uint32_t hops = info->frameCount / maudAnalysisHop(info->sampleRate);
    bool counts =
        info->curvePointCount == maudAnalysisSegments(info->frameCount, info->sampleRate) &&
        info->onsetCount <= maudMaxOnsets(hops) && info->beatCount <= hops;
    bool values = LevelValid(info->integratedLoudness) &&
                  FiniteIn(info->loudnessRange, 0.0f, 400.0f) && LevelValid(info->samplePeak) &&
                  LevelValid(info->truePeak) &&
                  (info->tempo == 0.0f || FiniteIn(info->tempo, 30.0f, 300.0f)) &&
                  FiniteIn(info->tempoConfidence, 0.0f, 1.0f);
    bool sizes = FieldFits(&fields[1], info->curvePointCount, 4) &&
                 FieldFits(&fields[2], info->curvePointCount, 4) &&
                 FieldFits(&fields[3], info->onsetCount, 8) &&
                 FieldFits(&fields[4], info->beatCount, 4);
    return counts && values && sizes ? maud_success : maud_errorFormat;
}

// Checks the fields' values: curve points in range, onsets and beats
// rising strictly within the signal.
MAUD_NODISCARD static bool ValuesValid(const maudField* fields, const maudSignalAnalysisInfo* info)
{
    for (int c = 1; c <= 2; ++c)
    {
        for (uint32_t i = 0; i < info->curvePointCount; ++i)
        {
            if (!LevelValid(GetF32(fields[c].bytes + 4u * i)))
            {
                return false;
            }
        }
    }
    for (uint32_t i = 0; i < info->onsetCount; ++i)
    {
        uint32_t frame = GetU32(fields[3].bytes + 8u * i);
        float strength = GetF32(fields[3].bytes + 8u * i + 4u);
        if (frame >= info->frameCount ||
            (i > 0 && frame <= GetU32(fields[3].bytes + 8u * i - 8u)) ||
            !FiniteIn(strength, 0.0f, 3.0e38f))
        {
            return false;
        }
    }
    for (uint32_t i = 0; i < info->beatCount; ++i)
    {
        uint32_t frame = GetU32(fields[4].bytes + 4u * i);
        if (frame >= info->frameCount || (i > 0 && frame <= GetU32(fields[4].bytes + 4u * i - 4u)))
        {
            return false;
        }
    }
    return true;
}

static maudResult Check(const uint8_t* data, size_t count, maudField* fields,
                        maudSignalAnalysisInfo* info)
{
    if (count < HEADER || memcmp(data, MAGIC, sizeof MAGIC) != 0)
    {
        return maud_errorFormat;
    }
    if (GetU32(data + 8) != FORMAT_VERSION)
    {
        return maud_errorVersion;
    }
    if (GetU32(data + 12) != maudCrc32(data + HEADER, count - HEADER))
    {
        return maud_errorFormat;
    }
    static const uint32_t tags[5] = {TAG_HEAD, TAG_MOMENTARY, TAG_SHORT_TERM, TAG_ONSETS,
                                     TAG_BEATS};
    maudResult result = maudReadFields(data, count, HEADER, tags, 5, fields);
    if (result != maud_success)
    {
        return result;
    }
    result = ReadHead(fields, info);
    if (result != maud_success)
    {
        return result;
    }
    return ValuesValid(fields, info) ? maud_success : maud_errorFormat;
}

static MAUD_NOINLINE maudResult Load(const maudSignalAnalysisDef* def,
                                     maudSignalAnalysis** analysisOut)
{
    if (analysisOut != nullptr)
    {
        *analysisOut = nullptr;
    }
    if (def != nullptr && def->cookie == MAUD_SIGNAL_ANALYSIS_DEF_COOKIE &&
        def->version != MAUD_ABI_VERSION)
    {
        return maud_errorVersion;
    }
    if (def == nullptr || analysisOut == nullptr ||
        def->cookie != MAUD_SIGNAL_ANALYSIS_DEF_COOKIE || def->bytes == nullptr ||
        def->byteCount == 0 || !maudIsAllocatorValid(&def->allocator))
    {
        return maud_errorInvalid;
    }
    maudField fields[5];
    maudSignalAnalysisInfo info;
    maudResult result = Check(def->bytes, def->byteCount, fields, &info);
    if (result != maud_success)
    {
        return result;
    }
    uint32_t points = info.curvePointCount;
    maudLayout layout = {0};
    (void)maudLayoutAdd(&layout, 1, sizeof(maudSignalAnalysis), alignof(maudSignalAnalysis));
    size_t momentary = maudLayoutAdd(&layout, points, sizeof(float), alignof(float));
    size_t shortTerm = maudLayoutAdd(&layout, points, sizeof(float), alignof(float));
    size_t onsets = maudLayoutAdd(&layout, info.onsetCount, sizeof(maudOnset), alignof(maudOnset));
    size_t beats = maudLayoutAdd(&layout, info.beatCount, sizeof(uint32_t), alignof(uint32_t));
    unsigned char* memory =
        layout.overflow ? nullptr : maudAllocate(&def->allocator, layout.size, alignof(double));
    if (memory == nullptr)
    {
        return maud_errorCapacity;
    }
    maudLayoutPoison(&layout, memory);
    maudSignalAnalysis* analysis = (maudSignalAnalysis*)memory;
    *analysis = (maudSignalAnalysis){
        .allocator = def->allocator,
        .info = info,
        .momentary = (float*)(memory + momentary),
        .shortTerm = (float*)(memory + shortTerm),
        .onsets = (maudOnset*)(memory + onsets),
        .beats = (uint32_t*)(memory + beats),
        .bytes = layout.size,
    };
    for (uint32_t i = 0; i < points; ++i)
    {
        analysis->momentary[i] = GetF32(fields[1].bytes + 4u * i);
        analysis->shortTerm[i] = GetF32(fields[2].bytes + 4u * i);
    }
    for (uint32_t i = 0; i < info.onsetCount; ++i)
    {
        analysis->onsets[i].frame = GetU32(fields[3].bytes + 8u * i);
        analysis->onsets[i].strength = GetF32(fields[3].bytes + 8u * i + 4u);
    }
    for (uint32_t i = 0; i < info.beatCount; ++i)
    {
        analysis->beats[i] = GetU32(fields[4].bytes + 4u * i);
    }
    *analysisOut = analysis;
    return maud_success;
}

maudResult maudLoadSignalAnalysis(const maudSignalAnalysisDef* def,
                                  maudSignalAnalysis** analysisOut)
{
    uint64_t token = maudFloatEnvEnter();
    maudResult result = Load(def, analysisOut);
    maudFloatEnvLeave(token);
    return result;
}

void maudDestroySignalAnalysis(maudSignalAnalysis* analysis)
{
    if (analysis != nullptr)
    {
        maudAllocator allocator = analysis->allocator;
        maudRelease(&allocator, analysis, analysis->bytes, alignof(double));
    }
}

maudResult maudSignalAnalysis_GetInfo(const maudSignalAnalysis* analysis,
                                      maudSignalAnalysisInfo* infoOut)
{
    if (analysis == nullptr || infoOut == nullptr)
    {
        return maud_errorInvalid;
    }
    *infoOut = analysis->info;
    return maud_success;
}

// True when first + count lies within total and count is above 0.
MAUD_NODISCARD static bool SpanValid(uint32_t first, uint32_t count, uint32_t total)
{
    return count > 0 && first <= total && count <= total - first;
}

maudResult maudSignalAnalysis_GetLoudnessCurve(const maudSignalAnalysis* analysis,
                                               maudLoudnessCurve curve, uint32_t first,
                                               uint32_t count, float* pointsOut)
{
    if (analysis == nullptr || pointsOut == nullptr ||
        (curve != maud_loudnessMomentary && curve != maud_loudnessShortTerm) ||
        !SpanValid(first, count, analysis->info.curvePointCount))
    {
        return maud_errorInvalid;
    }
    const float* points =
        curve == maud_loudnessMomentary ? analysis->momentary : analysis->shortTerm;
    memcpy(pointsOut, points + first, (size_t)count * sizeof(float));
    return maud_success;
}

maudResult maudSignalAnalysis_GetOnsets(const maudSignalAnalysis* analysis, uint32_t first,
                                        uint32_t count, maudOnset* onsetsOut)
{
    if (analysis == nullptr || onsetsOut == nullptr ||
        !SpanValid(first, count, analysis->info.onsetCount))
    {
        return maud_errorInvalid;
    }
    memcpy(onsetsOut, analysis->onsets + first, (size_t)count * sizeof(maudOnset));
    return maud_success;
}

maudResult maudSignalAnalysis_GetBeats(const maudSignalAnalysis* analysis, uint32_t first,
                                       uint32_t count, uint32_t* framesOut)
{
    if (analysis == nullptr || framesOut == nullptr ||
        !SpanValid(first, count, analysis->info.beatCount))
    {
        return maud_errorInvalid;
    }
    memcpy(framesOut, analysis->beats + first, (size_t)count * sizeof(uint32_t));
    return maud_success;
}
