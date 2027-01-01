#ifndef KEST_MODE_H
#define KEST_MODE_H

#include <float.h>
#include <stdint.h>

// Whether the compiler has what GCC adds to C: the address of a label,
// attributes, `__builtin_*` and `__asm__`. Asked here and nowhere else, since
// clang-cl has all of it and does not define `__GNUC__`.
#if defined(__GNUC__) || defined(__clang__)
#define KEST_GNU_C 1
#else
#define KEST_GNU_C 0
#endif

// How the compiler works numbers out, held here for every file of Kest but
// `kest.c`, which works none out: `mem.h` includes this.
//
// Told that arithmetic may be fast, it answers other bits than the other engine
// and other machines do, and takes it that nothing is not a number.
#if defined(__FAST_MATH__) || defined(_M_FP_FAST) ||                           \
    (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__) ||                 \
    defined(__ASSOCIATIVE_MATH__) || defined(__RECIPROCAL_MATH__) ||           \
    defined(__NO_SIGNED_ZEROS__)
#error "build Kest without -ffast-math, any flag of its group or /fp:fast"
// Nor may it work a number out wider than it is, as the x87 of 32-bit x86 does:
// 16 is a half as itself and the rest as here.
#elif FLT_EVAL_METHOD != 0 && FLT_EVAL_METHOD != 16
#error "build Kest where a float is worked out as one: -msse2 -mfpmath=sse"
#endif

// And a multiply and an add stay two roundings. Where the processor has one
// instruction for both, which every arm64 has, a compiler left to itself uses
// it and rounds once.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

// How a thread works numbers out: which way it rounds, whether it turns what is
// under the smallest normal number into nought, and whether a division by
// nought traps. It is a register of the processor and the host's, and a library
// that wants speed may have changed it without a word. The profile is worked
// out in one mode: to the nearest, nothing flushed, nothing trapped. So a call
// from the host that works anything out takes that mode on, where it is not the
// one there is, and gives the host's back.
//
// A compiler does not know that arithmetic hangs on this register, and may move
// it past the two below where its answer is not written to memory. So what
// takes the mode on and gives it back does nothing else: it calls a function
// marked `KEST_IN_ONE_MODE`, whose body stays where the call is.
#if defined(_MSC_VER) && !defined(__clang__)
#define KEST_IN_ONE_MODE __declspec(noinline)
#else
#define KEST_IN_ONE_MODE __attribute__((noinline))
#endif

// Takes the profile's mode on, and says what the host's was.
uint32_t kest_mode_enter(void);

// And gives the host's back, from the profile's.
void kest_mode_leave(uint32_t host);

// The same for what the C library may round by beside that register. On x86 it
// is the older unit's own word, which `fesetround` sets as well. On x86-64 a
// program works nothing out there, so it is not taken on at every call but
// around a function of the host's that promised to be `deterministic`, which
// may ask the library for anything. On 32-bit x86 a whole number of sixty-four
// bits becomes a real there, by the host's word.
uint32_t kest_mode_library_enter(void);
void kest_mode_library_leave(uint32_t host);

#endif
