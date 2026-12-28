// SPDX-License-Identifier: MIT AND BSD-3-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright (C) 2003-2008 Jean-Marc Valin (SpeexDSP)
//
// The echo canceller's linear stage (echo_filter.h). Each block: the render's newest spectrum joins
// the partitions; both filters estimate the echo; the two paths' test compares their errors; the
// leakage (the regression of the error's power on the echo estimate's, on their changes) sets each
// bin's rate as min(leak |Y|^2 / |E|^2, 0.5) blended with the residual-to-error ratio of the block
// (Valin 2007), or, until the filter has learnt a partition's worth, a plain rate from the echo's
// expected energy (the render's times the echo's gain over it) against the error's; the background
// adapts with steps proportionate to each partition's share of the filter, and one partition a
// block in turn is constrained to a linear convolution.
//
// Altered from SpeexDSP's mdf.c.
// Theirs: the test between the two filters, the leakage by regression, the
// step sizes with their start rate, the steps shared across partitions, and
// the constraint of one partition a block.
// Ours: the leakage per band, the hold through a mute, the echo's gain in the
// start rate, the test for a learnt filter, the bounds, the layout.
// Their license is in LICENSES/BSD-3-Clause-speexdsp.txt.

#include "echo_filter.h"

#include "allocator.h"
#include "flush.h"

#include <math.h>
#include <string.h>

// The highest rate, the leakage's and the residual-to-error ratio's
// shares in it, and the start rate.
#define MU_MAX     0.5
#define LEAK_SHARE 0.7
#define RER_SHARE  0.3
#define START_RATE 0.25
// How fast the echo's gain over the render may rise until the filter
// has adapted, in dB a second; it falls at once. Slowly enough that a
// near end speaking is not taken for a loud echo: at 20, a quiet echo
// (0.25 of the render) under loud near-end bursts is 45.6 dB down at 9
// s, against 79.6 dB at 10. Fast enough that double talk does not hold
// the start back: at 3 or 5, an echo at the render's level heard through
// 5 s of continuous double talk is 31 to 36 dB down after, against 83 dB
// at 10.
#define GAIN_RISE_DB 10.0
// The most the background's error may keep of the capture's energy for
// the filter to count as having learnt an echo path, 3 dB under it, in
// every block for LEARNT_SPAN seconds running. A block meets it by
// chance only when the capture correlates with the estimate by
// 1 / sqrt(2) or more. For a white capture of n samples independent of
// the estimate (made before it), the correlation's square is Beta(1/2,
// (n - 1) / 2) whatever the estimate, so a block meets it with
// probability 2.3e-11 at 8 kHz (n = 64), and each block afresh. Over
// 0.1 s (13 blocks at 8 and 16 kHz, 10 at 48 kHz) the chance that such
// a capture ends the start is under 1e-130 an hour; for a narrowband
// capture of only 8 degrees of freedom a block (1.7e-2 a block), under
// 3.2e-18 an hour at 8 and 16 kHz and 5.3e-13 at 48 kHz. The product
// over the span takes the blocks as independent, which holds while the
// render changes from block to block (noise, speech). Under a steady
// render tone, a narrowband near end within a few Hz of it changes
// little from block to block, so the estimate can track it across the
// span. A capture that follows the render, a tone at the render's own
// frequency or within a few Hz of a steady one, is an echo to any
// filter and is learnt as one.
#define LEARNT_ERROR 0.5
#define LEARNT_SPAN  0.1
// Once adapted, a block whose capture is under ABSENT_SHARE of the
// foreground estimate's energy is quiet, and its output is the capture
// itself, nothing subtracted: the capture c less an estimate y with
// |y|^2 >= 100 |c|^2 leaves at least (|y| - |c|)^2 >= 0.81 |y|^2, 19 dB
// over the capture, whatever their correlation. A quiet block whose
// correlation with the estimate is at most ABSENT_CORRELATION in
// magnitude is absent (a capture muted, or a speaker gone): the
// background takes no step for the first ABSENT_HOLD seconds of absence
// running, and the foreground takes the background only when the
// background's error is LEARNT_ERROR under the capture. So a mute keeps
// the learnt path, and is heard as silence; a path that changes is
// learnt as ever.
// - 20 dB: an estimate ten times the capture's amplitude would add more
//   echo than it could take out. A real path does not lose 20 dB from
//   one block to the next but by a mute or a switch of device.
// - 0.5: a quieter echo of the same path follows the estimate, its
//   correlation near 1, and with no near end over it is learnt as any
//   change is. A capture of zeros correlates with it by 0, and noise or
//   a near end independent of it by about 1 / sqrt(n) over n samples:
//   white noise passes 0.5 with probability 2.2e-5 a block at 8 kHz
//   (n = 64) and 1.6e-9 at 16 kHz, a narrowband capture of only 8
//   degrees of freedom a block 0.17. A block that passes it by chance
//   is taken as present for what is learnt; its output is still the
//   capture.
// - 1 s: the longest absence the background is held through. After it,
//   the background learns whatever the capture holds (a path both
//   quieter and moved, which the estimate does not follow), and the
//   foreground takes it once it explains the capture.
#define ABSENT_SHARE       0.01
#define ABSENT_CORRELATION 0.5
#define ABSENT_HOLD        1.0
// The leakage's floor (as a share of the echo) and its first value.
#define LEAK_FLOOR 0.005
#define LEAK_START 0.25
// The step's power floor, as a share of the render's mean power.
#define POWER_FLOOR 0.01
// The block's length the measured constants were set for, in seconds.
#define MEASURED_BLOCK (128.0 / 16000.0)
// The smallest weight kept: the constraint's transforms take values
// down to a billionth of the smallest they are given (small twiddles,
// then cancellation), so a floor of 1e-30 still left them subnormal;
// 1e-20 is far below any weight that adds to an estimate.
#define WEIGHT_TINY 1e-20f
// The largest weight kept, each part of a bin: the most gain the filter
// models in a bin of one partition, 78 dB a partition, and the bound on
// every float the canceller stores for samples within 2^64 of zero
// (voice.h). With blocks of at most 4,096 frames, transforms of at most
// 2^13 (2^12 complex points in 12 stages, each at most doubling the sum of
// squares) and at most 128 partitions:
// - the render through the pre-emphasis stays under 2^65 and its bins
//   under 2^78; the capture through the notch (the L1 norm of its
//   response at most 2.39) and the pre-emphasis under 2^66.3;
// - the estimate's bins stay under 2^7 2^78 2^13.5 = 2^98.5; the
//   inverse's split at most doubles them, its stages add 2^12, and it
//   divides by 2^12, so its stages stay under 2^111.5 and its samples
//   under 2^99.5;
// - the error's samples stay under 2^99.6 and its bins (of 2^12
//   samples) under 2^111.6;
// - the de-emphasis (a pole at most 0.979) multiplies by 48 at most, to
//   under 2^105.2;
// - the suppressor's frame of 2^13 samples has a root sum of squares
//   under 2^6.5 2^105.2, so its bins' is under 2^13 2^105.2 = 2^118.2
//   and each bin under that; its gains are at most 1; the inverse's
//   split multiplies the root sum of squares by 2^0.5 at most and its
//   stages by 2^6, so every value stays under 2^124.7, within a float's
//   2^128.
#define WEIGHT_LIMIT 8192.0

typedef struct Sums
{
    // The background's and the foreground's errors' energies, and the
    // background's echo estimate's.
    double background;
    double foreground;
    double echo;
    // The capture's energy, the foreground's estimate's, and their
    // product's sum.
    double capture;
    double estimate;
    double cross;
} Sums;

// A weight within WEIGHT_LIMIT, as a float.
static float Bounded(double weight)
{
    return (float)fmin(fmax(weight, -WEIGHT_LIMIT), WEIGHT_LIMIT);
}

static float* Partition(float* spectra, uint32_t bins, uint32_t index)
{
    return spectra + (size_t)index * 2 * bins;
}

// The filter's sizes, and each array's place in its block: each array
// a part of its own, so that under AddressSanitizer a read past one
// lands in a poisoned gap.
typedef struct Places
{
    uint32_t bins;
    uint32_t perBand;
    uint32_t bands;
    size_t spectra;
    maudLayout layout;
    size_t render, background, foreground, last, time, fftScratch, backgroundEcho, foregroundEcho,
        backgroundError, spectrum, errorSpectrum, echoSpectrum, bandLeak;
    size_t slowPower, errorRecent, echoRecent, rates, bandNow, bandCovariance, bandVariance, shares;
} Places;

static size_t Floats(maudLayout* layout, size_t count)
{
    return maudLayoutAdd(layout, count, sizeof(float), alignof(double));
}

static size_t Doubles(maudLayout* layout, size_t count)
{
    return maudLayoutAdd(layout, count, sizeof(double), alignof(double));
}

static Places PlacesOf(uint32_t block, uint32_t partitions, double sampleRate)
{
    Places p = {.bins = block + 1};
    p.perBand = (uint32_t)fmax(1.0, round(MAUD_ECHO_BAND_HZ * 2.0 * block / sampleRate));
    p.bands = (p.bins + p.perBand - 1) / p.perBand;
    p.spectra = (size_t)partitions * 2 * p.bins;
    maudLayout* l = &p.layout;
    p.slowPower = Doubles(l, p.bins);
    p.errorRecent = Doubles(l, p.bins);
    p.echoRecent = Doubles(l, p.bins);
    p.rates = Doubles(l, 2 * (size_t)p.bins);
    p.bandNow = Doubles(l, 2 * (size_t)p.bands);
    p.bandCovariance = Doubles(l, p.bands);
    p.bandVariance = Doubles(l, p.bands);
    p.shares = Doubles(l, partitions);
    // Three filters' spectra; the last block, twice a block of time, the
    // transform's scratch, two estimates of twice a block and an error,
    // three spectra of bins and the band leakages.
    p.render = Floats(l, p.spectra);
    p.background = Floats(l, p.spectra);
    p.foreground = Floats(l, p.spectra);
    p.last = Floats(l, block);
    p.time = Floats(l, 2 * (size_t)block);
    p.fftScratch = Floats(l, maudRealFftScratchFloats(2 * block));
    p.backgroundEcho = Floats(l, 2 * (size_t)block);
    p.foregroundEcho = Floats(l, 2 * (size_t)block);
    p.backgroundError = Floats(l, block);
    p.spectrum = Floats(l, 2 * (size_t)p.bins);
    p.errorSpectrum = Floats(l, 2 * (size_t)p.bins);
    p.echoSpectrum = Floats(l, 2 * (size_t)p.bins);
    p.bandLeak = Floats(l, p.bands);
    return p;
}

size_t maudEchoFilterBytes(uint32_t block, uint32_t partitions, double sampleRate)
{
    Places p = PlacesOf(block, partitions, sampleRate);
    return p.layout.overflow ? 0 : p.layout.size;
}

void maudInitEchoFilter(maudEchoFilter* filter, uint32_t block, uint32_t partitions,
                        double sampleRate, const maudRealFft* fft, void* memory)
{
    Places p = PlacesOf(block, partitions, sampleRate);
    unsigned char* m = memory;
    maudLayoutPoison(&p.layout, m);
    double scale = ((double)block / sampleRate) / MEASURED_BLOCK;
    *filter = (maudEchoFilter){
        .block = block,
        .bins = p.bins,
        .partitions = partitions,
        .bands = p.bands,
        .binsPerBand = p.perBand,
        .fft = fft,
        .render = (float*)(m + p.render),
        .background = (float*)(m + p.background),
        .foreground = (float*)(m + p.foreground),
        .last = (float*)(m + p.last),
        .time = (float*)(m + p.time),
        .fftScratch = (float*)(m + p.fftScratch),
        .backgroundEcho = (float*)(m + p.backgroundEcho),
        .foregroundEcho = (float*)(m + p.foregroundEcho),
        .backgroundError = (float*)(m + p.backgroundError),
        .spectrum = (float*)(m + p.spectrum),
        .errorSpectrum = (float*)(m + p.errorSpectrum),
        .echoSpectrum = (float*)(m + p.echoSpectrum),
        .bandLeak = (float*)(m + p.bandLeak),
        .slowPower = (double*)(m + p.slowPower),
        .errorRecent = (double*)(m + p.errorRecent),
        .echoRecent = (double*)(m + p.echoRecent),
        .rates = (double*)(m + p.rates),
        .bandNow = (double*)(m + p.bandNow),
        .bandCovariance = (double*)(m + p.bandCovariance),
        .bandVariance = (double*)(m + p.bandVariance),
        .shares = (double*)(m + p.shares),
        .recent = pow(0.65, scale),
        .window1 = pow(0.6, scale),
        .window2 = pow(0.85, scale),
        .gainRise = pow(10.0, GAIN_RISE_DB * ((double)block / sampleRate) / 10.0),
        .learntBlocks = (uint32_t)ceil(LEARNT_SPAN * sampleRate / block),
        .holdBlocks = (uint32_t)ceil(ABSENT_HOLD * sampleRate / block),
    };
    maudResetEchoFilter(filter);
}

void maudResetEchoFilter(maudEchoFilter* f)
{
    size_t spectra = (size_t)f->partitions * 2 * f->bins;
    memset(f->render, 0, spectra * sizeof(float));
    memset(f->background, 0, spectra * sizeof(float));
    memset(f->foreground, 0, spectra * sizeof(float));
    memset(f->last, 0, f->block * sizeof(float));
    size_t bins = f->bins * sizeof(double);
    memset(f->slowPower, 0, bins);
    memset(f->errorRecent, 0, bins);
    memset(f->echoRecent, 0, bins);
    memset(f->bandNow, 0, 2 * (size_t)f->bands * sizeof(double));
    memset(f->bandCovariance, 0, f->bands * sizeof(double));
    memset(f->bandVariance, 0, f->bands * sizeof(double));
    for (uint32_t q = 0; q < f->bands; ++q)
    {
        f->bandLeak[q] = (float)LEAK_START;
    }
    f->head = 0;
    f->leak = LEAK_START;
    f->covariance = 0.0;
    f->variance = 1.0;
    f->drop1 = f->drop2 = f->noise1 = f->noise2 = 0.0;
    f->started = 0.0;
    f->echoGain = 1.0;
    f->learnt = 0;
    f->absent = 0;
    f->adapted = false;
    f->constrain = 0;
    f->still = 0;
}

// The spectrum of a block after zeros (a block of zeros, then x).
static void Padded(const maudEchoFilter* f, const float* x, float* spectrum)
{
    memset(f->time, 0, f->block * sizeof(float));
    memcpy(f->time + f->block, x, f->block * sizeof(float));
    maudForwardRealFft(f->fft, f->time, spectrum, f->fftScratch);
}

// The newest render spectrum, of the last block and this one.
static void Push(maudEchoFilter* f, const float* render)
{
    memcpy(f->time, f->last, f->block * sizeof(float));
    memcpy(f->time + f->block, render, f->block * sizeof(float));
    memcpy(f->last, render, f->block * sizeof(float));
    f->head = (f->head + f->partitions - 1) % f->partitions;
    maudForwardRealFft(f->fft, f->time, Partition(f->render, f->bins, f->head), f->fftScratch);
}

// A filter's echo estimate's spectrum, the partitions' products summed.
static void Estimate(const maudEchoFilter* f, const float* filter, float* out)
{
    memset(out, 0, 2 * (size_t)f->bins * sizeof(float));
    for (uint32_t m = 0; m < f->partitions; ++m)
    {
        const float* x = Partition(f->render, f->bins, (f->head + m) % f->partitions);
        const float* w = filter + (size_t)m * 2 * f->bins;
        for (uint32_t k = 0; k < f->bins; ++k)
        {
            float xr = x[2 * k];
            float xi = x[2 * k + 1];
            out[2 * k] += xr * w[2 * k] - xi * w[2 * k + 1];
            out[2 * k + 1] += xr * w[2 * k + 1] + xi * w[2 * k];
        }
    }
}

// The two paths' test: the error's drop from foreground
// to background against the noise of that comparison, now and over two
// windows. The foreground takes the background's filter when it is
// significantly better; the background starts again from the
// foreground when it is four times as significantly worse, and its
// error and estimate become the foreground's. With keep, the foreground
// does not take the background, which may still start again from it.
static void Paths(maudEchoFilter* f, Sums* s, const float* yb, const float* yf, float* eb,
                  const float* ef, float* ybOut, bool keep)
{
    double differ = 1e-10;
    for (uint32_t i = 0; i < f->block; ++i)
    {
        double d = (double)(yf[i] - yb[i]);
        differ += d * d;
    }
    double drop = s->foreground - s->background;
    double w1 = f->window1;
    double w2 = f->window2;
    f->drop1 = maudFlushDouble(w1 * f->drop1 + (1.0 - w1) * drop);
    f->drop2 = maudFlushDouble(w2 * f->drop2 + (1.0 - w2) * drop);
    f->noise1 =
        maudFlushDouble(w1 * w1 * f->noise1 + (1.0 - w1) * (1.0 - w1) * s->foreground * differ);
    f->noise2 =
        maudFlushDouble(w2 * w2 * f->noise2 + (1.0 - w2) * (1.0 - w2) * s->foreground * differ);
    size_t bytes = (size_t)f->partitions * 2 * f->bins * sizeof(float);
    if (!keep && (drop * fabs(drop) > s->foreground * differ ||
                  f->drop1 * fabs(f->drop1) > 0.5 * f->noise1 ||
                  f->drop2 * fabs(f->drop2) > 0.25 * f->noise2))
    {
        memcpy(f->foreground, f->background, bytes);
        f->drop1 = f->drop2 = f->noise1 = f->noise2 = 0.0;
    }
    else if (-drop * fabs(drop) > 4.0 * s->foreground * differ ||
             -f->drop1 * fabs(f->drop1) > 4.0 * f->noise1 ||
             -f->drop2 * fabs(f->drop2) > 4.0 * f->noise2)
    {
        memcpy(f->background, f->foreground, bytes);
        memcpy(eb, ef, f->block * sizeof(float));
        memcpy(ybOut, yf, f->block * sizeof(float));
        s->background = s->foreground;
        f->drop1 = f->drop2 = f->noise1 = f->noise2 = 0.0;
    }
}

// One band's leakage from its regression's sums this block.
static void BandLeak(maudEchoFilter* f, uint32_t q, double covariance, double variance,
                     double alpha)
{
    if (variance <= 0.0)
    {
        f->bandLeak[q] = q > 0 ? f->bandLeak[q - 1] : (float)f->leak;
        return;
    }
    double a = fmin(alpha * 2.0, 0.3);
    f->bandCovariance[q] = (1.0 - a) * f->bandCovariance[q] + a * covariance / sqrt(variance);
    f->bandVariance[q] = (1.0 - a) * f->bandVariance[q] + a * sqrt(variance);
    double l = f->bandVariance[q] > 1e-15 ? f->bandCovariance[q] / f->bandVariance[q] : f->leak;
    f->bandLeak[q] = (float)fmin(fmax(l, LEAK_FLOOR), 1.0);
}

// The leakage, from the background's error and echo estimate spectra:
// over all bins and per band.
static void Leakage(maudEchoFilter* f, const Sums* s)
{
    double covariance = 0.0;
    double variance = 0.0;
    double alpha = fmin(0.2 * s->echo / (s->background + 1e-12), 0.2);
    double keep = f->recent;
    for (uint32_t q = 0; q < f->bands; ++q)
    {
        double bandCovariance = 0.0;
        double bandVariance = 0.0;
        uint32_t end = (q + 1) * f->binsPerBand < f->bins ? (q + 1) * f->binsPerBand : f->bins;
        for (uint32_t k = q * f->binsPerBand; k < end; ++k)
        {
            const float* e = f->errorSpectrum + 2 * k;
            const float* y = f->echoSpectrum + 2 * k;
            double e2 = (double)e[0] * (double)e[0] + (double)e[1] * (double)e[1];
            double y2 = (double)y[0] * (double)y[0] + (double)y[1] * (double)y[1];
            double eh = e2 - f->errorRecent[k];
            double yh = y2 - f->echoRecent[k];
            covariance += eh * yh;
            variance += yh * yh;
            bandCovariance += eh * yh;
            bandVariance += yh * yh;
            f->errorRecent[k] = maudFlushDouble(keep * f->errorRecent[k] + (1.0 - keep) * e2);
            f->echoRecent[k] = maudFlushDouble(keep * f->echoRecent[k] + (1.0 - keep) * y2);
        }
        f->bandNow[2 * q] = bandCovariance;
        f->bandNow[2 * q + 1] = bandVariance;
    }
    if (variance > 0.0)
    {
        f->covariance = (1.0 - alpha) * f->covariance + alpha * covariance / sqrt(variance);
        f->variance = fmax((1.0 - alpha) * f->variance + alpha * sqrt(variance), 1e-12);
        f->covariance = fmin(fmax(f->covariance, LEAK_FLOOR * f->variance), f->variance);
        f->leak = f->covariance / f->variance;
    }
    for (uint32_t q = 0; q < f->bands; ++q)
    {
        BandLeak(f, q, f->bandNow[2 * q], f->bandNow[2 * q + 1], alpha);
    }
}

// Each partition's share of the step: its share of the filter's energy
// plus a tenth of the largest share, summing to 0.99; uniform until the
// filter has adapted. The partitions' energies are summed side by side,
// each over the bins in order, so that no sum waits on the one before.
static void Shares(maudEchoFilter* f)
{
    double largest = 0.0;
    double sum = 0.0;
    size_t stride = 2 * (size_t)f->bins;
    memset(f->shares, 0, f->partitions * sizeof(double));
    for (uint32_t k = 0; k < f->bins; ++k)
    {
        const float* w = f->background + 2 * (size_t)k;
        for (uint32_t m = 0; m < f->partitions; ++m)
        {
            double re = (double)w[m * stride];
            double im = (double)w[m * stride + 1];
            f->shares[m] += re * re + im * im;
        }
    }
    for (uint32_t m = 0; m < f->partitions; ++m)
    {
        f->shares[m] = sqrt(f->shares[m]);
        largest = fmax(largest, f->shares[m]);
    }
    for (uint32_t m = 0; m < f->partitions; ++m)
    {
        f->shares[m] = f->adapted ? f->shares[m] + 0.1 * largest + 1e-12 : 1.0;
        sum += f->shares[m];
    }
    for (uint32_t m = 0; m < f->partitions; ++m)
    {
        f->shares[m] = 0.99 * f->shares[m] / sum;
    }
}

// The background's step: each bin's rate, each partition's share of it,
// over the render's power smoothed over the filter plus a hundredth of
// its mean over the bins (so that bins the render leaves empty, as a
// band-limited stream played at a higher rate does, do not take steps
// from rounding noise). Each bin's rate and power first, then each
// partition's steps across the bins; still, only the power is followed.
static void Adapt(maudEchoFilter* f, double rer, double startRate, bool still)
{
    const float* newest = Partition(f->render, f->bins, f->head);
    double smooth = 0.35 / f->partitions;
    for (uint32_t k = 0; k < f->bins; ++k)
    {
        double p = (double)newest[2 * k] * (double)newest[2 * k] +
                   (double)newest[2 * k + 1] * (double)newest[2 * k + 1];
        f->slowPower[k] = (1.0 - smooth) * f->slowPower[k] + smooth * p + 1e-10;
    }
    if (still)
    {
        return;
    }
    double mean = 0.0;
    for (uint32_t k = 0; k < f->bins; ++k)
    {
        mean += f->slowPower[k];
    }
    double floorPower = POWER_FLOOR * mean / f->bins;
    const float* e = f->errorSpectrum;
    double* mu = f->rates;
    double* power = f->rates + f->bins;
    for (uint32_t k = 0; k < f->bins; ++k)
    {
        const float* y = f->echoSpectrum + 2 * k;
        double e2 =
            (double)e[2 * k] * (double)e[2 * k] + (double)e[2 * k + 1] * (double)e[2 * k + 1];
        double y2 = (double)y[0] * (double)y[0] + (double)y[1] * (double)y[1];
        mu[k] = f->adapted
                    ? LEAK_SHARE * fmin(f->leak * y2 / (e2 + 1e-12), MU_MAX) + RER_SHARE * rer
                    : startRate;
        power[k] = f->slowPower[k] + floorPower;
    }
    for (uint32_t m = 0; m < f->partitions; ++m)
    {
        const float* x = Partition(f->render, f->bins, (f->head + m) % f->partitions);
        float* w = f->background + (size_t)m * 2 * f->bins;
        double share = f->shares[m];
        for (uint32_t k = 0; k < f->bins; ++k)
        {
            // The product in double: each bin of an unscaled transform may
            // pass 2^64 for loud input, and two such multiplied in float
            // would pass its range.
            double step = mu[k] * share / power[k];
            double er = (double)e[2 * k];
            double ei = (double)e[2 * k + 1];
            double xr = (double)x[2 * k];
            double xi = (double)x[2 * k + 1];
            w[2 * k] = Bounded((double)w[2 * k] + step * (er * xr + ei * xi));
            w[2 * k + 1] = Bounded((double)w[2 * k + 1] + step * (ei * xr - er * xi));
        }
    }
}

static float FlushWeight(float x)
{
    return fabsf(x) < WEIGHT_TINY ? 0.0f : x;
}

// One partition of the background in turn made a linear convolution:
// its impulse response's second half set to zero, and its weights too
// small to matter set to zero, so that none lingers subnormal.
static void Constrain(maudEchoFilter* f)
{
    float* w = f->background + (size_t)f->constrain * 2 * f->bins;
    maudInverseRealFft(f->fft, w, f->time, f->fftScratch);
    memset(f->time + f->block, 0, f->block * sizeof(float));
    maudForwardRealFft(f->fft, f->time, w, f->fftScratch);
    for (uint32_t k = 0; k < 2 * f->bins; ++k)
    {
        w[k] = FlushWeight(Bounded((double)w[k]));
    }
    f->constrain = (f->constrain + 1) % f->partitions;
}

// The rates' inputs: the residual-to-error ratio of the block (from the
// render's energy, so a filter that has learnt nothing still learns,
// and the leakage), and until the filter has adapted, the start rate.
//
// The start rate is Speex's, min(0.25 Sxx / See, 0.25), with the
// render's energy Sxx taken times the echo's gain over the render. The
// error's energy See guards against a near end speaking, which raises
// it and slows the step. Against the render's energy alone, an echo g
// times louder raises See as a near end does, and its rate falls as
// 1 / g^2; against the echo's expected energy, it does not.
// The gain is the capture's energy over the render's, at least 1, never
// above this block's ratio and rising no faster than GAIN_RISE_DB:
// - a near end speaking lifts the ratio, but the gain follows only
//   slowly, and falls back to the echo's own on the first block
//   without it;
// - a silent render leaves the gain as it was, and takes no start step;
// - a silent capture takes it to 1, Speex's rate.
// The filter has adapted once the start rate's sum passes the
// partitions and the background's error has been LEARNT_ERROR under the
// capture for LEARNT_SPAN: a silent capture, which takes the full start
// rate against an error of nothing, learns no echo path, and the start
// goes on once the echo is heard.
// Every term is finite: Sxx is above its floor, the energies are in
// double, and the rate is at most 0.25.
static double Rates(maudEchoFilter* f, const float* render, const Sums* s, double* startRate)
{
    double sxx = 0.0;
    for (uint32_t i = 0; i < f->block; ++i)
    {
        sxx += (double)render[i] * (double)render[i];
    }
    double scc = s->capture;
    double rer = fmin((1e-4 * sxx + 3.0 * f->leak * s->echo) / (s->background + 1e-12), MU_MAX);
    *startRate = 0.0;
    if (!f->adapted && sxx > f->block * 1e-6)
    {
        f->echoGain = fmax(fmin(scc / sxx, f->echoGain * f->gainRise), 1.0);
        double echo = f->echoGain * sxx;
        *startRate = fmin(START_RATE * echo / (s->background + 1e-12), START_RATE);
        f->started += *startRate;
        f->learnt = s->background < LEARNT_ERROR * scc ? f->learnt + 1 : 0;
        f->adapted = f->started > f->partitions && f->learnt >= f->learntBlocks;
    }
    return rer;
}

void maudRunEchoFilter(maudEchoFilter* f, const float* render, const float* capture, float* error,
                       float* echo)
{
    uint32_t n = f->block;
    Push(f, render);
    // Both filters' echo estimates, in time: the second half of the
    // inverse transforms.
    float* yb = f->backgroundEcho;
    float* yf = f->foregroundEcho;
    float* eb = f->backgroundError;
    Estimate(f, f->background, f->spectrum);
    maudInverseRealFft(f->fft, f->spectrum, yb, f->fftScratch);
    Estimate(f, f->foreground, f->spectrum);
    maudInverseRealFft(f->fft, f->spectrum, yf, f->fftScratch);
    Sums s = {0};
    for (uint32_t i = 0; i < n; ++i)
    {
        eb[i] = capture[i] - yb[n + i];
        error[i] = capture[i] - yf[n + i];
        echo[i] = yf[n + i];
        s.background += (double)eb[i] * (double)eb[i];
        s.foreground += (double)error[i] * (double)error[i];
        s.echo += (double)yb[n + i] * (double)yb[n + i];
        s.capture += (double)capture[i] * (double)capture[i];
        s.estimate += (double)yf[n + i] * (double)yf[n + i];
        s.cross += (double)capture[i] * (double)yf[n + i];
    }
    // An absence runs through a quiet block that passes the correlation
    // by chance and ends at a block that is not quiet. Past the hold, the
    // background steps toward whatever the capture holds, so through
    // the rest of the run the foreground takes it only once it explains
    // the capture; and the drops measured over the run say nothing of
    // the path heard after it.
    bool quiet = f->adapted && s.capture < ABSENT_SHARE * s.estimate;
    bool absent = quiet && s.cross * s.cross <=
                               ABSENT_CORRELATION * ABSENT_CORRELATION * s.capture * s.estimate;
    if (!quiet && f->absent > f->holdBlocks)
    {
        f->drop1 = f->drop2 = f->noise1 = f->noise2 = 0.0;
    }
    f->absent = absent ? f->absent + (f->absent <= f->holdBlocks) : quiet ? f->absent : 0;
    bool learnt = s.background <= LEARNT_ERROR * s.capture;
    if (!absent || learnt)
    {
        Paths(f, &s, yb + n, yf + n, eb, error, yb + n, f->absent > f->holdBlocks && !learnt);
    }
    if (quiet)
    {
        memcpy(error, capture, n * sizeof(float));
        memset(echo, 0, n * sizeof(float));
    }
    Padded(f, eb, f->errorSpectrum);
    Padded(f, yb + n, f->echoSpectrum);
    Leakage(f, &s);
    double startRate = 0.0;
    double rer = Rates(f, render, &s, &startRate);
    // A background error of zeros takes no step (each is a multiple of
    // its spectrum): the shares and steps are skipped, and once every
    // partition has been constrained since the last step, the
    // constraint too, so that silence costs less and no transform of
    // weights near their floor meets a subnormal.
    bool still = true;
    for (uint32_t i = 0; i < n; ++i)
    {
        still = still && eb[i] == 0.0f;
    }
    still = still || (f->absent > 0 && f->absent <= f->holdBlocks);
    f->still = !still ? 0 : f->still < f->partitions ? f->still + 1 : f->still;
    if (!still)
    {
        Shares(f);
    }
    Adapt(f, rer, startRate, still);
    if (f->still < f->partitions)
    {
        Constrain(f);
    }
}
