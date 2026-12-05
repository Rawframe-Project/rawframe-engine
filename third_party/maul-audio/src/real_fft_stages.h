// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The real FFT's vector stages (real_fft.c), written once against
// simd.h's lane-wise Add, Sub and Mul and compiled per backend: by
// real_fft_kernel.c for the build's baseline (four lanes) and by
// real_fft_kernel_avx2.c with AVX2 (eight lanes, four for a stage of
// four). The complex values are split, real parts in one array and
// imaginary in another, so a butterfly needs no shuffle; and no stage
// uses MulAdd, so every backend gives the same bits as the scalar
// arithmetic each line spells.

#ifndef MAUL_AUDIO_SRC_REAL_FFT_STAGES_H
#define MAUL_AUDIO_SRC_REAL_FFT_STAGES_H

#include "simd.h"

#include <stdint.h>

// The butterflies of one decimation-in-time stage over half-groups of
// half (a multiple of 4) complex values: t = w b, b = a - t, a = a + t.
static inline void maudFftTimeStage(float* re, float* im, const float* wr, const float* wi,
                                    uint32_t m, uint32_t half, bool wide)
{
    for (uint32_t start = 0; start < m; start += 2 * half)
    {
        float* ar = re + start;
        float* ai = im + start;
        float* br = re + start + half;
        float* bi = im + start + half;
        uint32_t j = 0;
        if (wide)
        {
            for (; j + 8 <= half; j += 8)
            {
                maudf8 xr = maudF8Load(br + j);
                maudf8 xi = maudF8Load(bi + j);
                maudf8 cr = maudF8Load(wr + j);
                maudf8 ci = maudF8Load(wi + j);
                maudf8 tr = maudF8Sub(maudF8Mul(cr, xr), maudF8Mul(ci, xi));
                maudf8 ti = maudF8Add(maudF8Mul(cr, xi), maudF8Mul(ci, xr));
                maudf8 yr = maudF8Load(ar + j);
                maudf8 yi = maudF8Load(ai + j);
                maudF8Store(br + j, maudF8Sub(yr, tr));
                maudF8Store(bi + j, maudF8Sub(yi, ti));
                maudF8Store(ar + j, maudF8Add(yr, tr));
                maudF8Store(ai + j, maudF8Add(yi, ti));
            }
        }
        for (; j < half; j += 4)
        {
            maudf4 xr = maudF4Load(br + j);
            maudf4 xi = maudF4Load(bi + j);
            maudf4 cr = maudF4Load(wr + j);
            maudf4 ci = maudF4Load(wi + j);
            maudf4 tr = maudF4Sub(maudF4Mul(cr, xr), maudF4Mul(ci, xi));
            maudf4 ti = maudF4Add(maudF4Mul(cr, xi), maudF4Mul(ci, xr));
            maudf4 yr = maudF4Load(ar + j);
            maudf4 yi = maudF4Load(ai + j);
            maudF4Store(br + j, maudF4Sub(yr, tr));
            maudF4Store(bi + j, maudF4Sub(yi, ti));
            maudF4Store(ar + j, maudF4Add(yr, tr));
            maudF4Store(ai + j, maudF4Add(yi, ti));
        }
    }
}

// The butterflies of one decimation-in-frequency stage, the twiddles
// conjugated: d = a - b, a = a + b, b = d conj(w).
static inline void maudFftFrequencyStage(float* re, float* im, const float* wr, const float* wi,
                                         uint32_t m, uint32_t half, bool wide)
{
    for (uint32_t start = 0; start < m; start += 2 * half)
    {
        float* ar = re + start;
        float* ai = im + start;
        float* br = re + start + half;
        float* bi = im + start + half;
        uint32_t j = 0;
        if (wide)
        {
            for (; j + 8 <= half; j += 8)
            {
                maudf8 yr = maudF8Load(ar + j);
                maudf8 yi = maudF8Load(ai + j);
                maudf8 xr = maudF8Load(br + j);
                maudf8 xi = maudF8Load(bi + j);
                maudf8 dr = maudF8Sub(yr, xr);
                maudf8 di = maudF8Sub(yi, xi);
                maudF8Store(ar + j, maudF8Add(yr, xr));
                maudF8Store(ai + j, maudF8Add(yi, xi));
                maudf8 cr = maudF8Load(wr + j);
                maudf8 ci = maudF8Load(wi + j);
                maudF8Store(br + j, maudF8Add(maudF8Mul(cr, dr), maudF8Mul(ci, di)));
                maudF8Store(bi + j, maudF8Sub(maudF8Mul(cr, di), maudF8Mul(ci, dr)));
            }
        }
        for (; j < half; j += 4)
        {
            maudf4 yr = maudF4Load(ar + j);
            maudf4 yi = maudF4Load(ai + j);
            maudf4 xr = maudF4Load(br + j);
            maudf4 xi = maudF4Load(bi + j);
            maudf4 dr = maudF4Sub(yr, xr);
            maudf4 di = maudF4Sub(yi, xi);
            maudF4Store(ar + j, maudF4Add(yr, xr));
            maudF4Store(ai + j, maudF4Add(yi, xi));
            maudf4 cr = maudF4Load(wr + j);
            maudf4 ci = maudF4Load(wi + j);
            maudF4Store(br + j, maudF4Add(maudF4Mul(cr, dr), maudF4Mul(ci, di)));
            maudF4Store(bi + j, maudF4Sub(maudF4Mul(cr, di), maudF4Mul(ci, dr)));
        }
    }
}

#endif // MAUL_AUDIO_SRC_REAL_FFT_STAGES_H
