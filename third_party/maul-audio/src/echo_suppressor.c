// SPDX-License-Identifier: MIT AND BSD-3-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright (C) 2003 Epic Games (written by Jean-Marc Valin) (SpeexDSP)
// Copyright (C) 2004-2006 Epic Games (SpeexDSP)
//
// The echo canceller's suppressor (echo_suppressor.h). Each block makes
// a frame with the one before it. Per bin: the residual echo, the leakage
// times the echo estimate's power, held against a decay of 0.9 a 8 ms
// block; the interference, it and the noise; the a priori SNR by the
// decision-directed estimate, its weight 0.1 + 0.89 (S / (S + N))^2 from
// the last frame's speech level S. Per Bark band (of 16 kHz's 24 up to
// 8 kHz, as many more of their width above): that SNR smoothed. The
// frame's probability of speech, 0.1 + 0.9 q(Z) from the bands' mean
// below 8 kHz, and each bin's a priori absence, 1 - P(frame) (0.199 +
// 0.8 q(band)), with q(x) = 1 / (1 + 0.15 / x), give its presence; the
// gain is the log-spectral amplitude estimate to the power of that
// presence times the floor to the rest, the floor the noise's and the
// echo's mixed by their powers, the echo's moved from -40 to -15 dB by
// the frame's probability.
//
// Altered from SpeexDSP's preprocess.c.
// Theirs: the decision-directed weight, the speech probabilities per band and
// per frame, the gain mixed with a floor by them, and the floor mixed from
// the noise's and the echo's.
// Ours: the log-spectral gain per bin, the noise tracking, the bands past
// 8 kHz, the residual echo per band, the loops in float.
// Their license is in LICENSES/BSD-3-Clause-speexdsp.txt.

#include "echo_suppressor.h"

#include "allocator.h"
#include "flush.h"
#include "voice_dsp.h"

#include <math.h>
#include <string.h>

#define PI_D 3.14159265358979323846
// The block's length the measured constants were set for, in seconds.
#define MEASURED_BLOCK (128.0 / 16000.0)
// The bands below 8 kHz, and the a priori SNR's floor.
#define SPEECH_BANDS 24u
#define XI_MIN       0.003162
// The echo floor at the frame probability's two ends, in dB.
#define ECHO_FLOOR_QUIET  (-40.0)
#define ECHO_FLOOR_SPEECH (-15.0)

static double Bark(double hz)
{
    return 13.0 * atan(0.00076 * hz) + 3.5 * atan((hz / 7500.0) * (hz / 7500.0));
}

// The bands: 24 to 8 kHz, as many more of their width to the Nyquist.
static uint32_t BandsOf(double sampleRate)
{
    uint32_t bands = (uint32_t)ceil(Bark(sampleRate / 2.0) / Bark(8000.0) * SPEECH_BANDS - 1e-9);
    return bands > SPEECH_BANDS ? bands : SPEECH_BANDS;
}

// The suppressor's sizes, and each array's place in its block: each
// array a part of its own, so that under AddressSanitizer a read past
// one lands in a poisoned gap.
typedef struct Places
{
    uint32_t bins;
    uint32_t bands;
    maudLayout layout;
    size_t residual, noise, lastSpeech, power, interference, posterior, prior, zeta, sum;
    size_t share, floorRatio, presence, lsaGain, gain;
    size_t window, lastOutput, lastEcho, tail, frame, spectrum, echoSpectrum;
    size_t perBand, band;
} Places;

static size_t Doubles(maudLayout* layout, size_t count)
{
    return maudLayoutAdd(layout, count, sizeof(double), alignof(double));
}

static size_t Floats(maudLayout* layout, size_t count)
{
    return maudLayoutAdd(layout, count, sizeof(float), alignof(float));
}

static Places PlacesOf(uint32_t block, double sampleRate)
{
    Places p = {.bins = block + 1, .bands = BandsOf(sampleRate)};
    maudLayout* l = &p.layout;
    size_t n = block;
    p.residual = Doubles(l, p.bins);
    p.noise = Doubles(l, p.bins);
    p.lastSpeech = Doubles(l, p.bins);
    p.power = Doubles(l, p.bins);
    p.interference = Doubles(l, p.bins);
    p.posterior = Doubles(l, p.bins);
    p.prior = Doubles(l, p.bins);
    p.zeta = Doubles(l, p.bands);
    p.sum = Doubles(l, p.bands);
    p.share = Floats(l, p.bins);
    p.floorRatio = Floats(l, p.bins);
    p.presence = Floats(l, p.bins);
    p.lsaGain = Floats(l, p.bins);
    p.gain = Floats(l, p.bins);
    // The window, the last blocks, the tail, a frame followed by the
    // transform's scratch, and two spectra.
    p.window = Floats(l, 2 * n);
    p.lastOutput = Floats(l, n);
    p.lastEcho = Floats(l, n);
    p.tail = Floats(l, n);
    p.frame = Floats(l, 2 * n + maudRealFftScratchFloats(2 * (uint32_t)n));
    p.spectrum = Floats(l, 2 * (size_t)p.bins);
    p.echoSpectrum = Floats(l, 2 * (size_t)p.bins);
    p.perBand = maudLayoutAdd(l, p.bands, sizeof(uint32_t), alignof(uint32_t));
    p.band = maudLayoutAdd(l, p.bins, sizeof(uint16_t), alignof(uint16_t));
    return p;
}

size_t maudEchoSuppressorBytes(uint32_t block, double sampleRate)
{
    Places p = PlacesOf(block, sampleRate);
    return p.layout.overflow ? 0 : p.layout.size;
}

// Each bin's band, and the bins per band.
static void Bands(maudEchoSuppressor* s, double sampleRate)
{
    double top = Bark(8000.0);
    memset(s->perBand, 0, s->bands * sizeof(uint32_t));
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        double hz = (double)k * sampleRate / (2.0 * s->block);
        double at = floor(Bark(hz) / top * SPEECH_BANDS);
        uint32_t b = (uint32_t)fmin((double)(s->bands - 1), at);
        s->band[k] = (uint16_t)b;
        s->perBand[b] += 1;
    }
}

void maudInitEchoSuppressor(maudEchoSuppressor* suppressor, uint32_t block, double sampleRate,
                            double floorDb, const maudRealFft* fft, void* memory)
{
    Places p = PlacesOf(block, sampleRate);
    unsigned char* m = memory;
    maudLayoutPoison(&p.layout, m);
    double scale = ((double)block / sampleRate) / MEASURED_BLOCK;
    size_t n = block;
    *suppressor = (maudEchoSuppressor){
        .block = block,
        .bins = p.bins,
        .bands = p.bands,
        .speechBands = SPEECH_BANDS,
        .perBand = (uint32_t*)(m + p.perBand),
        .band = (uint16_t*)(m + p.band),
        .fft = fft,
        .window = (float*)(m + p.window),
        .lastOutput = (float*)(m + p.lastOutput),
        .lastEcho = (float*)(m + p.lastEcho),
        .tail = (float*)(m + p.tail),
        .frame = (float*)(m + p.frame),
        .spectrum = (float*)(m + p.spectrum),
        .echoSpectrum = (float*)(m + p.echoSpectrum),
        .residual = (double*)(m + p.residual),
        .noise = (double*)(m + p.noise),
        .lastSpeech = (double*)(m + p.lastSpeech),
        .power = (double*)(m + p.power),
        .interference = (double*)(m + p.interference),
        .posterior = (double*)(m + p.posterior),
        .prior = (double*)(m + p.prior),
        .zeta = (double*)(m + p.zeta),
        .sum = (double*)(m + p.sum),
        .share = (float*)(m + p.share),
        .floorRatio = (float*)(m + p.floorRatio),
        .presence = (float*)(m + p.presence),
        .lsaGain = (float*)(m + p.lsaGain),
        .gain = (float*)(m + p.gain),
        .noiseFloor = pow(10.0, floorDb / 10.0),
        .echoFloorQuiet = pow(10.0, ECHO_FLOOR_QUIET / 10.0),
        .echoFloorSpeech = pow(10.0, ECHO_FLOOR_SPEECH / 10.0),
        .residualDecay = pow(0.9, scale),
        .zetaKeep = pow(0.7, scale),
        .speechKeep = pow(0.2, scale),
        .noiseKeep = pow(0.7, scale),
    };
    for (uint32_t i = 0; i < 2 * block; ++i)
    {
        suppressor->window[i] = (float)sin(PI_D * ((double)i + 0.5) / (2.0 * block));
    }
    memset(suppressor->lastOutput, 0, n * sizeof(float));
    memset(suppressor->lastEcho, 0, n * sizeof(float));
    memset(suppressor->tail, 0, n * sizeof(float));
    double* zeroed[] = {suppressor->residual, suppressor->noise,        suppressor->lastSpeech,
                        suppressor->power,    suppressor->interference, suppressor->posterior,
                        suppressor->prior};
    for (size_t i = 0; i < sizeof(zeroed) / sizeof(zeroed[0]); ++i)
    {
        memset(zeroed[i], 0, p.bins * sizeof(double));
    }
    memset(suppressor->zeta, 0, p.bands * sizeof(double));
    memset(suppressor->sum, 0, p.bands * sizeof(double));
    float* zeroedFloats[] = {suppressor->share, suppressor->floorRatio, suppressor->presence,
                             suppressor->lsaGain, suppressor->gain};
    for (size_t i = 0; i < sizeof(zeroedFloats) / sizeof(zeroedFloats[0]); ++i)
    {
        memset(zeroedFloats[i], 0, p.bins * sizeof(float));
    }
    Bands(suppressor, sampleRate);
}

// A frame's windowed spectrum: the last block, then this one.
static void Analyse(maudEchoSuppressor* s, const float* last, const float* now, float* spectrum)
{
    for (uint32_t i = 0; i < s->block; ++i)
    {
        s->frame[i] = last[i] * s->window[i];
        s->frame[s->block + i] = now[i] * s->window[s->block + i];
    }
    maudForwardRealFft(s->fft, s->frame, spectrum, s->frame + 2 * (size_t)s->block);
}

// Per bin: the power, the residual echo, the interference and the SNRs;
// the first frame sets the noise to its power.
static void Measure(maudEchoSuppressor* s, const float* bandLeak, uint32_t bandBins)
{
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        const float* e = s->spectrum + 2 * k;
        const float* y = s->echoSpectrum + 2 * k;
        double e2 = (double)e[0] * (double)e[0] + (double)e[1] * (double)e[1];
        double y2 = (double)y[0] * (double)y[0] + (double)y[1] * (double)y[1];
        double leak = (double)bandLeak[k / bandBins];
        s->residual[k] = maudFlushDouble(fmax(leak * y2, s->residualDecay * s->residual[k]));
        if (!s->started)
        {
            s->noise[k] = e2;
            s->lastSpeech[k] = e2;
        }
        double lambda = s->noise[k] + s->residual[k] + 1e-20;
        double gamma = e2 / lambda;
        double old = s->lastSpeech[k];
        double share = old / (old + lambda);
        double weight = 0.1 + 0.89 * share * share;
        s->power[k] = e2;
        s->interference[k] = lambda;
        s->posterior[k] = gamma;
        s->prior[k] = fmax(weight * fmax(gamma - 1.0, 0.0) + (1.0 - weight) * old / lambda, XI_MIN);
    }
}

// The bands' smoothed a priori SNRs, and the frame's probability of
// speech from those below 8 kHz.
static void Frame(maudEchoSuppressor* s)
{
    memset(s->sum, 0, s->bands * sizeof(double));
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        s->sum[s->band[k]] += s->prior[k];
    }
    double mean = 0.0;
    uint32_t counted = 0;
    for (uint32_t b = 0; b < s->bands; ++b)
    {
        if (s->perBand[b] == 0)
        {
            continue;
        }
        double now = s->sum[b] / s->perBand[b];
        s->zeta[b] = s->started ? s->zetaKeep * s->zeta[b] + (1.0 - s->zetaKeep) * now : now;
        if (b < s->speechBands)
        {
            mean += s->zeta[b];
            counted += 1;
        }
    }
    mean /= counted > 0 ? counted : 1;
    s->frameProbability = 0.1 + 0.9 / (1.0 + 0.15 / (mean + 1e-12));
    // Each bin's share of the presence, from its band's.
    for (uint32_t b = 0; b < s->bands; ++b)
    {
        s->sum[b] = 0.199 + 0.8 / (1.0 + 0.15 / (s->zeta[b] + 1e-12));
    }
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        s->share[k] = (float)s->sum[s->band[k]];
    }
}

// Each bin's floor as a power ratio: the noise's and the echo's floors
// weighed by their powers. In double, as the powers are.
static void Floors(maudEchoSuppressor* s, double echoFloor)
{
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        double noise = s->noise[k];
        double echo = s->residual[k];
        double ratio = (s->noiseFloor * noise + echoFloor * echo) / (noise + echo + 1e-20);
        s->floorRatio[k] = (float)ratio;
    }
}

// Every bin's presence and gains from its SNRs, scale-free ratios: one
// loop of float with no branch and no call, so that it vectorizes, its
// exponentials and logarithms voice_dsp.h's (each within 2 ulp, the log
// gain within 2e-5 of binary64). The SNRs are held to 1e30 on the way
// into float, and the gain's logarithm between ln 1e-30 and 0, as the
// floor's. e^-v's exponent is held to 87, where e^-87 = 1.65e-38 is
// still a normal float, just above the smallest: for v past 87 the
// presence takes e^-87 for e^-v, a term of q / (1 - q) (1 + xi) e^-87
// at most. With q at most 1 - 0.1 * 0.199 (the least frame probability
// times the least share), q / (1 - q) <= 49.3, and with xi held to
// 1e30, that moves the presence by under 1e-6, and the gain's logarithm
// by under 7e-5 (0.0006 dB).
static void Gains(maudEchoSuppressor* s)
{
    const float present = (float)s->frameProbability;
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        double heldPrior = s->prior[k] < 1e30 ? s->prior[k] : 1e30;
        double heldPosterior = s->posterior[k] < 1e30 ? s->posterior[k] : 1e30;
        float xi = (float)heldPrior;
        float v = (float)heldPosterior * xi / (1.0f + xi);
        float q = 1.0f - present * s->share[k];
        q = q > 1e-6f ? q : 1e-6f;
        q = q < 1.0f - 1e-6f ? q : 1.0f - 1e-6f;
        float fade = maudVoiceExp(-(v < 87.0f ? v : 87.0f));
        float p = 1.0f / (1.0f + q / (1.0f - q) * (1.0f + xi) * fade);
        float logGain = maudLogLsaGain(xi, v);
        logGain = logGain < 0.0f ? logGain : 0.0f;
        logGain = logGain > -69.0775528f ? logGain : -69.0775528f;
        float floorGain = sqrtf(s->floorRatio[k]);
        float logFloor = maudVoiceLog(floorGain > 1e-30f ? floorGain : 1e-30f);
        // gain^p floor^(1 - p), in one exponential.
        float g = maudVoiceExp(p * logGain + (1.0f - p) * logFloor);
        g = g > floorGain ? g : floorGain;
        s->presence[k] = p;
        s->lsaGain[k] = maudVoiceExp(logGain);
        s->gain[k] = g < 1.0f ? g : 1.0f;
    }
}

// The last speech level's and the noise's update, in double as the
// powers are.
static void Track(maudEchoSuppressor* s)
{
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        double gain = (double)s->lsaGain[k];
        double p = (double)s->presence[k];
        double e2 = s->power[k];
        s->lastSpeech[k] = maudFlushDouble(s->speechKeep * s->lastSpeech[k] +
                                           (1.0 - s->speechKeep) * gain * gain * e2);
        double noise = s->noise[k];
        double expected = (1.0 - p) * fmax(e2 - s->residual[k], 0.0) + p * noise;
        // Floored rather than flushed: while echo alone plays it decays
        // geometrically, and the SNRs add only 1e-20 to it.
        s->noise[k] = fmax(s->noiseKeep * noise + (1.0 - s->noiseKeep) * expected, MAUD_TINY);
    }
}

void maudRunEchoSuppressor(maudEchoSuppressor* s, const float* output, const float* echo,
                           const float* bandLeak, uint32_t bandBins, float* out)
{
    uint32_t n = s->block;
    if (!s->primed)
    {
        // A frame takes two blocks: the first block out is silence.
        memcpy(s->lastOutput, output, n * sizeof(float));
        memcpy(s->lastEcho, echo, n * sizeof(float));
        memset(out, 0, n * sizeof(float));
        s->primed = true;
        return;
    }
    Analyse(s, s->lastOutput, output, s->spectrum);
    Analyse(s, s->lastEcho, echo, s->echoSpectrum);
    memcpy(s->lastOutput, output, n * sizeof(float));
    memcpy(s->lastEcho, echo, n * sizeof(float));
    Measure(s, bandLeak, bandBins);
    Frame(s);
    double p = s->frameProbability;
    double echoFloor = pow(10.0, ((1.0 - p) * ECHO_FLOOR_QUIET + p * ECHO_FLOOR_SPEECH) / 10.0);
    Floors(s, echoFloor);
    Gains(s);
    Track(s);
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        s->spectrum[2 * k] *= s->gain[k];
        s->spectrum[2 * k + 1] *= s->gain[k];
    }
    s->started = true;
    maudInverseRealFft(s->fft, s->spectrum, s->frame, s->frame + 2 * (size_t)s->block);
    for (uint32_t i = 0; i < n; ++i)
    {
        out[i] = s->tail[i] + s->frame[i] * s->window[i];
        s->tail[i] = s->frame[n + i] * s->window[n + i];
    }
}
