// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The reverb network's loop with AVX2 (reverb_run.h): eight lanes for the
// lines' filters. Built only for x86-64, with AVX2's and FMA3's flags
// (CMakeLists.txt), and called only where cpu_avx2.h found them; it uses
// no MulAdd, so its bits are the baseline's.

#include "reverb_run.h"

#if defined(MAUD_HAS_AVX2)

void maudReverbRunAvx2(const maudReverbLines* r, const maudReverbBank* k, const float* in,
                       float* const* bed, uint32_t count)
{
    maudReverbRunWith(r, k, in, bed, count, true);
}

#endif
