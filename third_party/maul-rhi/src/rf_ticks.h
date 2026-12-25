// MEASURING, never merged.
#pragma once
#include <stdint.h>
#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
static inline uint64_t mrhiRfNow(void) { return __rdtsc(); }
#else
static inline uint64_t mrhiRfNow(void) { return 0; }
#endif
extern uint64_t mrhiRfTicks[24];
extern uint32_t mrhiRfCounts[24];
static inline void mrhiRfAdd(int at, uint64_t from) { mrhiRfTicks[at] += mrhiRfNow() - from; ++mrhiRfCounts[at]; }
