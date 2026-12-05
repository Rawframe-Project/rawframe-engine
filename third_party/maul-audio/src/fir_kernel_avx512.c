// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The FIR's kernel with AVX-512F (fir_kernel.h). Built only for x86-64,
// with AVX-512F's flags (CMakeLists.txt), and called only where
// cpu_avx512.h found them. It holds 128 outputs in eight 16-lane sums
// while every tap passes, then 64 in four, and leaves the rest to the
// AVX2 loops; each output adds its taps in order from its start value
// with no fused multiply-add, so its bits are the baseline's.

#include "cpu_avx512.h"
#include "fir_kernel.h"

#if defined(MAUD_HAS_AVX512)

#include <immintrin.h>

// count times 16 outputs from out, each tap in turn.
static inline void Sixteens(const float* restrict x, const float* restrict h, uint32_t taps,
                            float* restrict out, uint32_t count)
{
    __m512 acc[8];
    for (uint32_t j = 0; j < count; ++j)
    {
        acc[j] = _mm512_loadu_ps(out + 16 * j);
    }
    for (uint32_t k = 0; k < taps; ++k)
    {
        __m512 coefficient = _mm512_set1_ps(h[k]);
        const float* in = x - k;
        for (uint32_t j = 0; j < count; ++j)
        {
            acc[j] =
                _mm512_add_ps(acc[j], _mm512_mul_ps(coefficient, _mm512_loadu_ps(in + 16 * j)));
        }
    }
    for (uint32_t j = 0; j < count; ++j)
    {
        _mm512_storeu_ps(out + 16 * j, acc[j]);
    }
}

void maudFirAddAvx512(const float* restrict x, const float* restrict h, uint32_t taps,
                      float* restrict out, uint32_t frames)
{
    uint32_t n = 0;
    for (; n + 128 <= frames; n += 128)
    {
        Sixteens(x + n, h, taps, out + n, 8);
    }
    for (; n + 64 <= frames; n += 64)
    {
        Sixteens(x + n, h, taps, out + n, 4);
    }
    maudFirAddWith(x + n, h, taps, out + n, frames - n, true);
}

#endif
