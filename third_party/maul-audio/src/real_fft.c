// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The real FFT (real_fft.h). Forward: the samples as n / 2 complex
// values z[j] = x[2j] + i x[2j + 1], gathered in bit-reversed order
// into split real and imaginary arrays (the scratch) by the first two
// stages of decimation in time, which need no multiplication; the rest
// of the stages by vector kernels (real_fft_kernel.h); then the split:
// X[k] = (Z[k] + conj Z[m - k]) / 2 - i e^(-2 pi i k / n) (Z[k] -
// conj Z[m - k]) / 2, m = n / 2. Inverse: the split undone into the
// scratch, decimation in frequency (natural in, bit-reversed out) by the
// kernels down to groups of 8, and the last two stages scattered to the
// samples from their bit-reversed positions.

#include "real_fft.h"

#include "allocator.h"
#include "portable_math.h"
#include "real_fft_kernel.h"

#define PI_D 3.14159265358979323846

// The tables' places in the block, each a part of its own, so that
// under AddressSanitizer a read past one lands in a poisoned gap.
typedef struct Places
{
    maudLayout layout;
    size_t wr, wi, split, reverse;
} Places;

// The kernels' stages start at groups of 8: their twiddles take m - 4
// of each part (none below m = 8).
static size_t StageTwiddles(uint32_t m)
{
    return m >= 8 ? (size_t)m - 4 : 1;
}

static Places PlacesOf(uint32_t m)
{
    Places p = {0};
    p.wr = maudLayoutAdd(&p.layout, StageTwiddles(m), sizeof(float), alignof(float));
    p.wi = maudLayoutAdd(&p.layout, StageTwiddles(m), sizeof(float), alignof(float));
    p.split = maudLayoutAdd(&p.layout, (size_t)m * 2, sizeof(float), alignof(float));
    p.reverse = maudLayoutAdd(&p.layout, m, sizeof(uint32_t), alignof(uint32_t));
    return p;
}

size_t maudRealFftBytes(uint32_t size)
{
    return PlacesOf(size / 2).layout.size;
}

size_t maudRealFftScratchFloats(uint32_t size)
{
    return size;
}

void maudInitRealFft(maudRealFft* fft, uint32_t size, void* memory)
{
    uint32_t m = size / 2;
    Places p = PlacesOf(m);
    unsigned char* block = memory;
    maudLayoutPoison(&p.layout, block);
    fft->size = size;
    fft->wr = (float*)(block + p.wr);
    fft->wi = (float*)(block + p.wi);
    fft->split = (float*)(block + p.split);
    fft->reverse = (uint32_t*)(block + p.reverse);
    fft->kernels = maudChooseFftKernels();
    // Each stage's twiddles from groups of 8, in the order its
    // butterflies use them: e^(-2 pi i j / 2h), j < h.
    for (uint32_t half = 4; half < m; half *= 2)
    {
        for (uint32_t j = 0; j < half; ++j)
        {
            double sine;
            double cosine;
            maudSinCos(-PI_D * (double)j / (double)half, &sine, &cosine);
            fft->wr[half - 4 + j] = (float)cosine;
            fft->wi[half - 4 + j] = (float)sine;
        }
    }
    for (uint32_t k = 0; k < m; ++k)
    {
        double sine;
        double cosine;
        maudSinCos(-2.0 * PI_D * (double)k / (double)size, &sine, &cosine);
        fft->split[2 * k] = (float)cosine;
        fft->split[2 * k + 1] = (float)sine;
    }
    uint32_t bits = 0;
    while ((1u << bits) < m)
    {
        ++bits;
    }
    for (uint32_t k = 0; k < m; ++k)
    {
        uint32_t r = 0;
        for (uint32_t b = 0; b < bits; ++b)
        {
            r |= ((k >> b) & 1u) << (bits - 1 - b);
        }
        fft->reverse[k] = r;
    }
}

const char* maudRealFftBackend(const maudRealFft* fft)
{
    return fft->kernels->name;
}

// The input's complex values in bit-reversed order through the first
// two stages of decimation in time, whose twiddles are 1 and -i: four
// values at a time, a radix-4 butterfly with no multiplication.
static void Gather(const maudRealFft* fft, const float* in, float* re, float* im, uint32_t m)
{
    const uint32_t* r = fft->reverse;
    if (m == 2)
    {
        re[0] = in[0] + in[2];
        im[0] = in[1] + in[3];
        re[1] = in[0] - in[2];
        im[1] = in[1] - in[3];
        return;
    }
    for (uint32_t p = 0; p < m; p += 4)
    {
        float x0r = in[2 * r[p]], x0i = in[2 * r[p] + 1];
        float x1r = in[2 * r[p + 1]], x1i = in[2 * r[p + 1] + 1];
        float x2r = in[2 * r[p + 2]], x2i = in[2 * r[p + 2] + 1];
        float x3r = in[2 * r[p + 3]], x3i = in[2 * r[p + 3] + 1];
        float a0r = x0r + x1r, a0i = x0i + x1i;
        float a1r = x0r - x1r, a1i = x0i - x1i;
        float a2r = x2r + x3r, a2i = x2i + x3i;
        float a3r = x2r - x3r, a3i = x2i - x3i;
        // -i a3 = a3i - i a3r.
        re[p] = a0r + a2r;
        im[p] = a0i + a2i;
        re[p + 2] = a0r - a2r;
        im[p + 2] = a0i - a2i;
        re[p + 1] = a1r + a3i;
        im[p + 1] = a1i - a3r;
        re[p + 3] = a1r - a3i;
        im[p + 3] = a1i + a3r;
    }
}

// The last two stages of decimation in frequency, whose conjugated
// twiddles are 1 and i, scattered to the samples from their
// bit-reversed positions and divided by m.
static void Scatter(const maudRealFft* fft, const float* re, const float* im, float* out,
                    uint32_t m)
{
    const uint32_t* r = fft->reverse;
    float scale = 1.0f / (float)m;
    if (m == 2)
    {
        out[0] = (re[0] + re[1]) * scale;
        out[1] = (im[0] + im[1]) * scale;
        out[2] = (re[0] - re[1]) * scale;
        out[3] = (im[0] - im[1]) * scale;
        return;
    }
    for (uint32_t p = 0; p < m; p += 4)
    {
        float a0r = re[p] + re[p + 2], a0i = im[p] + im[p + 2];
        float a1r = re[p + 1] + re[p + 3], a1i = im[p + 1] + im[p + 3];
        float b2r = re[p] - re[p + 2], b2i = im[p] - im[p + 2];
        // i (x1 - x3).
        float b3r = im[p + 3] - im[p + 1], b3i = re[p + 1] - re[p + 3];
        float y[8] = {a0r + a1r, a0i + a1i, a0r - a1r, a0i - a1i,
                      b2r + b3r, b2i + b3i, b2r - b3r, b2i - b3i};
        for (uint32_t q = 0; q < 4; ++q)
        {
            out[2 * r[p + q]] = y[2 * q] * scale;
            out[2 * r[p + q] + 1] = y[2 * q + 1] * scale;
        }
    }
}

void maudForwardRealFft(const maudRealFft* fft, const float* in, float* bins, float* scratch)
{
    uint32_t m = fft->size / 2;
    float* re = scratch;
    float* im = scratch + m;
    Gather(fft, in, re, im, m);
    fft->kernels->time(re, im, fft->wr, fft->wi, m);
    // The split, k and m - k together; Z[m] is Z[0].
    bins[0] = re[0] + im[0];
    bins[1] = 0.0f;
    bins[2 * m] = re[0] - im[0];
    bins[2 * m + 1] = 0.0f;
    for (uint32_t k = 1; k <= m / 2; ++k)
    {
        float pr = re[k], pi = im[k];
        float qr = re[m - k], qi = im[m - k];
        float er = 0.5f * (pr + qr);
        float ei = 0.5f * (pi - qi);
        float oddR = 0.5f * (pi + qi);
        float oddI = -0.5f * (pr - qr);
        float wr = fft->split[2 * k];
        float wi = fft->split[2 * k + 1];
        float tr = wr * oddR - wi * oddI;
        float ti = wr * oddI + wi * oddR;
        // X[k] = E + W O; X[m - k] = conj(E - W O) with W for m - k.
        bins[2 * k] = er + tr;
        bins[2 * k + 1] = ei + ti;
        bins[2 * (m - k)] = er - tr;
        bins[2 * (m - k) + 1] = -(ei - ti);
    }
}

void maudInverseRealFft(const maudRealFft* fft, const float* bins, float* out, float* scratch)
{
    uint32_t m = fft->size / 2;
    float* re = scratch;
    float* im = scratch + m;
    // Undo the split: Z[k] = E + i O, E = (X[k] + conj X[m - k]) / 2,
    // O = (X[k] - conj X[m - k]) e^(2 pi i k / n) / 2.
    re[0] = 0.5f * (bins[0] + bins[2 * m]);
    im[0] = 0.5f * (bins[0] - bins[2 * m]);
    for (uint32_t k = 1; k <= m / 2; ++k)
    {
        const float* p = bins + 2 * k;
        const float* q = bins + 2 * (m - k);
        float er = 0.5f * (p[0] + q[0]);
        float ei = 0.5f * (p[1] - q[1]);
        float dr = 0.5f * (p[0] - q[0]);
        float di = 0.5f * (p[1] + q[1]);
        float wr = fft->split[2 * k];
        float wi = -fft->split[2 * k + 1];
        float oddR = dr * wr - di * wi;
        float oddI = dr * wi + di * wr;
        // Z[k] = E + i O; Z[m - k] = conj(E) + i conj(O).
        re[k] = er - oddI;
        im[k] = ei + oddR;
        re[m - k] = er + oddI;
        im[m - k] = -ei + oddR;
    }
    fft->kernels->frequency(re, im, fft->wr, fft->wi, m);
    Scatter(fft, re, im, out, m);
}
