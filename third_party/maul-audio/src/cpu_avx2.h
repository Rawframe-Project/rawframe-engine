// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Whether this CPU runs the library's AVX2 kernels. The family files
// (cpu.h, simd.h) are built for the baseline; a kernel built a second
// time with AVX2's and FMA3's flags (CMakeLists.txt's AVX2 sources) is
// chosen here at run time, on an x86-64 CPU and operating system that
// run both. No kernel uses a fused multiply-add, so the choice changes
// the speed and never the bits.

#ifndef MAUL_AUDIO_SRC_CPU_AVX2_H
#define MAUL_AUDIO_SRC_CPU_AVX2_H

#include "maul-audio/base.h"

#include <stdbool.h>

// MAUD_AVX2 comes from the build, only where the AVX2 sources get
// AVX2's flags.
#if defined(MAUD_AVX2) && (defined(__x86_64__) || defined(_M_X64))
#define MAUD_HAS_AVX2 1
#endif

// Whether the AVX2 kernels exist and this CPU runs them. It keeps no
// state and costs a load or two, so any thread may ask, the audio
// thread included, as often as every block.
MAUD_NODISCARD bool maudCpuHasAvx2(void);

// Whether this CPU and operating system run AVX2, whether or not this
// build has the kernels: maudCpuHasAvx2's test of the machine alone. The
// tests ask it, so that on such a machine a build that left the kernels
// out, or never chose them, fails.
MAUD_NODISCARD bool maudCpuRunsAvx2(void);

#endif // MAUL_AUDIO_SRC_CPU_AVX2_H
