// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The ramp mix's kernel with AVX2 (ramp_mix.h): eight lanes. Built only
// for x86-64, with AVX2's and FMA3's flags (CMakeLists.txt), and called
// only where cpu_avx2.h found them; it uses no MulAdd, so its bits are
// the baseline's.

#include "ramp_mix.h"

#if defined(MAUD_HAS_AVX2)

void maudRampMixAvx2(const maudRampTarget* targets, uint32_t count, const float* in,
                     const float* place, uint32_t first, uint32_t frames)
{
    maudRampMixChunk(targets, count, in, place, first, frames, true);
}

#endif
