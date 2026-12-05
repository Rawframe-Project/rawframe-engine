// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The spectrum analyzer (maul-audio/spectrum.h). Each channel's last
// fftSize frames wait in a ring; every hop they go under a periodic Hann
// window through the real FFT, and their powers add over the channels.
// Each frequency's power is scaled by 2 / (N sum w^2) (1 / (N sum w^2) at
// 0 Hz and at half the rate, which have no mirror), so that the powers of
// a sine's frequencies add to its mean square, a^2 / 2, whatever the
// window spreads it over. A band sums its frequencies, each weighted by
// the share of the frequency's width inside the band's edges: frequency k
// covers k +- 1/2 of the resolution, clipped to 0 and half the rate, so
// bands that tile the spectrum share every frequency out whole.

#include "maul-audio/spectrum.h"

#include "allocator.h"
#include "flush.h"
#include "portable_math.h"
#include "real_fft.h"

#include <float.h>
#include <math.h>
#include <string.h>

enum
{
    MIN_RATE = 8000,
    MAX_RATE = 384000,
    MIN_SIZE = 64
};

static const float MAX_TIME = 10.0f;
static const double PI = 3.14159265358979323846;
static const float SILENT_DB = -200.0f;

struct maudSpectrumAnalyzer
{
    maudAllocator allocator;
    maudRealFft fft;
    uint32_t channels;
    uint32_t size;
    uint32_t hop;
    uint32_t bins;
    uint32_t bands;
    // Where the next frame goes in each channel's ring, and the frames
    // left before the next hop.
    uint32_t position;
    uint32_t untilHop;
    // Each hop's share of the old power kept, rising and falling.
    double keepRising;
    double keepFalling;
    // The scale of a frequency with a mirror; half of it at 0 Hz and at
    // half the rate.
    double scale;
    // The window; each channel's ring; the windowed frame and the
    // transform's scratch; its bins.
    float* window;
    float* history;
    float* frame;
    float* spectrum;
    // The channels' summed powers, then each frequency's scaled power.
    double* sum;
    float* binPower;
    // Per band: its first and last frequencies, their weights, and its
    // smoothed power.
    uint32_t* first;
    uint32_t* last;
    double* firstWeight;
    double* lastWeight;
    double* bandPower;
    size_t bytes;
};

MAUD_NODISCARD static bool IsPowerOfTwo(uint32_t n)
{
    return n != 0 && (n & (n - 1)) == 0;
}

MAUD_NODISCARD static bool TimeValid(float seconds)
{
    return isfinite(seconds) && seconds >= 0.0f && seconds <= MAX_TIME;
}

MAUD_NODISCARD static bool EdgesValid(const float* edges, uint32_t count, float top)
{
    if (!isfinite(edges[0]) || edges[0] < 0.0f)
    {
        return false;
    }
    for (uint32_t b = 1; b <= count; ++b)
    {
        if (!isfinite(edges[b]) || edges[b] <= edges[b - 1])
        {
            return false;
        }
    }
    return edges[count] <= top;
}

MAUD_NODISCARD static bool DefValid(const maudSpectrumAnalyzerDef* def)
{
    return def->cookie == MAUD_SPECTRUM_ANALYZER_DEF_COOKIE && def->sampleRate >= MIN_RATE &&
           def->sampleRate <= MAX_RATE && maudGetLayoutChannelCount(def->layout) > 0 &&
           IsPowerOfTwo(def->fftSize) && def->fftSize >= MIN_SIZE &&
           def->fftSize <= MAUD_MAX_SPECTRUM_SIZE && def->hop >= 1 && def->hop <= def->fftSize &&
           def->bandCount >= 1 && def->bandCount <= MAUD_MAX_SPECTRUM_BANDS &&
           EdgesValid(def->bandEdges, def->bandCount, (float)def->sampleRate / 2.0f) &&
           TimeValid(def->attack) && TimeValid(def->release) &&
           maudIsAllocatorValid(&def->allocator);
}

maudResult maudGetSpectrumBandEdges(maudBandSpacing spacing, uint32_t count, float low, float high,
                                    float* edgesOut)
{
    bool logarithmic = spacing == maud_bandSpacingLogarithmic;
    if (edgesOut == nullptr || (spacing != maud_bandSpacingLinear && !logarithmic) || count < 1 ||
        count > MAUD_MAX_SPECTRUM_BANDS || !isfinite(low) || !isfinite(high) || low < 0.0f ||
        high <= low || (logarithmic && low <= 0.0f))
    {
        return maud_errorInvalid;
    }
    float edges[MAUD_MAX_SPECTRUM_BANDS + 1];
    for (uint32_t b = 0; b <= count; ++b)
    {
        double t = (double)b / count;
        double from = (double)low;
        double to = (double)high;
        double edge = logarithmic ? from * maudPow(to / from, t) : from + (to - from) * t;
        edges[b] = (float)edge;
    }
    edges[0] = low;
    edges[count] = high;
    // Rounding to float may join two edges too close for it.
    if (!EdgesValid(edges, count, high))
    {
        return maud_errorInvalid;
    }
    memcpy(edgesOut, edges, ((size_t)count + 1) * sizeof(float));
    return maud_success;
}

// Where each part of the object's one allocation starts, each array a
// part of its own, so that under AddressSanitizer a read past one lands
// in a poisoned gap.
typedef struct Layout
{
    maudLayout layout;
    size_t fft;
    size_t window, history, frame, spectrum, binPower;
    size_t sum, firstWeight, lastWeight, bandPower;
    size_t first, last;
} Layout;

static Layout LayoutOf(uint32_t channels, uint32_t size, uint32_t bands)
{
    size_t bins = size / 2 + 1;
    Layout l = {0};
    (void)maudLayoutAdd(&l.layout, 1, sizeof(struct maudSpectrumAnalyzer),
                        alignof(struct maudSpectrumAnalyzer));
    l.fft = maudLayoutAdd(&l.layout, maudRealFftBytes(size), 1, alignof(double));
    l.window = maudLayoutAdd(&l.layout, size, sizeof(float), alignof(float));
    l.history = maudLayoutAdd(&l.layout, (size_t)channels * size, sizeof(float), alignof(float));
    l.frame = maudLayoutAdd(&l.layout, size + maudRealFftScratchFloats(size), sizeof(float),
                            alignof(float));
    l.spectrum = maudLayoutAdd(&l.layout, 2 * bins, sizeof(float), alignof(float));
    l.binPower = maudLayoutAdd(&l.layout, bins, sizeof(float), alignof(float));
    l.sum = maudLayoutAdd(&l.layout, bins, sizeof(double), alignof(double));
    l.firstWeight = maudLayoutAdd(&l.layout, bands, sizeof(double), alignof(double));
    l.lastWeight = maudLayoutAdd(&l.layout, bands, sizeof(double), alignof(double));
    l.bandPower = maudLayoutAdd(&l.layout, bands, sizeof(double), alignof(double));
    l.first = maudLayoutAdd(&l.layout, bands, sizeof(uint32_t), alignof(uint32_t));
    l.last = maudLayoutAdd(&l.layout, bands, sizeof(uint32_t), alignof(uint32_t));
    return l;
}

static void Place(maudSpectrumAnalyzer* s, unsigned char* memory, const Layout* l)
{
    maudInitRealFft(&s->fft, s->size, memory + l->fft);
    s->window = (float*)(memory + l->window);
    s->history = (float*)(memory + l->history);
    s->frame = (float*)(memory + l->frame);
    s->spectrum = (float*)(memory + l->spectrum);
    s->binPower = (float*)(memory + l->binPower);
    s->sum = (double*)(memory + l->sum);
    s->firstWeight = (double*)(memory + l->firstWeight);
    s->lastWeight = (double*)(memory + l->lastWeight);
    s->bandPower = (double*)(memory + l->bandPower);
    s->first = (uint32_t*)(memory + l->first);
    s->last = (uint32_t*)(memory + l->last);
}

// The share of frequency k's width, k +- 1/2 of the resolution clipped to
// 0 and half the rate, that lies between low and high hertz.
static double Share(uint32_t k, uint32_t bins, double resolution, double low, double high)
{
    double from = fmax(((double)k - 0.5) * resolution, 0.0);
    double to = fmin(((double)k + 0.5) * resolution, (double)(bins - 1) * resolution);
    double inside = fmin(to, high) - fmax(from, low);
    return inside > 0.0 ? inside / (to - from) : 0.0;
}

// The frequency whose width holds hertz, clipped to the last.
static uint32_t BinOf(double hertz, double resolution, uint32_t bins)
{
    double k = floor(hertz / resolution + 0.5);
    return k >= (double)(bins - 1) ? bins - 1 : (uint32_t)k;
}

static void MapBands(maudSpectrumAnalyzer* s, const float* edges, double resolution)
{
    for (uint32_t b = 0; b < s->bands; ++b)
    {
        double low = (double)edges[b];
        double high = (double)edges[b + 1];
        uint32_t first = BinOf(low, resolution, s->bins);
        uint32_t last = BinOf(high, resolution, s->bins);
        s->first[b] = first;
        s->last[b] = last;
        s->firstWeight[b] = Share(first, s->bins, resolution, low, high);
        s->lastWeight[b] = Share(last, s->bins, resolution, low, high);
    }
}

static double Keep(float seconds, uint32_t hop, uint32_t rate)
{
    return seconds > 0.0f ? maudExp(-(double)hop / rate / (double)seconds) : 0.0;
}

static void Clear(maudSpectrumAnalyzer* s)
{
    s->position = 0;
    s->untilHop = s->hop;
    memset(s->history, 0, (size_t)s->channels * s->size * sizeof(float));
    memset(s->binPower, 0, s->bins * sizeof(float));
    memset(s->bandPower, 0, s->bands * sizeof(double));
}

maudResult maudCreateSpectrumAnalyzer(const maudSpectrumAnalyzerDef* def,
                                      maudSpectrumAnalyzer** analyzerOut)
{
    if (analyzerOut != nullptr)
    {
        *analyzerOut = nullptr;
    }
    if (def != nullptr && def->cookie == MAUD_SPECTRUM_ANALYZER_DEF_COOKIE &&
        def->version != MAUD_ABI_VERSION)
    {
        return maud_errorVersion;
    }
    if (def == nullptr || analyzerOut == nullptr || !DefValid(def))
    {
        return maud_errorInvalid;
    }
    uint32_t channels = maudGetLayoutChannelCount(def->layout);
    Layout l = LayoutOf(channels, def->fftSize, def->bandCount);
    unsigned char* memory =
        l.layout.overflow ? nullptr : maudAllocate(&def->allocator, l.layout.size, alignof(double));
    if (memory == nullptr)
    {
        return maud_errorCapacity;
    }
    maudLayoutPoison(&l.layout, memory);
    maudSpectrumAnalyzer* s = (maudSpectrumAnalyzer*)memory;
    *s = (maudSpectrumAnalyzer){
        .allocator = def->allocator,
        .channels = channels,
        .size = def->fftSize,
        .hop = def->hop,
        .bins = def->fftSize / 2 + 1,
        .bands = def->bandCount,
        .keepRising = Keep(def->attack, def->hop, def->sampleRate),
        .keepFalling = Keep(def->release, def->hop, def->sampleRate),
        .bytes = l.layout.size,
    };
    Place(s, memory, &l);
    double squares = 0.0;
    for (uint32_t n = 0; n < s->size; ++n)
    {
        double sine;
        double cosine;
        maudSinCos(2.0 * PI * n / s->size, &sine, &cosine);
        double w = 0.5 - 0.5 * cosine;
        s->window[n] = (float)w;
        squares += (double)s->window[n] * (double)s->window[n];
    }
    s->scale = 2.0 / ((double)s->size * squares);
    MapBands(s, def->bandEdges, (double)def->sampleRate / s->size);
    Clear(s);
    *analyzerOut = s;
    return maud_success;
}

void maudDestroySpectrumAnalyzer(maudSpectrumAnalyzer* analyzer)
{
    if (analyzer != nullptr)
    {
        maudAllocator allocator = analyzer->allocator;
        maudRelease(&allocator, analyzer, analyzer->bytes, alignof(double));
    }
}

// A power held to the float range.
static float Held(double power)
{
    return power < (double)FLT_MAX ? (float)power : FLT_MAX;
}

// One hop: each channel's ring, oldest first, under the window and
// through the transform; the powers summed, scaled, banded and smoothed.
static void Analyze(maudSpectrumAnalyzer* s)
{
    uint32_t n = s->size;
    uint32_t older = n - s->position;
    memset(s->sum, 0, s->bins * sizeof(double));
    for (uint32_t c = 0; c < s->channels; ++c)
    {
        const float* ring = s->history + (size_t)c * n;
        for (uint32_t i = 0; i < older; ++i)
        {
            s->frame[i] = ring[s->position + i] * s->window[i];
        }
        for (uint32_t i = older; i < n; ++i)
        {
            s->frame[i] = ring[i - older] * s->window[i];
        }
        maudForwardRealFft(&s->fft, s->frame, s->spectrum, s->frame + n);
        for (uint32_t k = 0; k < s->bins; ++k)
        {
            double re = (double)s->spectrum[2 * k];
            double im = (double)s->spectrum[2 * k + 1];
            s->sum[k] += re * re + im * im;
        }
    }
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        double scale = k == 0 || k == s->bins - 1 ? s->scale / 2.0 : s->scale;
        s->sum[k] *= scale;
        s->binPower[k] = Held(s->sum[k]);
    }
    for (uint32_t b = 0; b < s->bands; ++b)
    {
        uint32_t first = s->first[b];
        uint32_t last = s->last[b];
        double power = s->firstWeight[b] * s->sum[first];
        if (last > first)
        {
            for (uint32_t k = first + 1; k < last; ++k)
            {
                power += s->sum[k];
            }
            power += s->lastWeight[b] * s->sum[last];
        }
        double old = s->bandPower[b];
        double keep = power > old ? s->keepRising : s->keepFalling;
        s->bandPower[b] = maudFlushDouble(keep * old + (1.0 - keep) * power);
    }
}

maudResult maudSpectrumAnalyzer_Analyze(maudSpectrumAnalyzer* analyzer, const float* frames,
                                        uint32_t frameCount, uint32_t* hopsOut)
{
    if (hopsOut != nullptr)
    {
        *hopsOut = 0;
    }
    if (analyzer == nullptr || (frames == nullptr && frameCount > 0))
    {
        return maud_errorInvalid;
    }
    maudSpectrumAnalyzer* s = analyzer;
    uint32_t channels = s->channels;
    uint32_t hops = 0;
    // A run at a time, up to the next hop or the ring's end.
    for (uint32_t done = 0; done < frameCount;)
    {
        uint32_t run = frameCount - done;
        run = run < s->untilHop ? run : s->untilHop;
        run = run < s->size - s->position ? run : s->size - s->position;
        const float* block = frames + (size_t)done * channels;
        for (uint32_t c = 0; c < channels; ++c)
        {
            float* ring = s->history + (size_t)c * s->size + s->position;
            for (uint32_t i = 0; i < run; ++i)
            {
                ring[i] = block[(size_t)i * channels + c];
            }
        }
        done += run;
        s->position = (s->position + run) % s->size;
        s->untilHop -= run;
        if (s->untilHop == 0)
        {
            Analyze(s);
            s->untilHop = s->hop;
            hops += 1;
        }
    }
    if (hopsOut != nullptr)
    {
        *hopsOut = hops;
    }
    return maud_success;
}

maudResult maudSpectrumAnalyzer_GetBands(const maudSpectrumAnalyzer* analyzer, float* powersOut,
                                         float* decibelsOut, uint32_t count)
{
    if (analyzer == nullptr || count < 1 || count > analyzer->bands)
    {
        return maud_errorInvalid;
    }
    for (uint32_t b = 0; b < count; ++b)
    {
        double power = analyzer->bandPower[b];
        if (powersOut != nullptr)
        {
            powersOut[b] = Held(power);
        }
        if (decibelsOut != nullptr)
        {
            decibelsOut[b] = power > 0.0 ? (float)(10.0 * maudLog10(power)) : SILENT_DB;
        }
    }
    return maud_success;
}

maudResult maudSpectrumAnalyzer_GetBins(const maudSpectrumAnalyzer* analyzer, float* powersOut,
                                        uint32_t count)
{
    if (analyzer == nullptr || powersOut == nullptr || count < 1 || count > analyzer->bins)
    {
        return maud_errorInvalid;
    }
    memcpy(powersOut, analyzer->binPower, count * sizeof(float));
    return maud_success;
}

maudResult maudSpectrumAnalyzer_Reset(maudSpectrumAnalyzer* analyzer)
{
    if (analyzer == nullptr)
    {
        return maud_errorInvalid;
    }
    Clear(analyzer);
    return maud_success;
}
