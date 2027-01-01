// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The SIMD backend report and the CPU check (cpu.c), for the library's
// own sources. A library may also declare any of the three in its
// public header.

#ifndef MAUL_ANIM_SRC_CPU_H
#define MAUL_ANIM_SRC_CPU_H

#include "maul-anim/base.h"

#include <stdbool.h>

// The backend the library's vector code was built for: "avx2", "neon",
// "simd128" (WebAssembly) or "scalar". The string is static.
// NOLINTNEXTLINE(readability-redundant-declaration): base.h may declare it
const char* maniGetSimdBackend(void);

// Whether this CPU runs the built backend.
// NOLINTNEXTLINE(readability-redundant-declaration): base.h may declare it
MANI_NODISCARD bool maniIsCpuBackendSupported(void);

// The CPU check without a world: stores the backend's name in *backend
// when backend is not null and returns whether this CPU runs it (when it
// does not, the build should be configured scalar). Safe from any thread;
// it keeps no state.
// NOLINTNEXTLINE(readability-redundant-declaration): base.h may declare it
MANI_NODISCARD bool maniCheckCpu(const char** backend);

#endif
