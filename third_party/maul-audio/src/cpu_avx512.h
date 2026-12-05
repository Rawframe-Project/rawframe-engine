// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Whether this CPU runs the library's AVX-512 kernels: a kernel built a
// further time with AVX-512F's flags (CMakeLists.txt's AVX-512 sources)
// is chosen here at run time, on an x86-64 CPU and operating system that
// run AVX-512F and AVX2 both. Like the AVX2 kernels, none uses a fused
// multiply-add, so the choice changes the speed and never the bits.

#ifndef MAUL_AUDIO_SRC_CPU_AVX512_H
#define MAUL_AUDIO_SRC_CPU_AVX512_H

#include "maul-audio/base.h"

#include <stdbool.h>

// MAUD_AVX512 comes from the build, only where the AVX-512 sources get
// AVX-512F's flags, which include AVX2's.
#if defined(MAUD_AVX512) && (defined(__x86_64__) || defined(_M_X64))
#define MAUD_HAS_AVX512 1
#endif

// Whether the AVX-512 kernels exist and this CPU runs them. It keeps no
// state and costs a load or two, so any thread may ask, the audio
// thread included, as often as every block.
MAUD_NODISCARD bool maudCpuHasAvx512(void);

// Whether this CPU and operating system run AVX-512F and AVX2, whether
// or not this build has the kernels: maudCpuHasAvx512's test of the
// machine alone, for the tests.
MAUD_NODISCARD bool maudCpuRunsAvx512(void);

#endif // MAUL_AUDIO_SRC_CPU_AVX512_H
