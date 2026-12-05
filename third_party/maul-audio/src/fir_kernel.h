// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The direct-form FIR's loop (binaural_dsp.h's maudFirAdd), written once
// against simd.h and built per backend: by binaural_dsp.c for the
// build's baseline and by fir_kernel_avx2.c with AVX2, chosen at run
// time (cpu_avx2.h); fir_kernel_avx512.c runs wider blocks with
// AVX-512F (cpu_avx512.h) and these loops for its tail. A block of
// outputs is held in registers while every tap passes over it, so a tap
// does not load and store the outputs again: 64 outputs in eight 8-lane
// sums where wide, then 32 in four;
// 32 in eight 4-lane sums otherwise; then one at a time. However many
// lanes, each output adds its taps in order from its start value with
// no fused multiply-add, so every backend gives the scalar loop's bits.

#ifndef MAUL_AUDIO_SRC_FIR_KERNEL_H
#define MAUL_AUDIO_SRC_FIR_KERNEL_H

#include "cpu_avx2.h"
#include "cpu_avx512.h"
#include "simd.h"

#include <stdbool.h>
#include <stdint.h>

// A backend's maudFirAdd.
typedef void maudFirKernel(const float* restrict x, const float* restrict h, uint32_t taps,
                           float* restrict out, uint32_t frames);

extern maudFirKernel maudFirAddBaseline;
#if defined(MAUD_HAS_AVX2)
extern maudFirKernel maudFirAddAvx2;
#endif
#if defined(MAUD_HAS_AVX512)
extern maudFirKernel maudFirAddAvx512;
#endif

// 8 times 8 outputs from out, each tap in turn.
static inline void maudFirEightByEight(const float* restrict x, const float* restrict h,
                                       uint32_t taps, float* restrict out)
{
    maudf8 acc[8];
    for (uint32_t j = 0; j < 8; ++j)
    {
        acc[j] = maudF8Load(out + 8 * j);
    }
    for (uint32_t k = 0; k < taps; ++k)
    {
        maudf8 coefficient = maudF8Set1(h[k]);
        const float* in = x - k;
        for (uint32_t j = 0; j < 8; ++j)
        {
            acc[j] = maudF8Add(acc[j], maudF8Mul(coefficient, maudF8Load(in + 8 * j)));
        }
    }
    for (uint32_t j = 0; j < 8; ++j)
    {
        maudF8Store(out + 8 * j, acc[j]);
    }
}

// 4 times 8 outputs from out, each tap in turn.
static inline void maudFirFourByEight(const float* restrict x, const float* restrict h,
                                      uint32_t taps, float* restrict out)
{
    maudf8 acc[4];
    for (uint32_t j = 0; j < 4; ++j)
    {
        acc[j] = maudF8Load(out + 8 * j);
    }
    for (uint32_t k = 0; k < taps; ++k)
    {
        maudf8 coefficient = maudF8Set1(h[k]);
        const float* in = x - k;
        for (uint32_t j = 0; j < 4; ++j)
        {
            acc[j] = maudF8Add(acc[j], maudF8Mul(coefficient, maudF8Load(in + 8 * j)));
        }
    }
    for (uint32_t j = 0; j < 4; ++j)
    {
        maudF8Store(out + 8 * j, acc[j]);
    }
}

// 8 times 4 outputs from out, each tap in turn.
static inline void maudFirEightByFour(const float* restrict x, const float* restrict h,
                                      uint32_t taps, float* restrict out)
{
    maudf4 acc[8];
    for (uint32_t j = 0; j < 8; ++j)
    {
        acc[j] = maudF4Load(out + 4 * j);
    }
    for (uint32_t k = 0; k < taps; ++k)
    {
        float c = h[k];
        maudf4 coefficient = maudF4Set(c, c, c, c);
        const float* in = x - k;
        for (uint32_t j = 0; j < 8; ++j)
        {
            acc[j] = maudF4Add(acc[j], maudF4Mul(coefficient, maudF4Load(in + 4 * j)));
        }
    }
    for (uint32_t j = 0; j < 8; ++j)
    {
        maudF4Store(out + 4 * j, acc[j]);
    }
}

// The outputs from first to frames, one at a time, tap by tap.
static inline void maudFirOneByOne(const float* restrict x, const float* restrict h, uint32_t taps,
                                   float* restrict out, uint32_t first, uint32_t frames)
{
    for (uint32_t k = 0; k < taps; ++k)
    {
        float coefficient = h[k];
        const float* in = x - k;
        for (uint32_t i = first; i < frames; ++i)
        {
            out[i] += coefficient * in[i];
        }
    }
}

static inline void maudFirAddWith(const float* restrict x, const float* restrict h, uint32_t taps,
                                  float* restrict out, uint32_t frames, bool wide)
{
    uint32_t n = 0;
    if (wide)
    {
        for (; n + 64 <= frames; n += 64)
        {
            maudFirEightByEight(x + n, h, taps, out + n);
        }
        for (; n + 32 <= frames; n += 32)
        {
            maudFirFourByEight(x + n, h, taps, out + n);
        }
    }
    for (; n + 32 <= frames; n += 32)
    {
        maudFirEightByFour(x + n, h, taps, out + n);
    }
    maudFirOneByOne(x, h, taps, out, n, frames);
}

#endif // MAUL_AUDIO_SRC_FIR_KERNEL_H
