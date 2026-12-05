// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The pitch shifter (maul-audio/pitch.h), by moving peaks in the frequency
// domain (Laroche and Dolson, "New phase-vocoder techniques for
// pitch-shifting, harmonizing and other exotic effects", 1999). Analysis
// and synthesis share one hop, a quarter of the window, so nothing is
// stretched or resampled and the duration holds by construction.
//
// Every hop each channel's last N frames go under a periodic Hann window
// through the real FFT. The peaks of the channels' summed magnitudes split
// the frequencies into regions, each from the lowest point after the peak
// before to the lowest point before the peak after. A peak's frequency f,
// in bins, comes from its phase's advance over the hop, summed over the
// channels as X(t) conj(X(t - 1)) so that channels in opposite phase do
// not cancel; the region then moves by round((ratio - 1) f) bins and
// turns by a rotation that advances (ratio - 1) f pi / 2 a hop (2 pi f / N
// radians a frame, times N / 4), so the moved peak's phase runs at ratio
// f. A peak takes the rotation its bin had the hop before. Every channel
// moves and turns alike, which keeps the differences between them.
//
// The moved spectrum goes back through the inverse transform and under
// the window again, and overlaps and adds: a periodic Hann squared adds to
// 3/2 at a quarter-window hop, so each frame is scaled by 2/3. The hop's
// first quarter of the sum is then complete and is played over the next
// hop: a frame comes out N frames after it went in.

#include "maul-audio/pitch.h"

#include "allocator.h"
#include "flush.h"
#include "portable_math.h"
#include "real_fft.h"

#include <math.h>
#include <string.h>

enum
{
    MIN_RATE = 8000,
    MAX_RATE = 384000
};

static const double PI = 3.14159265358979323846;
static const float OVERLAP_GAIN = 2.0f / 3.0f;

struct maudPitchShifter
{
    maudAllocator allocator;
    maudRealFft fft;
    uint32_t channels;
    uint32_t size;
    uint32_t hop;
    uint32_t bins;
    // Where the next frame goes in each channel's ring, and the frames
    // left before the next hop.
    uint32_t position;
    uint32_t untilHop;
    // The previous call's shift, once a call has run since creation or a
    // reset.
    bool started;
    float semitones;
    // The window; each channel's ring of input; each channel's sum of
    // overlapping frames, its first frame the oldest; each channel's hop
    // of finished frames, played over the next hop.
    float* window;
    float* history;
    float* overlap;
    float* ready;
    // The windowed frame and the transform's scratch; each channel's bins
    // this hop and the hop before; one channel's moved bins.
    float* frame;
    float* spectra;
    float* previous;
    float* moved;
    // The channels' summed magnitudes per bin; each bin's rotation the hop
    // before and this hop.
    double* magnitude;
    double* rotation;
    double* nextRotation;
    // Per peak: its bin, the last bin of its region, the bins it moves by
    // and its rotation's cosine and sine.
    uint32_t* peaks;
    uint32_t* upper;
    int32_t* shift;
    float* turnCos;
    float* turnSin;
    size_t bytes;
};

MAUD_NODISCARD static bool IsPowerOfTwo(uint32_t n)
{
    return n != 0 && (n & (n - 1)) == 0;
}

MAUD_NODISCARD static bool DefValid(const maudPitchShifterDef* def)
{
    return def->cookie == MAUD_PITCH_SHIFTER_DEF_COOKIE && def->sampleRate >= MIN_RATE &&
           def->sampleRate <= MAX_RATE && maudGetLayoutChannelCount(def->layout) > 0 &&
           IsPowerOfTwo(def->windowSize) && def->windowSize >= MAUD_MIN_PITCH_WINDOW &&
           def->windowSize <= MAUD_MAX_PITCH_WINDOW && maudIsAllocatorValid(&def->allocator);
}

MAUD_NODISCARD static bool SemitonesValid(float semitones)
{
    return isfinite(semitones) && semitones >= -MAUD_MAX_PITCH_SEMITONES &&
           semitones <= MAUD_MAX_PITCH_SEMITONES;
}

// Where each part of the object's one allocation starts, each array a
// part of its own, so that under AddressSanitizer a read past one lands
// in a poisoned gap.
typedef struct Layout
{
    maudLayout layout;
    size_t fft;
    size_t window, history, overlap, ready, frame, spectra, previous, moved;
    size_t magnitude, rotation, nextRotation;
    size_t peaks, upper, shift, turnCos, turnSin;
} Layout;

static Layout LayoutOf(uint32_t channels, uint32_t size)
{
    size_t bins = size / 2 + 1;
    size_t perChannel = (size_t)channels * size;
    Layout l = {0};
    (void)maudLayoutAdd(&l.layout, 1, sizeof(struct maudPitchShifter),
                        alignof(struct maudPitchShifter));
    l.fft = maudLayoutAdd(&l.layout, maudRealFftBytes(size), 1, alignof(double));
    l.window = maudLayoutAdd(&l.layout, size, sizeof(float), alignof(float));
    l.history = maudLayoutAdd(&l.layout, perChannel, sizeof(float), alignof(float));
    l.overlap = maudLayoutAdd(&l.layout, perChannel, sizeof(float), alignof(float));
    l.ready = maudLayoutAdd(&l.layout, perChannel / 4, sizeof(float), alignof(float));
    l.frame = maudLayoutAdd(&l.layout, size + maudRealFftScratchFloats(size), sizeof(float),
                            alignof(float));
    l.spectra = maudLayoutAdd(&l.layout, channels * 2 * bins, sizeof(float), alignof(float));
    l.previous = maudLayoutAdd(&l.layout, channels * 2 * bins, sizeof(float), alignof(float));
    l.moved = maudLayoutAdd(&l.layout, 2 * bins, sizeof(float), alignof(float));
    l.magnitude = maudLayoutAdd(&l.layout, bins, sizeof(double), alignof(double));
    l.rotation = maudLayoutAdd(&l.layout, bins, sizeof(double), alignof(double));
    l.nextRotation = maudLayoutAdd(&l.layout, bins, sizeof(double), alignof(double));
    l.peaks = maudLayoutAdd(&l.layout, bins, sizeof(uint32_t), alignof(uint32_t));
    l.upper = maudLayoutAdd(&l.layout, bins, sizeof(uint32_t), alignof(uint32_t));
    l.shift = maudLayoutAdd(&l.layout, bins, sizeof(int32_t), alignof(int32_t));
    l.turnCos = maudLayoutAdd(&l.layout, bins, sizeof(float), alignof(float));
    l.turnSin = maudLayoutAdd(&l.layout, bins, sizeof(float), alignof(float));
    return l;
}

static void Place(maudPitchShifter* s, unsigned char* memory, const Layout* l)
{
    maudInitRealFft(&s->fft, s->size, memory + l->fft);
    s->window = (float*)(memory + l->window);
    s->history = (float*)(memory + l->history);
    s->overlap = (float*)(memory + l->overlap);
    s->ready = (float*)(memory + l->ready);
    s->frame = (float*)(memory + l->frame);
    s->spectra = (float*)(memory + l->spectra);
    s->previous = (float*)(memory + l->previous);
    s->moved = (float*)(memory + l->moved);
    s->magnitude = (double*)(memory + l->magnitude);
    s->rotation = (double*)(memory + l->rotation);
    s->nextRotation = (double*)(memory + l->nextRotation);
    s->peaks = (uint32_t*)(memory + l->peaks);
    s->upper = (uint32_t*)(memory + l->upper);
    s->shift = (int32_t*)(memory + l->shift);
    s->turnCos = (float*)(memory + l->turnCos);
    s->turnSin = (float*)(memory + l->turnSin);
}

static void Clear(maudPitchShifter* s)
{
    size_t samples = (size_t)s->channels * s->size;
    size_t bins = (size_t)s->channels * 2 * s->bins;
    s->position = 0;
    s->untilHop = s->hop;
    s->started = false;
    s->semitones = 0.0f;
    memset(s->history, 0, samples * sizeof(float));
    memset(s->overlap, 0, samples * sizeof(float));
    memset(s->ready, 0, (size_t)s->channels * s->hop * sizeof(float));
    memset(s->previous, 0, bins * sizeof(float));
    memset(s->rotation, 0, s->bins * sizeof(double));
}

maudResult maudCreatePitchShifter(const maudPitchShifterDef* def, maudPitchShifter** shifterOut)
{
    if (shifterOut != nullptr)
    {
        *shifterOut = nullptr;
    }
    if (def != nullptr && def->cookie == MAUD_PITCH_SHIFTER_DEF_COOKIE &&
        def->version != MAUD_ABI_VERSION)
    {
        return maud_errorVersion;
    }
    if (def == nullptr || shifterOut == nullptr || !DefValid(def))
    {
        return maud_errorInvalid;
    }
    uint32_t channels = maudGetLayoutChannelCount(def->layout);
    Layout l = LayoutOf(channels, def->windowSize);
    unsigned char* memory =
        l.layout.overflow ? nullptr : maudAllocate(&def->allocator, l.layout.size, alignof(double));
    if (memory == nullptr)
    {
        return maud_errorCapacity;
    }
    maudLayoutPoison(&l.layout, memory);
    maudPitchShifter* s = (maudPitchShifter*)memory;
    *s = (maudPitchShifter){
        .allocator = def->allocator,
        .channels = channels,
        .size = def->windowSize,
        .hop = def->windowSize / 4,
        .bins = def->windowSize / 2 + 1,
        .bytes = l.layout.size,
    };
    Place(s, memory, &l);
    for (uint32_t n = 0; n < s->size; ++n)
    {
        double sine;
        double cosine;
        maudSinCos(2.0 * PI * n / s->size, &sine, &cosine);
        s->window[n] = (float)(0.5 - 0.5 * cosine);
    }
    Clear(s);
    *shifterOut = s;
    return maud_success;
}

void maudDestroyPitchShifter(maudPitchShifter* shifter)
{
    if (shifter != nullptr)
    {
        maudAllocator allocator = shifter->allocator;
        maudRelease(&allocator, shifter, shifter->bytes, alignof(double));
    }
}

maudResult maudPitchShifter_GetLatency(const maudPitchShifter* shifter, uint32_t* framesOut)
{
    if (shifter == nullptr || framesOut == nullptr)
    {
        return maud_errorInvalid;
    }
    *framesOut = shifter->size;
    return maud_success;
}

// An angle brought into -pi to pi.
static double Wrapped(double angle)
{
    return angle - 2.0 * PI * floor((angle + PI) / (2.0 * PI));
}

// Each channel's ring, oldest first, under the window and through the
// transform; the channels' magnitudes summed.
static void Analyze(maudPitchShifter* s)
{
    uint32_t n = s->size;
    uint32_t older = n - s->position;
    memset(s->magnitude, 0, s->bins * sizeof(double));
    for (uint32_t c = 0; c < s->channels; ++c)
    {
        const float* ring = s->history + (size_t)c * n;
        float* bins = s->spectra + (size_t)c * 2 * s->bins;
        for (uint32_t i = 0; i < older; ++i)
        {
            s->frame[i] = ring[s->position + i] * s->window[i];
        }
        for (uint32_t i = older; i < n; ++i)
        {
            s->frame[i] = ring[i - older] * s->window[i];
        }
        maudForwardRealFft(&s->fft, s->frame, bins, s->frame + n);
        for (uint32_t k = 0; k < s->bins; ++k)
        {
            double re = (double)bins[2 * k];
            double im = (double)bins[2 * k + 1];
            s->magnitude[k] += sqrt(re * re + im * im);
        }
    }
}

// The bins above both neighbours and at least the ones beyond, or the
// loudest bin when none is; returns how many.
static uint32_t FindPeaks(maudPitchShifter* s)
{
    const double* m = s->magnitude;
    uint32_t bins = s->bins;
    uint32_t count = 0;
    for (uint32_t k = 1; k + 1 < bins; ++k)
    {
        if (m[k] > m[k - 1] && m[k] >= m[k + 1] && (k < 2 || m[k] > m[k - 2]) &&
            (k + 2 >= bins || m[k] >= m[k + 2]))
        {
            s->peaks[count++] = k;
        }
    }
    if (count == 0)
    {
        uint32_t loudest = 0;
        for (uint32_t k = 1; k < bins; ++k)
        {
            loudest = m[k] > m[loudest] ? k : loudest;
        }
        s->peaks[0] = loudest;
        count = 1;
    }
    return count;
}

// The lowest bin between two peaks, the first of equals.
static uint32_t LowestBetween(const double* m, uint32_t from, uint32_t to)
{
    uint32_t lowest = from + 1;
    for (uint32_t k = from + 2; k < to; ++k)
    {
        lowest = m[k] < m[lowest] ? k : lowest;
    }
    return lowest;
}

// A peak's frequency in bins, from its phase's advance over the hop
// summed over the channels: it advances 2 pi k / 4 at bin k exactly.
static double PeakFrequency(const maudPitchShifter* s, uint32_t k)
{
    double re = 0.0;
    double im = 0.0;
    for (uint32_t c = 0; c < s->channels; ++c)
    {
        size_t at = (size_t)c * 2 * s->bins + 2 * (size_t)k;
        double xr = (double)s->spectra[at];
        double xi = (double)s->spectra[at + 1];
        double pr = (double)s->previous[at];
        double pi = (double)s->previous[at + 1];
        re += xr * pr + xi * pi;
        im += xi * pr - xr * pi;
    }
    double advance = atan2(im, re);
    double deviation = Wrapped(advance - PI / 2.0 * (double)k);
    return (double)k + deviation * 2.0 / PI;
}

// Each peak's region, the bins it moves by and its rotation; each bin's
// rotation for the next hop.
static void Plan(maudPitchShifter* s, uint32_t count, double ratio)
{
    uint32_t low = 0;
    for (uint32_t p = 0; p < count; ++p)
    {
        uint32_t peak = s->peaks[p];
        uint32_t high =
            p + 1 < count ? LowestBetween(s->magnitude, peak, s->peaks[p + 1]) : s->bins - 1;
        double frequency = PeakFrequency(s, peak);
        double moved = (ratio - 1.0) * frequency;
        double turn = Wrapped(s->rotation[peak] + moved * PI / 2.0);
        s->upper[p] = high;
        s->shift[p] = (int32_t)floor(moved + 0.5);
        s->turnCos[p] = (float)cos(turn);
        s->turnSin[p] = (float)sin(turn);
        for (uint32_t k = low; k <= high; ++k)
        {
            s->nextRotation[k] = turn;
        }
        low = high + 1;
    }
}

// One channel's regions moved and turned, back through the inverse
// transform and added under the window to its overlapping frames.
static void Synthesize(maudPitchShifter* s, uint32_t c, uint32_t count)
{
    const float* x = s->spectra + (size_t)c * 2 * s->bins;
    float* y = s->moved;
    int64_t bins = s->bins;
    memset(y, 0, (size_t)bins * 2 * sizeof(float));
    int64_t low = 0;
    for (uint32_t p = 0; p < count; ++p)
    {
        int64_t high = s->upper[p];
        int64_t shift = s->shift[p];
        float co = s->turnCos[p];
        float si = s->turnSin[p];
        int64_t from = low + shift < 0 ? -shift : low;
        int64_t to = high + shift >= bins ? bins - 1 - shift : high;
        for (int64_t k = from; k <= to; ++k)
        {
            float re = x[2 * k];
            float im = x[2 * k + 1];
            y[2 * (k + shift)] += re * co - im * si;
            y[2 * (k + shift) + 1] += re * si + im * co;
        }
        low = high + 1;
    }
    maudInverseRealFft(&s->fft, y, s->frame, s->frame + s->size);
    float* sum = s->overlap + (size_t)c * s->size;
    for (uint32_t n = 0; n < s->size; ++n)
    {
        sum[n] += s->frame[n] * s->window[n] * OVERLAP_GAIN;
    }
}

// One hop at a ratio: the frames shifted, the first hop of each channel's
// sum moved out to be played, the sums moved on.
static void Hop(maudPitchShifter* s, double ratio)
{
    Analyze(s);
    uint32_t count = FindPeaks(s);
    Plan(s, count, ratio);
    for (uint32_t c = 0; c < s->channels; ++c)
    {
        Synthesize(s, c, count);
        float* sum = s->overlap + (size_t)c * s->size;
        float* ready = s->ready + (size_t)c * s->hop;
        for (uint32_t i = 0; i < s->hop; ++i)
        {
            ready[i] = maudFlush(sum[i]);
        }
        memmove(sum, sum + s->hop, (size_t)(s->size - s->hop) * sizeof(float));
        memset(sum + s->size - s->hop, 0, (size_t)s->hop * sizeof(float));
    }
    float* spectra = s->spectra;
    s->spectra = s->previous;
    s->previous = spectra;
    double* rotation = s->rotation;
    s->rotation = s->nextRotation;
    s->nextRotation = rotation;
}

maudResult maudPitchShifter_Process(maudPitchShifter* shifter, const maudPitchShiftParams* params,
                                    const float* frames, float* framesOut, uint32_t frameCount)
{
    if (shifter == nullptr || params == nullptr ||
        ((frames == nullptr || framesOut == nullptr) && frameCount > 0) ||
        !SemitonesValid(params->semitones))
    {
        return maud_errorInvalid;
    }
    maudPitchShifter* s = shifter;
    uint32_t channels = s->channels;
    double from = (double)(s->started ? s->semitones : params->semitones);
    double to = (double)params->semitones;
    // A run at a time, up to the next hop; a hop starts at a multiple of
    // the hop in the ring, so a run never wraps. Each run's frames are all
    // read before any is written, so frames may be framesOut.
    for (uint32_t done = 0; done < frameCount;)
    {
        uint32_t run = frameCount - done < s->untilHop ? frameCount - done : s->untilHop;
        uint32_t at = s->hop - s->untilHop;
        const float* in = frames + (size_t)done * channels;
        float* out = framesOut + (size_t)done * channels;
        for (uint32_t c = 0; c < channels; ++c)
        {
            float* ring = s->history + (size_t)c * s->size + s->position;
            for (uint32_t i = 0; i < run; ++i)
            {
                ring[i] = in[(size_t)i * channels + c];
            }
        }
        for (uint32_t c = 0; c < channels; ++c)
        {
            const float* ready = s->ready + (size_t)c * s->hop + at;
            for (uint32_t i = 0; i < run; ++i)
            {
                out[(size_t)i * channels + c] = ready[i];
            }
        }
        done += run;
        s->position = (s->position + run) % s->size;
        s->untilHop -= run;
        if (s->untilHop == 0)
        {
            double semitones = from + (to - from) * ((double)done / (double)frameCount);
            Hop(s, maudPow(2.0, semitones / 12.0));
            s->untilHop = s->hop;
        }
    }
    s->started = true;
    s->semitones = params->semitones;
    return maud_success;
}

maudResult maudPitchShifter_Reset(maudPitchShifter* shifter)
{
    if (shifter == nullptr)
    {
        return maud_errorInvalid;
    }
    Clear(shifter);
    return maud_success;
}
