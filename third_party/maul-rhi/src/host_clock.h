// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The host's monotonic clock, the one present times and target times
// are given in: QueryPerformanceCounter on Windows, mach_absolute_time
// on Apple systems, CLOCK_MONOTONIC elsewhere.

#ifndef MAUL_RHI_SRC_HOST_CLOCK_H
#define MAUL_RHI_SRC_HOST_CLOCK_H

#include <stdint.h>

// The host's monotonic clock now, in nanoseconds.
uint64_t mrhiHostNs(void);

#endif // MAUL_RHI_SRC_HOST_CLOCK_H
