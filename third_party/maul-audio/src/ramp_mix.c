// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The ramp mix (ramp_mix.h): the baseline's kernel, the choice of
// kernel, and the chunks.

#include "ramp_mix.h"

#include "ramp.h"

void maudRampMixBaseline(const maudRampTarget* targets, uint32_t count, const float* in,
                         const float* place, uint32_t first, uint32_t frames)
{
    maudRampMixChunk(targets, count, in, place, first, frames, false);
}

static maudRampMixKernel* Kernel(void)
{
#if defined(MAUD_HAS_AVX2)
    if (maudCpuHasAvx2())
    {
        return maudRampMixAvx2;
    }
#endif
    return maudRampMixBaseline;
}

const char* maudRampMixBackend(void)
{
    return Kernel() == maudRampMixBaseline ? "baseline" : "avx2";
}

void maudMixRamps(const maudRampTarget* targets, uint32_t count, const float* in, uint32_t frames,
                  bool isSigned)
{
    maudRampMixKernel* kernel = Kernel();
    float place[MAUD_RAMP_MIX_CHUNK];
    for (uint32_t first = 0; first < frames; first += MAUD_RAMP_MIX_CHUNK)
    {
        uint32_t left = frames - first;
        uint32_t chunk = left < MAUD_RAMP_MIX_CHUNK ? left : MAUD_RAMP_MIX_CHUNK;
        for (uint32_t i = 0; i < chunk; ++i)
        {
            place[i] = maudFramePlace(first + i, isSigned);
        }
        kernel(targets, count, in + first, place, first, chunk);
    }
}
