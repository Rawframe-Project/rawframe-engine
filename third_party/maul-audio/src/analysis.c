// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2011 Jan Kokemüller (libebur128)
//
// The signal analyzer and the analyses it saves (maul-audio/analysis.h).
// Feeding runs three measurements over each frame: the K-weighted energy
// of each 100 ms segment (BS.1770-4), the sample and true peaks, and,
// through a spectrum analyzer, the rise of the spectrum's levels every
// 10 ms. Saving turns them into the loudness, the onsets, the tempo and
// the beats.
//
// Every result is promised the same bits everywhere: the arithmetic is
// IEEE double or float in a fixed order, the transcendental functions
// are portable_math.h's, the spectrum analyzer's transform has portable
// tables, and the public calls that compute run in the library's
// floating-point environment. analysis_rhythm.c finds the rhythm and
// analysis_file.c writes and reads the bytes.
//
// Altered from libebur128's ebur128.c.
// Theirs: the K filter's design at any rate (KFilter), with its constants.
// Ours: everything else.
// Their license is in LICENSES/MIT-libebur128.txt.

#include "maul-audio/analysis.h"

#include "allocator.h"
#include "analysis_file.h"
#include "analysis_rhythm.h"
#include "fpenv.h"
#include "portable_math.h"

#include "maul-audio/spectrum.h"

#include <stdlib.h>
#include <string.h>

enum
{
    MIN_RATE = 8000,
    MAX_RATE = 384000,
    // The true peak's interpolator: taps per phase, and the most phases.
    TAPS = 16,
    MAX_FACTOR = 4,
    // The segments of a momentary and a short-term window.
    MOMENTARY = 4,
    SHORT_TERM = 30
};

static const double PI = 3.14159265358979323846;
static const double SILENT = -200.0;
static const double LOUDEST = 200.0;
// A spectrum level's floor: -100 dB.
static const double FLOOR_POWER = 1e-10;

typedef struct Biquad
{
    double b0, b1, b2, a1, a2;
} Biquad;

struct maudSignalAnalyzer
{
    maudAllocator allocator;
    maudSpectrumAnalyzer* spectrum;
    uint32_t rate;
    uint32_t channels;
    uint32_t maxFrames;
    double threshold;
    double lowestTempo;
    double highestTempo;
    uint32_t frames;
    // Loudness: each channel's weight, the K filter's two stages, and per
    // channel their last two inputs and outputs (direct form 1).
    double weight[MAUD_MAX_ANALYSIS_CHANNELS];
    Biquad shelf;
    Biquad highPass;
    double filter[MAUD_MAX_ANALYSIS_CHANNELS][8];
    // The segments complete, the frame count that completes the next, its
    // weighted energy so far, and each complete one's.
    uint32_t segments;
    uint32_t segmentEnd;
    double segmentSum;
    double* sums;
    uint32_t maxSegments;
    // Peaks: the interpolator's phases and taps, each channel's last
    // samples twice over (so the newest TAPS are always contiguous), and
    // the highest values.
    uint32_t factor;
    double taps[MAX_FACTOR][TAPS];
    double history[MAUD_MAX_ANALYSIS_CHANNELS][2 * TAPS];
    uint32_t historyAt;
    double samplePeak;
    double truePeak;
    // Onsets: the spectrum's hop, its bands, the frames to its next hop,
    // the rise at each hop, and each band's last level.
    uint32_t hop;
    uint32_t bands;
    uint32_t untilHop;
    uint32_t hops;
    uint32_t maxHops;
    float* flux;
    double level[MAUD_MAX_SPECTRUM_BANDS];
    // What saving works in: the curves, the novelty, the beat search's
    // scores and links, the sorted short-term levels, the onsets and the
    // beats found.
    float* momentary;
    float* shortTerm;
    float* sorted;
    double* novelty;
    double* score;
    int32_t* back;
    uint32_t* onsetFrames;
    float* onsetStrengths;
    uint32_t* beats;
    size_t bytes;
};

MAUD_NODISCARD static bool FiniteIn(float x, float low, float high)
{
    return x >= low && x <= high;
}

// floor(numerator / denominator) for a denominator above 0.
static int64_t FloorDivide(int64_t numerator, int64_t denominator)
{
    int64_t q = numerator / denominator;
    return (numerator % denominator != 0 && numerator < 0) ? q - 1 : q;
}

// The frame count at the end of 100 ms segment k, counting from the
// signal's start; negative for segments before it.
static int64_t SegmentEnd(int64_t k, uint32_t rate)
{
    return FloorDivide((k + 1) * (int64_t)rate, 10);
}

static uint32_t SizeOf(uint32_t rate)
{
    uint32_t size = 256;
    while (size * 2u <= rate / 16u)
    {
        size *= 2u;
    }
    return size;
}

static uint32_t FactorOf(uint32_t rate)
{
    return rate < 96000u ? 4u : rate < 192000u ? 2u : 1u;
}

// Quarter octaves from 62.5 Hz, up to 16 kHz or half the rate.
static uint32_t BandsOf(uint32_t rate, float* edges)
{
    double steps[4] = {1.0, maudPow(2.0, 0.25), maudPow(2.0, 0.5), maudPow(2.0, 0.75)};
    double half = 0.5 * (double)rate;
    double top = half < 16000.0 ? half : 16000.0;
    uint32_t count = 0;
    for (uint32_t b = 0; b <= MAUD_MAX_SPECTRUM_BANDS; ++b)
    {
        double edge = 62.5 * (double)(1u << (b / 4u)) * steps[b % 4u];
        if (edge > top)
        {
            break;
        }
        if (edges != nullptr)
        {
            edges[b] = (float)edge;
        }
        count = b;
    }
    return count;
}

static double Tan(double x)
{
    double sine;
    double cosine;
    maudSinCos(x, &sine, &cosine);
    return sine / cosine;
}

// The K filter of BS.1770-4 at rate: a high shelf of +4 dB above about
// 1.7 kHz, then a high pass at 38 Hz, from the analog prototypes whose
// bilinear transforms at 48 kHz are the recommendation's coefficients.
static void KFilter(uint32_t rate, Biquad* shelf, Biquad* highPass)
{
    double k = Tan(PI * 1681.974450955533 / rate);
    double q = 0.7071752369554196;
    double vh = maudPow10(3.999843853973347 / 20.0);
    double vb = maudPow(vh, 0.4996667741545416);
    double a0 = 1.0 + k / q + k * k;
    *shelf = (Biquad){
        .b0 = (vh + vb * k / q + k * k) / a0,
        .b1 = 2.0 * (k * k - vh) / a0,
        .b2 = (vh - vb * k / q + k * k) / a0,
        .a1 = 2.0 * (k * k - 1.0) / a0,
        .a2 = (1.0 - k / q + k * k) / a0,
    };
    k = Tan(PI * 38.13547087602444 / rate);
    q = 0.5003270373238773;
    a0 = 1.0 + k / q + k * k;
    *highPass = (Biquad){
        .b0 = 1.0,
        .b1 = -2.0,
        .b2 = 1.0,
        .a1 = 2.0 * (k * k - 1.0) / a0,
        .a2 = (1.0 - k / q + k * k) / a0,
    };
}

// Each channel's weight by its speaker's position (BS.1770-4, table 4).
static void Weights(maudChannelLayout layout, uint32_t channels, double* weights)
{
    for (uint32_t c = 0; c < channels; ++c)
    {
        maudSpeakerPosition at = maudGetLayoutSpeakerPosition(layout, c);
        double azimuth =
            at.azimuthDegrees < 0.0f ? -(double)at.azimuthDegrees : (double)at.azimuthDegrees;
        double elevation =
            at.elevationDegrees < 0.0f ? -(double)at.elevationDegrees : (double)at.elevationDegrees;
        bool side = elevation < 30.0 && azimuth >= 60.0 && azimuth <= 120.0;
        weights[c] = maudGetLayoutSpeaker(layout, c) == maud_speakerLowFrequency ? 0.0
                     : side                                                      ? 1.41
                                                                                 : 1.0;
    }
}

// The interpolator: a Hann-windowed sinc of factor * TAPS taps, split
// into factor phases, each scaled to pass 0 Hz at unit gain.
static void Interpolator(uint32_t factor, double taps[MAX_FACTOR][TAPS])
{
    uint32_t length = factor * TAPS;
    double middle = (double)(length - 1) / 2.0;
    for (uint32_t p = 0; p < factor; ++p)
    {
        double sum = 0.0;
        for (uint32_t k = 0; k < TAPS; ++k)
        {
            uint32_t n = k * factor + p;
            double t = ((double)n - middle) / factor;
            double sine;
            double cosine;
            maudSinCos(PI * t, &sine, &cosine);
            double sinc = t == 0.0 ? 1.0 : sine / (PI * t);
            maudSinCos(2.0 * PI * ((double)n + 0.5) / length, &sine, &cosine);
            taps[p][k] = sinc * (0.5 - 0.5 * cosine);
            sum += taps[p][k];
        }
        for (uint32_t k = 0; k < TAPS; ++k)
        {
            taps[p][k] /= sum;
        }
    }
}

MAUD_NODISCARD static bool DefValid(const maudSignalAnalyzerDef* def)
{
    uint32_t channels = maudGetLayoutChannelCount(def->layout);
    return def->sampleRate >= MIN_RATE && def->sampleRate <= MAX_RATE && channels > 0 &&
           channels <= MAUD_MAX_ANALYSIS_CHANNELS && def->maxFrames >= 1 &&
           def->maxFrames <= MAUD_MAX_ANALYSIS_FRAMES &&
           FiniteIn(def->onsetThreshold, 0.0f, 100.0f) &&
           FiniteIn(def->lowestTempo, 30.0f, 300.0f) &&
           FiniteIn(def->highestTempo, 30.0f, 300.0f) && def->lowestTempo < def->highestTempo &&
           maudIsAllocatorValid(&def->allocator);
}

typedef struct Layout
{
    maudLayout layout;
    size_t sums, flux, momentary, shortTerm, sorted, novelty, score, back;
    size_t onsetFrames, onsetStrengths, beats;
} Layout;

static Layout LayoutOf(uint32_t segments, uint32_t hops, uint32_t onsets)
{
    Layout l = {0};
    (void)maudLayoutAdd(&l.layout, 1, sizeof(struct maudSignalAnalyzer),
                        alignof(struct maudSignalAnalyzer));
    l.sums = maudLayoutAdd(&l.layout, segments, sizeof(double), alignof(double));
    l.novelty = maudLayoutAdd(&l.layout, hops, sizeof(double), alignof(double));
    l.score = maudLayoutAdd(&l.layout, hops, sizeof(double), alignof(double));
    l.flux = maudLayoutAdd(&l.layout, hops, sizeof(float), alignof(float));
    l.momentary = maudLayoutAdd(&l.layout, segments, sizeof(float), alignof(float));
    l.shortTerm = maudLayoutAdd(&l.layout, segments, sizeof(float), alignof(float));
    l.sorted = maudLayoutAdd(&l.layout, segments, sizeof(float), alignof(float));
    l.back = maudLayoutAdd(&l.layout, hops, sizeof(int32_t), alignof(int32_t));
    l.onsetFrames = maudLayoutAdd(&l.layout, onsets, sizeof(uint32_t), alignof(uint32_t));
    l.onsetStrengths = maudLayoutAdd(&l.layout, onsets, sizeof(float), alignof(float));
    l.beats = maudLayoutAdd(&l.layout, hops, sizeof(uint32_t), alignof(uint32_t));
    return l;
}

static void Clear(maudSignalAnalyzer* a)
{
    a->frames = 0;
    memset(a->filter, 0, sizeof a->filter);
    a->segments = 0;
    a->segmentEnd = (uint32_t)SegmentEnd(0, a->rate);
    a->segmentSum = 0.0;
    memset(a->history, 0, sizeof a->history);
    a->historyAt = 0;
    a->samplePeak = 0.0;
    a->truePeak = 0.0;
    a->untilHop = a->hop;
    a->hops = 0;
    for (uint32_t b = 0; b < a->bands; ++b)
    {
        a->level[b] = -100.0;
    }
    (void)maudSpectrumAnalyzer_Reset(a->spectrum);
}

static MAUD_NOINLINE maudResult CreateAnalyzer(const maudSignalAnalyzerDef* def,
                                               maudSignalAnalyzer** analyzerOut)
{
    if (analyzerOut != nullptr)
    {
        *analyzerOut = nullptr;
    }
    if (def != nullptr && def->cookie == MAUD_SIGNAL_ANALYZER_DEF_COOKIE &&
        def->version != MAUD_ABI_VERSION)
    {
        return maud_errorVersion;
    }
    if (def == nullptr || analyzerOut == nullptr ||
        def->cookie != MAUD_SIGNAL_ANALYZER_DEF_COOKIE || !DefValid(def))
    {
        return maud_errorInvalid;
    }
    uint32_t rate = def->sampleRate;
    uint32_t hop = maudAnalysisHop(rate);
    uint32_t segments = maudAnalysisSegments(def->maxFrames, rate) + 1u;
    uint32_t hops = def->maxFrames / hop + 1u;
    uint32_t onsets = maudMaxOnsets(hops);
    maudSpectrumAnalyzerDef spectrumDef = maudDefaultSpectrumAnalyzerDef();
    spectrumDef.sampleRate = rate;
    spectrumDef.layout = def->layout;
    spectrumDef.fftSize = SizeOf(rate);
    spectrumDef.hop = hop;
    spectrumDef.bandCount = BandsOf(rate, spectrumDef.bandEdges);
    spectrumDef.attack = 0.0f;
    spectrumDef.release = 0.0f;
    spectrumDef.allocator = def->allocator;
    Layout l = LayoutOf(segments, hops, onsets);
    unsigned char* memory =
        l.layout.overflow ? nullptr : maudAllocate(&def->allocator, l.layout.size, alignof(double));
    if (memory == nullptr)
    {
        return maud_errorCapacity;
    }
    maudSpectrumAnalyzer* spectrum = nullptr;
    if (maudCreateSpectrumAnalyzer(&spectrumDef, &spectrum) != maud_success)
    {
        maudRelease(&def->allocator, memory, l.layout.size, alignof(double));
        return maud_errorCapacity;
    }
    maudLayoutPoison(&l.layout, memory);
    maudSignalAnalyzer* a = (maudSignalAnalyzer*)memory;
    *a = (maudSignalAnalyzer){
        .allocator = def->allocator,
        .spectrum = spectrum,
        .rate = rate,
        .channels = maudGetLayoutChannelCount(def->layout),
        .maxFrames = def->maxFrames,
        .threshold = (double)def->onsetThreshold,
        .lowestTempo = (double)def->lowestTempo,
        .highestTempo = (double)def->highestTempo,
        .maxSegments = segments,
        .factor = FactorOf(rate),
        .hop = hop,
        .bands = spectrumDef.bandCount,
        .maxHops = hops,
        .bytes = l.layout.size,
    };
    a->sums = (double*)(memory + l.sums);
    a->flux = (float*)(memory + l.flux);
    a->momentary = (float*)(memory + l.momentary);
    a->shortTerm = (float*)(memory + l.shortTerm);
    a->sorted = (float*)(memory + l.sorted);
    a->novelty = (double*)(memory + l.novelty);
    a->score = (double*)(memory + l.score);
    a->back = (int32_t*)(memory + l.back);
    a->onsetFrames = (uint32_t*)(memory + l.onsetFrames);
    a->onsetStrengths = (float*)(memory + l.onsetStrengths);
    a->beats = (uint32_t*)(memory + l.beats);
    Weights(def->layout, a->channels, a->weight);
    KFilter(rate, &a->shelf, &a->highPass);
    Interpolator(a->factor, a->taps);
    Clear(a);
    *analyzerOut = a;
    return maud_success;
}

maudResult maudCreateSignalAnalyzer(const maudSignalAnalyzerDef* def,
                                    maudSignalAnalyzer** analyzerOut)
{
    uint64_t token = maudFloatEnvEnter();
    maudResult result = CreateAnalyzer(def, analyzerOut);
    maudFloatEnvLeave(token);
    return result;
}

void maudDestroySignalAnalyzer(maudSignalAnalyzer* analyzer)
{
    if (analyzer != nullptr)
    {
        maudDestroySpectrumAnalyzer(analyzer->spectrum);
        maudAllocator allocator = analyzer->allocator;
        maudRelease(&allocator, analyzer, analyzer->bytes, alignof(double));
    }
}

static double Absolute(double x)
{
    return x < 0.0 ? -x : x;
}

// The highest interpolated value among the newest samples in history,
// whose newest sits at at + TAPS.
static double Interpolated(const maudSignalAnalyzer* a, const double* history)
{
    double peak = 0.0;
    for (uint32_t p = 0; p < a->factor; ++p)
    {
        double y = 0.0;
        for (uint32_t k = 0; k < TAPS; ++k)
        {
            y += a->taps[p][k] * history[TAPS - k];
        }
        y = Absolute(y);
        peak = y > peak ? y : peak;
    }
    return peak;
}

static double Filtered(const Biquad* f, double* s, double x)
{
    double y = f->b0 * x + f->b1 * s[0] + f->b2 * s[1] - f->a1 * s[2] - f->a2 * s[3];
    s[1] = s[0];
    s[0] = x;
    s[3] = s[2];
    s[2] = y;
    return y;
}

// One frame through the K filter and the peaks.
static void Measure(maudSignalAnalyzer* a, const float* frame)
{
    double energy = 0.0;
    a->historyAt = (a->historyAt + 1u) % TAPS;
    for (uint32_t c = 0; c < a->channels; ++c)
    {
        double x = (double)frame[c];
        double magnitude = Absolute(x);
        a->samplePeak = magnitude > a->samplePeak ? magnitude : a->samplePeak;
        double y = Filtered(&a->highPass, a->filter[c] + 4, Filtered(&a->shelf, a->filter[c], x));
        energy += a->weight[c] * (y * y);
        if (a->factor > 1u)
        {
            double* history = a->history[c];
            history[a->historyAt] = x;
            history[a->historyAt + TAPS] = x;
            double peak = Interpolated(a, history + a->historyAt);
            a->truePeak = peak > a->truePeak ? peak : a->truePeak;
        }
    }
    a->segmentSum += energy;
    a->frames += 1u;
    if (a->frames == a->segmentEnd)
    {
        a->sums[a->segments] = a->segmentSum;
        a->segmentSum = 0.0;
        a->segments += 1u;
        a->segmentEnd = (uint32_t)SegmentEnd(a->segments, a->rate);
    }
}

// The spectrum's rise at the hop it just completed: each band's level in
// dB, the rises added.
static void Rise(maudSignalAnalyzer* a)
{
    float power[MAUD_MAX_SPECTRUM_BANDS];
    (void)maudSpectrumAnalyzer_GetBands(a->spectrum, power, nullptr, a->bands);
    double rise = 0.0;
    for (uint32_t b = 0; b < a->bands; ++b)
    {
        double level = 10.0 * maudLog10((double)power[b] + FLOOR_POWER);
        double step = level - a->level[b];
        rise += step > 0.0 ? step : 0.0;
        a->level[b] = level;
    }
    a->flux[a->hops] = (float)rise;
    a->hops += 1u;
}

static MAUD_NOINLINE maudResult Feed(maudSignalAnalyzer* a, const float* frames,
                                     uint32_t frameCount)
{
    if (a == nullptr || (frames == nullptr && frameCount > 0))
    {
        return maud_errorInvalid;
    }
    if (frameCount > a->maxFrames - a->frames)
    {
        return maud_errorCapacity;
    }
    for (uint32_t i = 0; i < frameCount; ++i)
    {
        Measure(a, frames + (size_t)i * a->channels);
    }
    for (uint32_t done = 0; done < frameCount;)
    {
        uint32_t run = frameCount - done < a->untilHop ? frameCount - done : a->untilHop;
        uint32_t hops = 0;
        (void)maudSpectrumAnalyzer_Analyze(a->spectrum, frames + (size_t)done * a->channels, run,
                                           &hops);
        done += run;
        a->untilHop -= run;
        if (a->untilHop == 0)
        {
            Rise(a);
            a->untilHop = a->hop;
        }
    }
    return maud_success;
}

maudResult maudSignalAnalyzer_Feed(maudSignalAnalyzer* analyzer, const float* frames,
                                   uint32_t frameCount)
{
    uint64_t token = maudFloatEnvEnter();
    maudResult result = Feed(analyzer, frames, frameCount);
    maudFloatEnvLeave(token);
    return result;
}

maudResult maudSignalAnalyzer_Reset(maudSignalAnalyzer* analyzer)
{
    if (analyzer == nullptr)
    {
        return maud_errorInvalid;
    }
    Clear(analyzer);
    return maud_success;
}

// A loudness in LUFS from a mean square, held to the stored range.
static double Loudness(double meanSquare)
{
    if (!(meanSquare > 0.0))
    {
        return SILENT;
    }
    double l = -0.691 + 10.0 * maudLog10(meanSquare);
    return l < SILENT ? SILENT : l > LOUDEST ? LOUDEST : l;
}

// A peak in dB, held to the stored range.
static double PeakLevel(double peak)
{
    if (!(peak > 0.0))
    {
        return SILENT;
    }
    double l = 20.0 * maudLog10(peak);
    return l < SILENT ? SILENT : l > LOUDEST ? LOUDEST : l;
}

// The mean square of the window of span segments ending with segment
// i, the time before the signal's start silent.
static double WindowMeanSquare(const maudSignalAnalyzer* a, uint32_t i, uint32_t span)
{
    double sum = 0.0;
    for (uint32_t j = i + 1u > span ? i + 1u - span : 0u; j <= i; ++j)
    {
        sum += a->sums[j];
    }
    int64_t frames = SegmentEnd(i, a->rate) - SegmentEnd((int64_t)i - span, a->rate);
    return sum / (double)frames;
}

// The loudness curves, and the integrated loudness gated over the
// momentary windows wholly inside the signal.
static double Curves(maudSignalAnalyzer* a)
{
    double sum = 0.0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < a->segments; ++i)
    {
        double z = WindowMeanSquare(a, i, MOMENTARY);
        a->momentary[i] = (float)Loudness(z);
        a->shortTerm[i] = (float)Loudness(WindowMeanSquare(a, i, SHORT_TERM));
        if (i + 1u >= MOMENTARY && Loudness(z) > -70.0)
        {
            sum += z;
            count += 1u;
        }
    }
    if (count == 0)
    {
        return SILENT;
    }
    double gate = Loudness(sum / count) - 10.0;
    double gated = 0.0;
    uint32_t kept = 0;
    for (uint32_t i = MOMENTARY - 1u; i < a->segments; ++i)
    {
        double z = WindowMeanSquare(a, i, MOMENTARY);
        double l = Loudness(z);
        if (l > -70.0 && l > gate)
        {
            gated += z;
            kept += 1u;
        }
    }
    return kept == 0 ? SILENT : Loudness(gated / kept);
}

static int CompareFloats(const void* left, const void* right)
{
    float l = *(const float*)left;
    float r = *(const float*)right;
    return (l > r) - (l < r);
}

// The loudness range (EBU Tech 3342): the short-term windows wholly
// inside the signal, gated at -70 LUFS and 20 LU under their mean, from
// the tenth to the ninety-fifth percentile.
static double Range(maudSignalAnalyzer* a)
{
    double sum = 0.0;
    uint32_t count = 0;
    for (uint32_t i = SHORT_TERM - 1u; i < a->segments; ++i)
    {
        double z = WindowMeanSquare(a, i, SHORT_TERM);
        if (Loudness(z) > -70.0)
        {
            sum += z;
            count += 1u;
        }
    }
    if (count == 0)
    {
        return 0.0;
    }
    double gate = Loudness(sum / count) - 20.0;
    uint32_t kept = 0;
    for (uint32_t i = SHORT_TERM - 1u; i < a->segments; ++i)
    {
        double l = (double)a->shortTerm[i];
        if (l > -70.0 && l > gate)
        {
            a->sorted[kept++] = a->shortTerm[i];
        }
    }
    if (kept == 0)
    {
        return 0.0;
    }
    qsort(a->sorted, kept, sizeof(float), CompareFloats);
    uint32_t low = (uint32_t)(0.10 * (double)(kept - 1u) + 0.5);
    uint32_t high = (uint32_t)(0.95 * (double)(kept - 1u) + 0.5);
    return (double)a->sorted[high] - (double)a->sorted[low];
}

// The true peak with the interpolator run on past the last frame, into
// silence.
static double TruePeak(const maudSignalAnalyzer* a)
{
    double peak = a->truePeak > a->samplePeak ? a->truePeak : a->samplePeak;
    if (a->factor == 1u)
    {
        return peak;
    }
    for (uint32_t c = 0; c < a->channels; ++c)
    {
        double history[2 * TAPS];
        memcpy(history, a->history[c], sizeof history);
        uint32_t at = a->historyAt;
        for (uint32_t i = 0; i < TAPS; ++i)
        {
            at = (at + 1u) % TAPS;
            history[at] = 0.0;
            history[at + TAPS] = 0.0;
            double y = Interpolated(a, history + at);
            peak = y > peak ? y : peak;
        }
    }
    return peak;
}

static MAUD_NOINLINE maudResult Save(maudSignalAnalyzer* a, void* bytes, size_t capacity,
                                     size_t* sizeOut)
{
    if (a == nullptr || sizeOut == nullptr)
    {
        return maud_errorInvalid;
    }
    double integrated = Curves(a);
    double range = Range(a);
    maudRhythm rhythm = {
        .flux = a->flux,
        .hops = a->hops,
        .hop = a->hop,
        .rate = a->rate,
        .threshold = a->threshold,
        .lowestTempo = a->lowestTempo,
        .highestTempo = a->highestTempo,
        .novelty = a->novelty,
        .score = a->score,
        .back = a->back,
        .onsetFrames = a->onsetFrames,
        .onsetStrengths = a->onsetStrengths,
        .beats = a->beats,
    };
    maudFindRhythm(&rhythm);
    maudAnalysisContent content = {
        .sampleRate = a->rate,
        .channelCount = a->channels,
        .frameCount = a->frames,
        .curvePointCount = a->segments,
        .momentary = a->momentary,
        .shortTerm = a->shortTerm,
        .integratedLoudness = (float)integrated,
        .loudnessRange = (float)range,
        .samplePeak = (float)PeakLevel(a->samplePeak),
        .truePeak = (float)PeakLevel(TruePeak(a)),
        .tempo = (float)rhythm.tempo,
        .tempoConfidence = (float)rhythm.confidence,
        .onsetCount = rhythm.onsetCount,
        .onsetFrames = a->onsetFrames,
        .onsetStrengths = a->onsetStrengths,
        .beatCount = rhythm.beatCount,
        .beats = a->beats,
    };
    uint64_t size = maudAnalysisFileSize(&content);
    *sizeOut = (size_t)size;
    if (bytes == nullptr || capacity < size)
    {
        return maud_errorCapacity;
    }
    maudWriteAnalysisFile(&content, bytes, (size_t)size);
    return maud_success;
}

maudResult maudSignalAnalyzer_Save(maudSignalAnalyzer* analyzer, void* bytes, size_t capacity,
                                   size_t* sizeOut)
{
    uint64_t token = maudFloatEnvEnter();
    maudResult result = Save(analyzer, bytes, capacity, sizeOut);
    maudFloatEnvLeave(token);
    return result;
}
