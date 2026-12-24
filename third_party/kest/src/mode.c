#include "mode.h"

// What is read and written here are those bits alone. The marks a processor
// leaves in the same register of what has happened are left as they are.
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) ||             \
    defined(_M_IX86)

// MXCSR: flushing in bit 15, taking what is that small for nought in bit 6,
// the rounding in bits 13 and 14, and in bits 7 to 12 what does not trap.
#define MODE_ROUNDS 0xE040u
#define MODE_MASKS 0x1F80u
#define MODE_BITS (MODE_ROUNDS | MODE_MASKS)

#if defined(_MSC_VER) && !defined(__clang__)
#include <xmmintrin.h>
static uint32_t the_register(void) {
    return _mm_getcsr();
}
static void set_register(uint32_t value) {
    _mm_setcsr(value);
}
#else
static uint32_t the_register(void) {
    uint32_t value;
    __asm__ volatile("stmxcsr %0" : "=m"(value) : : "memory");
    return value;
}
static void set_register(uint32_t value) {
    __asm__ volatile("ldmxcsr %0" : : "m"(value) : "memory");
}
#endif

static uint32_t ours(uint32_t host) {
    return (host & ~MODE_ROUNDS) | MODE_MASKS;
}

#elif defined(__aarch64__) || defined(_M_ARM64)

// FPCR: flushing in bit 24, in bit 19 for halves and in bit 0 for what goes in,
// another handling of what is not a number in bits 1 and 25, the rounding in
// bits 22 and 23, and in bits 8 to 12 and 15 what traps.
#define MODE_BITS 0x03C89F03u

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MODE_FPCR ARM64_SYSREG(3, 3, 4, 4, 0)
static uint32_t the_register(void) {
    return (uint32_t)_ReadStatusReg(MODE_FPCR);
}
static void set_register(uint32_t value) {
    _WriteStatusReg(MODE_FPCR, (int64_t)value);
}
#else
static uint32_t the_register(void) {
    uint64_t value;
    __asm__ volatile("mrs %0, fpcr" : "=r"(value) : : "memory");
    return (uint32_t)value;
}
static void set_register(uint32_t value) {
    __asm__ volatile("msr fpcr, %0" : : "r"((uint64_t)value) : "memory");
}
#endif

static uint32_t ours(uint32_t host) {
    return host & ~MODE_BITS;
}

#else

// WebAssembly has one mode, which is this one. Of any other processor nothing
// is known here: its host keeps the thread in the mode a program starts in.
#define MODE_BITS 0u
static uint32_t the_register(void) {
    return 0;
}
static void set_register(uint32_t value) {
    (void)value;
}
static uint32_t ours(uint32_t host) {
    return host;
}

#endif

static void set_mode(uint32_t bits) {
    set_register((the_register() & ~MODE_BITS) | bits);
}

uint32_t kest_mode_enter(void) {
    uint32_t host = the_register() & MODE_BITS;
    if (ours(host) != host) {
        set_mode(ours(host));
    }
    return host;
}

void kest_mode_leave(uint32_t host) {
    if (ours(host) != host) {
        set_mode(host);
    }
}

// The control word of the x87: in bits 0 to 5 what does not trap, in 8 and 9
// how wide it works, in 10 and 11 the rounding. What the C libraries take for
// granted is no trap, the widest, and to the nearest. Not on Windows, whose
// library works in the other unit and keeps this one narrower.
#if (defined(__x86_64__) || defined(__i386__)) && !defined(_WIN32)

#define LIBRARY_BITS 0x0F3Fu
#define LIBRARY_OURS 0x033Fu
#define LIBRARY_TRAPS 0x003Fu

static uint32_t the_library(void) {
    uint16_t value;
    __asm__ volatile("fnstcw %0" : "=m"(value) : : "memory");
    return value;
}

static void set_library(uint32_t word) {
    uint16_t value = (uint16_t)word;
    __asm__ volatile("fldcw %0" : : "m"(value) : "memory");
}

uint32_t kest_mode_library_enter(void) {
    uint32_t host = the_library();
    if ((host & LIBRARY_BITS) != LIBRARY_OURS) {
        set_library((host & ~LIBRARY_BITS) | LIBRARY_OURS);
    }
    return host;
}

void kest_mode_library_leave(uint32_t host) {
    // Asked again, because a function of the host's may have changed it.
    if (the_library() == host) {
        return;
    }
    // This unit keeps what happened and traps on it as soon as it may, so the
    // marks of what the library did go before a host's traps come back.
    if ((host & LIBRARY_TRAPS) != LIBRARY_TRAPS) {
        __asm__ volatile("fnclex" : : : "memory");
    }
    set_library(host);
}

#else

uint32_t kest_mode_library_enter(void) {
    return 0;
}

void kest_mode_library_leave(uint32_t host) {
    (void)host;
}

#endif
