// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The FIR's kernel with AVX2 (fir_kernel.h). Built only for x86-64, with
// AVX2's and FMA3's flags (CMakeLists.txt), and called only where
// cpu_avx2.h found them; it uses no MulAdd, so its bits are the
// baseline's.

#include "fir_kernel.h"

#if defined(MAUD_HAS_AVX2)

void maudFirAddAvx2(const float* restrict x, const float* restrict h, uint32_t taps,
                    float* restrict out, uint32_t frames)
{
    maudFirAddWith(x, h, taps, out, frames, true);
}

#endif
