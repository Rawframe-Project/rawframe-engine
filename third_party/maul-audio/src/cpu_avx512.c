// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The run-time AVX-512 test (cpu_avx512.h). Built without AVX-512's
// flags, so it runs on any x86-64 CPU. It keeps nothing: each answer is
// read from what the runtime or the operating system recorded at start.

#include "cpu_avx512.h"

#include "cpu_avx2.h"

#if (defined(__x86_64__) || defined(_M_X64)) && defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// Older SDKs lack the name; Windows versions that predate the flag
// answer false, and the AVX2 or baseline kernels run.
#ifndef PF_AVX512F_INSTRUCTIONS_AVAILABLE
#define PF_AVX512F_INSTRUCTIONS_AVAILABLE 41
#endif
#endif

bool maudCpuHasAvx512(void)
{
#if defined(MAUD_HAS_AVX512)
    return maudCpuRunsAvx512();
#else
    return false;
#endif
}

bool maudCpuRunsAvx512(void)
{
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(MAUL_AUDIO_SIMD_FORCE_SCALAR)
#if defined(_WIN32)
    // Set only where the kernel saves AVX-512's registers.
    return maudCpuRunsAvx2() && IsProcessorFeaturePresent(PF_AVX512F_INSTRUCTIONS_AVAILABLE) != 0;
#else
    // The runtime's record of cpuid and xgetbv: the CPU has the
    // instructions and the operating system saves their registers.
    return maudCpuRunsAvx2() && __builtin_cpu_supports("avx512f");
#endif
#else
    return false;
#endif
}
