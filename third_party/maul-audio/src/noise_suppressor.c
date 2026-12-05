// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The noise suppressor (maul-audio/voice.h). A high-pass filter first
// (a Butterworth biquad, as WebRTC's processing runs one ahead of its
// suppressor); then frames of 20 ms under a square-root Hann window,
// 10 ms apart, zero-padded to a power of two. The noise's spectrum
// follows Gerkmann and Hendriks' unbiased MMSE estimate under a speech
// presence probability with a fixed a priori SNR of 15 dB ("Unbiased
// MMSE-based noise power estimation with low complexity and low
// tracking delay", IEEE Trans. ASLP 20(4), 2012), which follows changing
// noise within tens of milliseconds where a minimum search takes a
// second. Each frequency's gain is Cohen's optimally
// modified log-spectral amplitude estimate under that probability
// ("Optimal speech enhancement under signal presence uncertainty using
// log-spectral amplitude estimator", IEEE SPL 9(4), 2002). The channels'
// mean power sets one gain per bin for all of them, so a stereo image
// keeps its place. The output lags the input by two hops, 20 ms: a
// hop's samples are whole only with the frame that reaches into the
// next hop, and in place each sample goes out as one comes in.

#include "allocator.h"
#include "flush.h"
#include "real_fft.h"
#include "voice_dsp.h"

#include "maul-audio/voice.h"

#include <math.h>
#include <string.h>

#define MIN_RATE      8000u
#define MAX_RATE      384000u
#define MIN_FLOOR_DB  (-40.0f)
#define MAX_FLOOR_DB  (-6.0f)
#define MIN_HIGH_PASS 20.0f
#define MAX_HIGH_PASS 400.0f
#define PI            3.14159265358979323846
// OM-LSA's decision-directed weight and a priori SNR floor (Cohen
// 2002); the noise estimate's a priori SNR under speech (15 dB), its
// smoothing per 10 ms and its stagnation guard (Gerkmann and Hendriks
// 2012; the smoothing measured for 10 ms hops).
#define ALPHA_XI    0.92
#define XI_MIN      0.003162
#define XI_SPEECH   31.622776601683793
#define ALPHA_NOISE 0.7
#define ALPHA_GUARD 0.9
#define GUARD       0.99

// A biquad's coefficients, in double, and one channel's state.
typedef struct Biquad
{
    double b0;
    double b1;
    double b2;
    double a1;
    double a2;
} Biquad;

typedef struct BiquadState
{
    double x1;
    double x2;
    double y1;
    double y2;
} BiquadState;

struct maudNoiseSuppressor
{
    maudAllocator allocator;
    uint32_t channels;
    // The hop (10 ms of frames), the transform's size and its bins.
    uint32_t hop;
    uint32_t size;
    uint32_t bins;
    // How far into the hop the stream is.
    uint32_t position;
    // The gain's floor and its logarithm.
    float floor;
    float logFloor;
    bool highPass;
    Biquad filter;
    uint64_t frames;
    maudRealFft fft;
    float* window;
    // Per channel: the high-pass filter's state, the last hop's input,
    // this hop's, the output ready to go and the synthesis tail to add
    // to the next.
    BiquadState* filterState;
    float* previous;
    float* pending;
    float* ready;
    float* tail;
    // Scratch: one channel's frame followed by the transform's scratch,
    // every channel's bins and the gains.
    float* frame;
    float* spectrum;
    float* gain;
    // Per bin: the mean power, the noise's estimate, the guard's
    // smoothed probability, OM-LSA's memory of the last frame, and this
    // frame's speech presence. In float, so that the loop over bins
    // vectorizes (voice_dsp.h's functions).
    float* power;
    float* noise;
    float* guard;
    float* lastGain;
    float* lastGamma;
    float* presence;
    float speech;
    float noiseDbfs;
    size_t bytes;
};

static uint32_t PowerOfTwo(uint32_t atLeast)
{
    uint32_t n = 4;
    while (n < atLeast)
    {
        n *= 2;
    }
    return n;
}

// Where each part of the object's one allocation starts: the object,
// the transform's tables, the filters' states, then each array a part
// of its own, so that under AddressSanitizer a read past one lands in a
// poisoned gap.
typedef struct Layout
{
    maudLayout layout;
    size_t fft;
    size_t filters;
    size_t floats[8];
    size_t bins[6];
} Layout;

static Layout LayoutOf(uint32_t channels, uint32_t hop, uint32_t size)
{
    size_t bins = size / 2 + 1;
    size_t perChannel = (size_t)channels * hop;
    Layout l = {0};
    (void)maudLayoutAdd(&l.layout, 1, sizeof(struct maudNoiseSuppressor),
                        alignof(struct maudNoiseSuppressor));
    l.fft = maudLayoutAdd(&l.layout, maudRealFftBytes(size), 1, alignof(double));
    l.filters = maudLayoutAdd(&l.layout, channels, sizeof(BiquadState), alignof(BiquadState));
    // The window, the previous, pending, ready and tail hops, the frame
    // and the transform's scratch, the spectra and the gain, as Place
    // hands them out.
    size_t counts[8] = {2 * (size_t)hop,
                        perChannel,
                        perChannel,
                        perChannel,
                        perChannel,
                        size + maudRealFftScratchFloats(size),
                        2 * (size_t)channels * bins,
                        bins};
    for (int i = 0; i < 8; ++i)
    {
        l.floats[i] = maudLayoutAdd(&l.layout, counts[i], sizeof(float), alignof(float));
    }
    for (int i = 0; i < 6; ++i)
    {
        l.bins[i] = maudLayoutAdd(&l.layout, bins, sizeof(float), alignof(float));
    }
    return l;
}

// A 2nd-order Butterworth high-pass (R. Bristow-Johnson's cookbook).
static Biquad HighPass(double hz, double rate)
{
    double w = 2.0 * PI * hz / rate;
    double alpha = sin(w) / (2.0 * 0.70710678118654752);
    double c = cos(w);
    double a0 = 1.0 + alpha;
    return (Biquad){(1.0 + c) / 2.0 / a0, -(1.0 + c) / a0, (1.0 + c) / 2.0 / a0, -2.0 * c / a0,
                    (1.0 - alpha) / a0};
}

MAUD_NODISCARD static bool DefValid(const maudNoiseSuppressorDef* def)
{
    return def->cookie == MAUD_NOISE_SUPPRESSOR_DEF_COOKIE && def->sampleRate >= MIN_RATE &&
           def->sampleRate <= MAX_RATE && def->sampleRate % 100 == 0 &&
           def->floorDb >= MIN_FLOOR_DB && def->floorDb <= MAX_FLOOR_DB &&
           (def->highPassHz == 0.0f ||
            (def->highPassHz >= MIN_HIGH_PASS && def->highPassHz <= MAX_HIGH_PASS)) &&
           maudGetLayoutChannelCount(def->layout) > 0 && maudIsAllocatorValid(&def->allocator);
}

static void Place(maudNoiseSuppressor* s, unsigned char* memory, const Layout* l)
{
    maudInitRealFft(&s->fft, s->size, memory + l->fft);
    s->filterState = (BiquadState*)(memory + l->filters);
    float** floats[8] = {&s->window, &s->previous, &s->pending,  &s->ready,
                         &s->tail,   &s->frame,    &s->spectrum, &s->gain};
    for (int i = 0; i < 8; ++i)
    {
        *floats[i] = (float*)(memory + l->floats[i]);
    }
    float** bins[6] = {&s->power, &s->noise, &s->guard, &s->lastGain, &s->lastGamma, &s->presence};
    for (int i = 0; i < 6; ++i)
    {
        *bins[i] = (float*)(memory + l->bins[i]);
    }
}

maudResult maudCreateNoiseSuppressor(const maudNoiseSuppressorDef* def,
                                     maudNoiseSuppressor** suppressorOut)
{
    if (suppressorOut != nullptr)
    {
        *suppressorOut = nullptr;
    }
    if (def != nullptr && def->cookie == MAUD_NOISE_SUPPRESSOR_DEF_COOKIE &&
        def->version != MAUD_ABI_VERSION)
    {
        return maud_errorVersion;
    }
    if (def == nullptr || suppressorOut == nullptr || !DefValid(def))
    {
        return maud_errorInvalid;
    }
    uint32_t channels = maudGetLayoutChannelCount(def->layout);
    uint32_t hop = def->sampleRate / 100;
    uint32_t size = PowerOfTwo(2 * hop);
    Layout l = LayoutOf(channels, hop, size);
    unsigned char* memory =
        l.layout.overflow ? nullptr : maudAllocate(&def->allocator, l.layout.size, alignof(double));
    if (memory == nullptr)
    {
        return maud_errorCapacity;
    }
    maudLayoutPoison(&l.layout, memory);
    maudNoiseSuppressor* s = (maudNoiseSuppressor*)memory;
    *s = (maudNoiseSuppressor){.allocator = def->allocator,
                               .channels = channels,
                               .hop = hop,
                               .size = size,
                               .bins = size / 2 + 1,
                               .floor = (float)pow(10.0, (double)def->floorDb / 20.0),
                               .highPass = def->highPassHz > 0.0f,
                               .bytes = l.layout.size,
                               .noiseDbfs = -120.0f};
    s->logFloor = (float)log((double)s->floor);
    if (s->highPass)
    {
        s->filter = HighPass((double)def->highPassHz, (double)def->sampleRate);
    }
    Place(s, memory, &l);
    memset(s->filterState, 0, channels * sizeof(BiquadState));
    size_t hops = (size_t)channels * hop * sizeof(float);
    memset(s->previous, 0, hops);
    memset(s->pending, 0, hops);
    memset(s->ready, 0, hops);
    memset(s->tail, 0, hops);
    // A periodic square-root Hann window: its squares at a hop's distance
    // add to one, so analysis and synthesis by it reconstruct exactly.
    for (uint32_t n = 0; n < 2 * hop; ++n)
    {
        s->window[n] = (float)sin(PI * ((double)n + 0.5) / (2.0 * hop));
    }
    *suppressorOut = s;
    return maud_success;
}

void maudDestroyNoiseSuppressor(maudNoiseSuppressor* suppressor)
{
    if (suppressor != nullptr)
    {
        maudAllocator allocator = suppressor->allocator;
        maudRelease(&allocator, suppressor, suppressor->bytes, alignof(double));
    }
}

// The sum of count floats in double, in four running sums (index mod 4)
// added at the end, so that the adds overlap instead of each waiting on
// the one before; the order is fixed, so the sum is too.
static double Sum(const float* values, uint32_t count)
{
    double part[4] = {0.0, 0.0, 0.0, 0.0};
    uint32_t k = 0;
    for (; k + 4 <= count; k += 4)
    {
        for (uint32_t j = 0; j < 4; ++j)
        {
            part[j] += (double)values[k + j];
        }
    }
    for (; k < count; ++k)
    {
        part[k % 4] += (double)values[k];
    }
    return (part[0] + part[1]) + (part[2] + part[3]);
}

// The frame's gains from its mean power, then the noise's update, bin
// by bin with no branch and no call, so that the loop vectorizes. Each
// bin's speech presence probability is guarded against stagnation; its
// gain is OM-LSA's under that probability, against the noise before
// this frame's update. The presences add up afterwards (Sum).
static void Gains(maudNoiseSuppressor* s)
{
    if (s->frames == 0)
    {
        for (uint32_t k = 0; k < s->bins; ++k)
        {
            s->noise[k] = s->power[k];
            s->guard[k] = 0.5f;
            s->lastGain[k] = 1.0f;
            s->lastGamma[k] = 1.0f;
        }
    }
    const float speechShare = (float)(XI_SPEECH / (1.0 + XI_SPEECH));
    const float speechPrior = (float)(1.0 + XI_SPEECH);
    const float floorGain = s->floor;
    const float logFloor = s->logFloor;
    float* power = s->power;
    float* noise = s->noise;
    float* guard = s->guard;
    float* lastGain = s->lastGain;
    float* lastGamma = s->lastGamma;
    float* presence = s->presence;
    float* gain = s->gain;
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        // Held to 1e15 (150 dB): a loud frame over a noise estimate at its
        // floor passes float's range, and gamma - 1 would then make xi
        // infinite and its gain not a number.
        float gamma = power[k] / (noise[k] + 1e-30f);
        gamma = gamma < 1e15f ? gamma : 1e15f;
        float ratio = gamma * speechShare;
        ratio = ratio > 80.0f ? 80.0f : ratio;
        float p = 1.0f / (1.0f + speechPrior * maudVoiceExp(-ratio));
        float guarded = (float)ALPHA_GUARD * guard[k] + (float)(1.0 - ALPHA_GUARD) * p;
        guard[k] = guarded;
        float capped = p < (float)GUARD ? p : (float)GUARD;
        p = guarded > (float)GUARD ? capped : p;
        float rise = gamma - 1.0f;
        rise = rise > 0.0f ? rise : 0.0f;
        float xi = (float)ALPHA_XI * lastGain[k] * lastGain[k] * lastGamma[k] +
                   (float)(1.0 - ALPHA_XI) * rise;
        xi = xi > (float)XI_MIN ? xi : (float)XI_MIN;
        float logGain = maudLogLsaGain(xi, gamma * xi / (1.0f + xi));
        logGain = logGain < 0.0f ? logGain : 0.0f;
        lastGain[k] = maudVoiceExp(logGain);
        lastGamma[k] = gamma;
        float g = maudVoiceExp(p * logGain + (1.0f - p) * logFloor);
        g = g > floorGain ? g : floorGain;
        gain[k] = g < 1.0f ? g : 1.0f;
        presence[k] = p;
        float expected = (1.0f - p) * power[k] + p * noise[k];
        float updated = (float)ALPHA_NOISE * noise[k] + (float)(1.0 - ALPHA_NOISE) * expected;
        noise[k] = updated > (float)MAUD_TINY ? updated : (float)MAUD_TINY;
    }
    s->speech = (float)(Sum(presence, s->bins) / s->bins);
}

// The noise's level in dBFS from its spectrum: Parseval over the
// window's energy (its squares add to the hop).
static float NoiseDbfs(const maudNoiseSuppressor* s)
{
    // The bins between the ends stand for two each.
    double ends = (double)s->noise[0] + (double)s->noise[s->bins - 1];
    double sum = 2.0 * Sum(s->noise, s->bins) - ends;
    double meanSquare = sum / ((double)s->size * (double)s->hop);
    return (float)fmax(10.0 * log10(meanSquare + 1e-12), -120.0);
}

// One channel's frame, windowed and transformed into its bins, its power
// added to the mean.
static void Analyse(maudNoiseSuppressor* s, uint32_t c)
{
    uint32_t hop = s->hop;
    const float* previous = s->previous + (size_t)c * hop;
    const float* pending = s->pending + (size_t)c * hop;
    for (uint32_t n = 0; n < hop; ++n)
    {
        s->frame[n] = previous[n] * s->window[n];
        s->frame[hop + n] = pending[n] * s->window[hop + n];
    }
    for (uint32_t n = 2 * hop; n < s->size; ++n)
    {
        s->frame[n] = 0.0f;
    }
    float* bins = s->spectrum + 2 * (size_t)c * s->bins;
    maudForwardRealFft(&s->fft, s->frame, bins, s->frame + s->size);
    // In double, since a bin of samples near 2^64 squares past float's
    // range; a channel's share is held to 1e36, so the mean of up to 12
    // channels, and the noise estimate that follows it, stay finite.
    double channels = (double)s->channels;
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        double re = (double)bins[2 * k];
        double im = (double)bins[2 * k + 1];
        double share = (re * re + im * im) / channels;
        s->power[k] += (float)(share < 1e36 ? share : 1e36);
    }
}

// One channel's bins under the gains, back to samples: the next hop of
// output and the tail for the one after.
static void Synthesise(maudNoiseSuppressor* s, uint32_t c)
{
    uint32_t hop = s->hop;
    float* bins = s->spectrum + 2 * (size_t)c * s->bins;
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        bins[2 * k] *= s->gain[k];
        bins[2 * k + 1] *= s->gain[k];
    }
    maudInverseRealFft(&s->fft, bins, s->frame, s->frame + s->size);
    float* ready = s->ready + (size_t)c * hop;
    float* tail = s->tail + (size_t)c * hop;
    for (uint32_t n = 0; n < hop; ++n)
    {
        ready[n] = tail[n] + s->frame[n] * s->window[n];
        tail[n] = s->frame[hop + n] * s->window[hop + n];
    }
    memcpy(s->previous + (size_t)c * hop, s->pending + (size_t)c * hop, hop * sizeof(float));
}

// A hop is complete: analyse every channel, find the gains, and
// synthesise the next hop of output.
static void Process(maudNoiseSuppressor* s)
{
    for (uint32_t k = 0; k < s->bins; ++k)
    {
        s->power[k] = 0.0f;
    }
    for (uint32_t c = 0; c < s->channels; ++c)
    {
        Analyse(s, c);
    }
    Gains(s);
    s->noiseDbfs = NoiseDbfs(s);
    for (uint32_t c = 0; c < s->channels; ++c)
    {
        Synthesise(s, c);
    }
    s->frames += 1;
}

// The high-pass over a run of one channel's samples (every stride-th of
// in) into out. Its state stays in locals for the run, and the last
// output's term comes last, so that from one output to the next is one
// multiplication, one subtraction and the flush; the rest of each sum
// is ready before.
static void Filter(const Biquad* f, BiquadState* z, const float* in, size_t stride, float* out,
                   uint32_t count)
{
    double x1 = z->x1;
    double x2 = z->x2;
    double y1 = z->y1;
    double y2 = z->y2;
    for (uint32_t i = 0; i < count; ++i)
    {
        double x = (double)in[i * stride];
        double y = maudFlushDouble(f->b0 * x + f->b1 * x1 + f->b2 * x2 - f->a2 * y2 - f->a1 * y1);
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        out[i] = (float)y;
    }
    *z = (BiquadState){x1, x2, y1, y2};
}

maudResult maudNoiseSuppressor_Suppress(maudNoiseSuppressor* suppressor, float* frames,
                                        uint32_t frameCount, maudNoiseState* stateOut)
{
    // Cleared first, so a failure leaves zero.
    if (stateOut != nullptr)
    {
        memset(stateOut, 0, sizeof(*stateOut));
    }
    if (suppressor == nullptr || (frames == nullptr && frameCount > 0))
    {
        return maud_errorInvalid;
    }
    maudNoiseSuppressor* s = suppressor;
    // A run at a time, up to the hop's end: each channel's input, filtered,
    // joins the pending hop, and the ready hop goes out in its place.
    uint32_t channels = s->channels;
    for (uint32_t done = 0; done < frameCount;)
    {
        uint32_t left = s->hop - s->position;
        uint32_t run = frameCount - done < left ? frameCount - done : left;
        float* block = frames + (size_t)done * channels;
        for (uint32_t c = 0; c < channels; ++c)
        {
            size_t at = (size_t)c * s->hop + s->position;
            float* pending = s->pending + at;
            const float* ready = s->ready + at;
            if (s->highPass)
            {
                Filter(&s->filter, &s->filterState[c], block + c, channels, pending, run);
            }
            else
            {
                for (uint32_t i = 0; i < run; ++i)
                {
                    pending[i] = block[(size_t)i * channels + c];
                }
            }
            for (uint32_t i = 0; i < run; ++i)
            {
                block[(size_t)i * channels + c] = ready[i];
            }
        }
        done += run;
        s->position += run;
        if (s->position == s->hop)
        {
            s->position = 0;
            Process(s);
        }
    }
    if (stateOut != nullptr)
    {
        *stateOut = (maudNoiseState){s->speech, s->noiseDbfs, s->frames};
    }
    return maud_success;
}
