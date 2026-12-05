// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The real FFT's stages with AVX2 (real_fft_kernel.h): eight lanes, four
// for a stage of four. Built only for x86-64, with AVX2's and FMA3's
// flags (CMakeLists.txt), and called only where maudChooseFftKernels
// found them; no stage uses MulAdd, so its bits are the baseline's.

#include "real_fft_kernel.h"
#include "real_fft_stages.h"

#if defined(MAUD_HAS_AVX2)

static void Time(float* re, float* im, const float* wr, const float* wi, uint32_t m)
{
    for (uint32_t half = 4; half < m; half *= 2)
    {
        maudFftTimeStage(re, im, wr + half - 4, wi + half - 4, m, half, true);
    }
}

static void Frequency(float* re, float* im, const float* wr, const float* wi, uint32_t m)
{
    for (uint32_t half = m / 2; half >= 4; half /= 2)
    {
        maudFftFrequencyStage(re, im, wr + half - 4, wi + half - 4, m, half, true);
    }
}

const maudFftKernels maudFftKernelsAvx2 = {"avx2", Time, Frequency};

#endif
