// SPDX-License-Identifier: MIT AND LicenseRef-Cephes
// Copyright (c) 2026 Sirac Ozmen
// Copyright 1984, 1987, 1989 by Stephen L. Moshier (Cephes)
//
// Small pieces of the voice processors: biquad filters and levels.
//
// Altered from the Cephes Math Library's expf.c.
// Theirs: the polynomial of maudVoiceExp, and ln 2 in two parts.
// Ours: everything else.
// Their license is in LICENSES/LicenseRef-Cephes.txt.

#ifndef MAUL_AUDIO_SRC_VOICE_DSP_H
#define MAUL_AUDIO_SRC_VOICE_DSP_H

#include "flush.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// A second-order section in transposed direct form II.
typedef struct maudBiquad
{
    float b0;
    float b1;
    float b2;
    float a1;
    float a2;
    float z1;
    float z2;
} maudBiquad;

// A Butterworth high-pass at frequency hertz (RBJ's cookbook).
void maudDesignHighPass(maudBiquad* filter, double frequency, double sampleRate);

// A band-pass from low to high hertz, 0 dB at its centre, the geometric
// mean of the edges (RBJ's cookbook, constant peak gain).
void maudDesignBandPass(maudBiquad* filter, double low, double high, double sampleRate);

static inline float maudFilter(maudBiquad* filter, float in)
{
    float out = filter->b0 * in + filter->z1;
    filter->z1 = filter->b1 * in - filter->a1 * out + filter->z2;
    filter->z2 = filter->b2 * in - filter->a2 * out;
    return out;
}

// The smallest biquad state kept, checked once a 10 ms frame rather than
// on each sample's dependency chain: within a frame the detector's
// filters' states fall by 2e-14 at most (their slowest poles' radius
// to the frame's length, at 8 to 96 kHz), so from 1e-20 they stay
// normal until the next check.
#define MAUD_BIQUAD_TINY 1e-20f

static inline void maudFlushBiquad(maudBiquad* filter)
{
    if (fabsf(filter->z1) < MAUD_BIQUAD_TINY && fabsf(filter->z2) < MAUD_BIQUAD_TINY)
    {
        filter->z1 = 0.0f;
        filter->z2 = 0.0f;
    }
}

// The level of a mean square, in dBFS, no lower than MAUD_FLOOR_DBFS.
float maudLevelDbfs(double meanSquare);

// Branch-free float elementary functions for the voice processors'
// per-frequency loops. They use only +, -, *, /, comparisons and bit
// moves, so a compiler can vectorize a loop of them, and every platform
// and vector width gets the same bits (the build forbids contraction).

static inline float maudBitsAsFloat(uint32_t bits)
{
    float x = 0.0f;
    memcpy(&x, &bits, sizeof(x));
    return x;
}

static inline uint32_t maudFloatBits(float x)
{
    uint32_t bits = 0;
    memcpy(&bits, &x, sizeof(bits));
    return bits;
}

// e^x within 2 ulp, x clamped to [-87, 88]: Cody and Waite's reduction
// by ln 2 in two parts and Cephes' expf polynomial. The power of two
// comes from rounding by the magic 1.5 * 2^23, whose bits then hold it.
static inline float maudVoiceExp(float x)
{
    const float magic = 12582912.0f;
    x = x < -87.0f ? -87.0f : x;
    x = x > 88.0f ? 88.0f : x;
    float t = x * 1.44269504088896341f + magic;
    float n = t - magic;
    float r = x - n * 0.693359375f;
    r = r - n * -2.12194440e-4f;
    float p = 1.9875691500e-4f;
    p = p * r + 1.3981999507e-3f;
    p = p * r + 8.3334519073e-3f;
    p = p * r + 4.1665795894e-2f;
    p = p * r + 1.6666665459e-1f;
    p = p * r + 5.0000001201e-1f;
    p = p * (r * r) + r + 1.0f;
    int32_t power = (int32_t)(maudFloatBits(t) - maudFloatBits(magic));
    return p * maudBitsAsFloat((uint32_t)(power + 127) << 23);
}

// ln x within 2 ulp for a positive normal x: the exponent's share, and
// the mantissa's, taken into [sqrt(1/2), sqrt(2)), as 2 atanh(s) with
// s = (m - 1) / (m + 1), |s| <= 0.172, by its series to s^9.
static inline float maudVoiceLog(float x)
{
    uint32_t bits = maudFloatBits(x);
    float exponent = (float)((int32_t)(bits >> 23) - 127);
    float m = maudBitsAsFloat((bits & 0x007fffffu) | 0x3f800000u);
    bool high = m > 1.41421356f;
    m = high ? m * 0.5f : m;
    exponent = high ? exponent + 1.0f : exponent;
    float s = (m - 1.0f) / (m + 1.0f);
    float z = s * s;
    float series = 1.0f / 9.0f;
    series = series * z + 1.0f / 7.0f;
    series = series * z + 0.2f;
    series = series * z + 1.0f / 3.0f;
    series = series * z + 1.0f;
    return 2.0f * s * series + exponent * 0.693145751953125f + exponent * 1.428606765330187e-6f;
}

// ln(xi / (1 + xi)) + E1(v) / 2 for xi > 0 and v = gamma xi / (1 + xi),
// the logarithm of OM-LSA's gain under speech, for v clamped to at least
// 1e-10. Below 1, E1(v) = -ln v + Abramowitz and Stegun's 5.1.53
// polynomial (within 2e-7), folded into one logarithm; from 1, their
// 5.1.56 rational times e^-v / v (within 5e-5 of E1, which is under
// 0.22 there).
static inline float maudLogLsaGain(float xi, float v)
{
    float w = xi / (1.0f + xi);
    v = v < 1e-10f ? 1e-10f : v;
    bool small = v < 1.0f;
    float polynomial = 1.07857e-3f;
    polynomial = polynomial * v - 9.76004e-3f;
    polynomial = polynomial * v + 5.519968e-2f;
    polynomial = polynomial * v - 0.24991055f;
    polynomial = polynomial * v + 0.99999193f;
    polynomial = polynomial * v - 0.57721566f;
    float large = v > 1e4f ? 1e4f : v;
    float rational = (large * large + 2.334733f * large + 0.250621f) /
                     (large * large + 3.330657f * large + 1.681534f);
    float tail = maudVoiceExp(-large) / large * rational;
    float logarithm = maudVoiceLog(small ? w * w / v : w);
    return small ? 0.5f * (logarithm + polynomial) : logarithm + 0.5f * tail;
}

// The level below which a frame counts as silence.
#define MAUD_FLOOR_DBFS (-100.0f)

#endif // MAUL_AUDIO_SRC_VOICE_DSP_H
