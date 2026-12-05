// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The real FFT's stages for the build's baseline (four lanes), and the
// choice of kernels (real_fft_kernel.h) by cpu_avx2.h's test.

#include "real_fft_kernel.h"

#include "real_fft_stages.h"

static void Time(float* re, float* im, const float* wr, const float* wi, uint32_t m)
{
    for (uint32_t half = 4; half < m; half *= 2)
    {
        maudFftTimeStage(re, im, wr + half - 4, wi + half - 4, m, half, false);
    }
}

static void Frequency(float* re, float* im, const float* wr, const float* wi, uint32_t m)
{
    for (uint32_t half = m / 2; half >= 4; half /= 2)
    {
        maudFftFrequencyStage(re, im, wr + half - 4, wi + half - 4, m, half, false);
    }
}

const maudFftKernels maudFftKernelsBaseline = {"baseline", Time, Frequency};

const maudFftKernels* maudChooseFftKernels(void)
{
#if defined(MAUD_HAS_AVX2)
    if (maudCpuHasAvx2())
    {
        return &maudFftKernelsAvx2;
    }
#endif
    return &maudFftKernelsBaseline;
}
