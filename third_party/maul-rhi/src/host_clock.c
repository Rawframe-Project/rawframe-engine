// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The host's monotonic clock (host_clock.h).

#include "host_clock.h"

#if defined(__APPLE__)
#include <mach/mach_time.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

uint64_t mrhiHostNs(void)
{
#if defined(__APPLE__)
    mach_timebase_info_data_t timebase;
    (void)mach_timebase_info(&timebase);
    return mach_absolute_time() * timebase.numer / timebase.denom;
#elif defined(_WIN32)
    LARGE_INTEGER count;
    LARGE_INTEGER frequency;
    (void)QueryPerformanceCounter(&count);
    (void)QueryPerformanceFrequency(&frequency);
    uint64_t ticks = (uint64_t)count.QuadPart;
    uint64_t perSecond = (uint64_t)frequency.QuadPart;
    return ticks / perSecond * UINT64_C(1000000000) +
           ticks % perSecond * UINT64_C(1000000000) / perSecond;
#else
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
#endif
}
