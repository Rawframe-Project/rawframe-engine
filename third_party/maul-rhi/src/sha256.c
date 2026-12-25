// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// SHA-256 as the Secure Hash Standard (FIPS 180) states it: 64-byte
// blocks, the message padded with a one bit, zeros and its length in
// bits. A game loads tens of megabytes of containers at its start, so the
// blocks go through the processor's own SHA-256 instructions where it has
// them: asked for at run time on x86-64 and on little-endian 64-bit ARM with
// Linux or Android, whose compilers build for processors without them, and
// given by the build's target on Apple's.

#include "sha256.h"

#include <string.h>

// ARM's instructions, given by the build's target or asked of the kernel.
// Big-endian ARM keeps the portable code, since nothing has run it there.
#if defined(__ARM_BIG_ENDIAN)
#define SHA_GIVEN 0
#define SHA_ASKED 0
#elif defined(__ARM_FEATURE_SHA2)
#define SHA_GIVEN 1
#define SHA_ASKED 0
#elif defined(__aarch64__) && defined(__linux__)
#define SHA_GIVEN 0
#define SHA_ASKED 1
#else
#define SHA_GIVEN 0
#define SHA_ASKED 0
#endif

#if defined(__x86_64__)
#include <cpuid.h>
#include <immintrin.h>
#elif SHA_GIVEN
#include <arm_neon.h>
#elif SHA_ASKED
#include <arm_neon.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#endif

static const uint32_t kRounds[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

static uint32_t Rotate(uint32_t value, int bits)
{
    return (value >> bits) | (value << (32 - bits));
}

// One round over the state's eight words, which stay where they are: the
// next round names them one place on.
static inline void Round(const uint32_t a, const uint32_t b, const uint32_t c, uint32_t* d,
                         const uint32_t e, const uint32_t f, const uint32_t g, uint32_t* h,
                         uint32_t mixed)
{
    uint32_t s1 = Rotate(e, 6) ^ Rotate(e, 11) ^ Rotate(e, 25);
    uint32_t first = *h + s1 + (g ^ (e & (f ^ g))) + mixed;
    uint32_t s0 = Rotate(a, 2) ^ Rotate(a, 13) ^ Rotate(a, 22);
    *d += first;
    *h = first + s0 + ((a & b) | (c & (a | b)));
}

// Mixes whole 64-byte blocks into the state.
static void Portable(uint32_t state[8], const uint8_t* data, size_t blocks)
{
    for (; blocks > 0; --blocks, data += 64)
    {
        uint32_t words[64];
        for (int i = 0; i < 16; ++i)
        {
            words[i] = (uint32_t)data[i * 4] << 24 | (uint32_t)data[i * 4 + 1] << 16 |
                       (uint32_t)data[i * 4 + 2] << 8 | (uint32_t)data[i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i)
        {
            uint32_t s0 =
                Rotate(words[i - 15], 7) ^ Rotate(words[i - 15], 18) ^ (words[i - 15] >> 3);
            uint32_t s1 =
                Rotate(words[i - 2], 17) ^ Rotate(words[i - 2], 19) ^ (words[i - 2] >> 10);
            words[i] = words[i - 16] + s0 + words[i - 7] + s1;
        }
        uint32_t a = state[0];
        uint32_t b = state[1];
        uint32_t c = state[2];
        uint32_t d = state[3];
        uint32_t e = state[4];
        uint32_t f = state[5];
        uint32_t g = state[6];
        uint32_t h = state[7];
        for (int i = 0; i < 64; i += 8)
        {
            Round(a, b, c, &d, e, f, g, &h, kRounds[i] + words[i]);
            Round(h, a, b, &c, d, e, f, &g, kRounds[i + 1] + words[i + 1]);
            Round(g, h, a, &b, c, d, e, &f, kRounds[i + 2] + words[i + 2]);
            Round(f, g, h, &a, b, c, d, &e, kRounds[i + 3] + words[i + 3]);
            Round(e, f, g, &h, a, b, c, &d, kRounds[i + 4] + words[i + 4]);
            Round(d, e, f, &g, h, a, b, &c, kRounds[i + 5] + words[i + 5]);
            Round(c, d, e, &f, g, h, a, &b, kRounds[i + 6] + words[i + 6]);
            Round(b, c, d, &e, f, g, h, &a, kRounds[i + 7] + words[i + 7]);
        }
        const uint32_t mixed[8] = {a, b, c, d, e, f, g, h};
        for (int i = 0; i < 8; ++i)
        {
            state[i] += mixed[i];
        }
    }
}

#if defined(__x86_64__)

bool mrhiSha256HasInstructions(void)
{
    unsigned a = 0;
    unsigned b = 0;
    unsigned c = 0;
    unsigned d = 0;
    if (__get_cpuid(1, &a, &b, &c, &d) == 0 || (c & bit_SSSE3) == 0 || (c & bit_SSE4_1) == 0)
    {
        return false;
    }
    return __get_cpuid_count(7, 0, &a, &b, &c, &d) != 0 && (b & bit_SHA) != 0;
}

// The same with the processor's SHA instructions, which hold the state as
// two halves, a b e f and c d g h, and make two rounds each.
__attribute__((target("sha,ssse3,sse4.1"))) static void Hardware(uint32_t state[8],
                                                                 const uint8_t* data, size_t blocks)
{
    const __m128i order = _mm_set_epi64x(0x0c0d0e0f08090a0b, 0x0405060700010203);
    __m128i low = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i*)state), 0xb1);
    __m128i high = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i*)(state + 4)), 0x1b);
    __m128i abef = _mm_alignr_epi8(low, high, 8);
    __m128i cdgh = _mm_blend_epi16(high, low, 0xf0);
    for (; blocks > 0; --blocks, data += 64)
    {
        const __m128i abefBefore = abef;
        const __m128i cdghBefore = cdgh;
        __m128i words[4];
        for (int i = 0; i < 16; ++i)
        {
            __m128i* now = &words[i % 4];
            if (i < 4)
            {
                *now = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(data + (size_t)i * 16)),
                                        order);
            }
            else
            {
                const __m128i last = words[(i + 3) % 4];
                const __m128i seventh = _mm_alignr_epi8(last, words[(i + 2) % 4], 4);
                *now = _mm_sha256msg2_epu32(
                    _mm_add_epi32(_mm_sha256msg1_epu32(*now, words[(i + 1) % 4]), seventh), last);
            }
            const __m128i mixed =
                _mm_add_epi32(*now, _mm_loadu_si128((const __m128i*)&kRounds[(size_t)i * 4]));
            cdgh = _mm_sha256rnds2_epu32(cdgh, abef, mixed);
            abef = _mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(mixed, 0x0e));
        }
        abef = _mm_add_epi32(abef, abefBefore);
        cdgh = _mm_add_epi32(cdgh, cdghBefore);
    }
    low = _mm_shuffle_epi32(abef, 0x1b);
    high = _mm_shuffle_epi32(cdgh, 0xb1);
    _mm_storeu_si128((__m128i*)state, _mm_blend_epi16(low, high, 0xf0));
    _mm_storeu_si128((__m128i*)(state + 4), _mm_alignr_epi8(high, low, 8));
}

#elif SHA_GIVEN || SHA_ASKED

#if SHA_GIVEN
#define SHA_TARGET
#else
#define SHA_TARGET __attribute__((target("+sha2")))
#endif

bool mrhiSha256HasInstructions(void)
{
#if SHA_GIVEN
    return true;
#else
    return (getauxval(AT_HWCAP) & HWCAP_SHA2) != 0;
#endif
}

// The same with the processor's SHA instructions, which make four rounds
// each.
SHA_TARGET static void Hardware(uint32_t state[8], const uint8_t* data, size_t blocks)
{
    uint32x4_t abcd = vld1q_u32(state);
    uint32x4_t efgh = vld1q_u32(state + 4);
    for (; blocks > 0; --blocks, data += 64)
    {
        const uint32x4_t abcdBefore = abcd;
        const uint32x4_t efghBefore = efgh;
        uint32x4_t words[4];
        for (int i = 0; i < 16; ++i)
        {
            uint32x4_t* now = &words[i % 4];
            *now = i < 4 ? vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + (size_t)i * 16)))
                         : vsha256su1q_u32(vsha256su0q_u32(*now, words[(i + 1) % 4]),
                                           words[(i + 2) % 4], words[(i + 3) % 4]);
            const uint32x4_t mixed = vaddq_u32(*now, vld1q_u32(&kRounds[(size_t)i * 4]));
            const uint32x4_t abcdNow = abcd;
            abcd = vsha256hq_u32(abcd, efgh, mixed);
            efgh = vsha256h2q_u32(efgh, abcdNow, mixed);
        }
        abcd = vaddq_u32(abcd, abcdBefore);
        efgh = vaddq_u32(efgh, efghBefore);
    }
    vst1q_u32(state, abcd);
    vst1q_u32(state + 4, efgh);
}

#else

bool mrhiSha256HasInstructions(void)
{
    return false;
}

static void Hardware(uint32_t state[8], const uint8_t* data, size_t blocks)
{
    Portable(state, data, blocks);
}

#endif

typedef void (*Blocks)(uint32_t state[8], const uint8_t* data, size_t blocks);

static void Digest(Blocks mix, const void* bytes, size_t length, uint8_t digestOut[32])
{
    uint32_t state[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                         0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    const uint8_t* data = bytes;
    size_t whole = length / 64;
    mix(state, data, whole);
    uint8_t tail[128] = {0};
    size_t rest = length - whole * 64;
    if (rest > 0)
    {
        memcpy(tail, data + whole * 64, rest);
    }
    tail[rest] = 0x80;
    size_t tailLength = rest < 56 ? 64 : 128;
    uint64_t bits = (uint64_t)length * 8;
    for (int i = 0; i < 8; ++i)
    {
        tail[tailLength - 1 - i] = (uint8_t)(bits >> (i * 8));
    }
    mix(state, tail, tailLength / 64);
    for (int i = 0; i < 8; ++i)
    {
        digestOut[i * 4] = (uint8_t)(state[i] >> 24);
        digestOut[i * 4 + 1] = (uint8_t)(state[i] >> 16);
        digestOut[i * 4 + 2] = (uint8_t)(state[i] >> 8);
        digestOut[i * 4 + 3] = (uint8_t)state[i];
    }
}

void mrhiSha256(const void* bytes, size_t length, uint8_t digestOut[32])
{
    Digest(mrhiSha256HasInstructions() ? Hardware : Portable, bytes, length, digestOut);
}

void mrhiSha256Portable(const void* bytes, size_t length, uint8_t digestOut[32])
{
    Digest(Portable, bytes, length, digestOut);
}
