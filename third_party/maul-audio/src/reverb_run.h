// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The reverb network's sample loop (reverb.c), written once against
// simd.h and built per backend: by reverb.c for the build's baseline and
// by reverb_run_avx2.c with AVX2, chosen at run time (cpu_avx2.h). Each
// sample reads the 16 lines, runs each line's filters (across the lines:
// eight lanes where wide, four otherwise), adds the lines into the bed's
// four channels (across the channels, each summing its lines in order),
// mixes them by the Hadamard matrix (four lanes, its butterflies by
// exact shuffles and sign flips) and writes them back with the send.
// Every lane does the scalar loop's arithmetic in its order with no
// fused multiply-add, so every backend gives the same bits.

#ifndef MAUL_AUDIO_SRC_REVERB_RUN_H
#define MAUL_AUDIO_SRC_REVERB_RUN_H

#include "cpu_avx2.h"
#include "octave_eq.h"
#include "simd.h"

#include <stdbool.h>
#include <stdint.h>

#define MAUD_REVERB_LINES   16
#define MAUD_REVERB_FILTERS MAUD_OCTAVE_FILTERS
// The send enters line i negated where bit i is set: with one sign on
// every line the lines stay correlated, W sums them coherently and the
// directional channels carry a sixth of its energy rather than the
// diffuse third.
#define MAUD_REVERB_SEND_SIGNS 0x5A3Cu

// Every line's filters, structure of arrays so that lines vectorize.
typedef struct maudReverbBank
{
    float b0[MAUD_REVERB_FILTERS][MAUD_REVERB_LINES];
    float b1[MAUD_REVERB_FILTERS][MAUD_REVERB_LINES];
    float b2[MAUD_REVERB_FILTERS][MAUD_REVERB_LINES];
    float a1[MAUD_REVERB_FILTERS][MAUD_REVERB_LINES];
    float a2[MAUD_REVERB_FILTERS][MAUD_REVERB_LINES];
    float gain[MAUD_REVERB_LINES];
} maudReverbBank;

// A network's lines and filter states, as the loop changes them.
typedef struct maudReverbLines
{
    float* const* lines;
    uint32_t* positions;
    const uint32_t* lengths;
    float (*s1)[MAUD_REVERB_LINES];
    float (*s2)[MAUD_REVERB_LINES];
    // The bed's gains per line: W, Y, Z, X.
    const float (*encode)[MAUD_REVERB_LINES];
} maudReverbLines;

// A backend's loop: count samples of in through the network under bank
// k, each line's share added into the bed's four channels.
typedef void maudReverbRunKernel(const maudReverbLines* r, const maudReverbBank* k, const float* in,
                                 float* const* bed, uint32_t count);

extern maudReverbRunKernel maudReverbRunBaseline;
#if defined(MAUD_HAS_AVX2)
extern maudReverbRunKernel maudReverbRunAvx2;
#endif

// The loop for this CPU: the AVX2 kernel where the library built it and
// cpu_avx2.h finds AVX2, the baseline's otherwise, asked every call (the
// test is a load or two). The library's one entry, which tests call too.
void maudReverbRun(const maudReverbLines* r, const maudReverbBank* k, const float* in,
                   float* const* bed, uint32_t count);

// The kernel maudReverbRun runs on this CPU: "avx2" or "baseline".
const char* maudReverbRunBackend(void);

// The lines' filters at width w (4 or 8) on v in place, then their gains.
static inline void maudReverbFilter(const maudReverbLines* r, const maudReverbBank* k, float* v,
                                    bool wide)
{
    if (wide)
    {
        for (uint32_t g = 0; g < MAUD_REVERB_LINES; g += 8)
        {
            maudf8 x = maudF8Load(v + g);
            for (uint32_t f = 0; f < MAUD_REVERB_FILTERS; ++f)
            {
                maudf8 y =
                    maudF8Add(maudF8Mul(maudF8Load(k->b0[f] + g), x), maudF8Load(r->s1[f] + g));
                maudf8 s1 = maudF8Add(maudF8Sub(maudF8Mul(maudF8Load(k->b1[f] + g), x),
                                                maudF8Mul(maudF8Load(k->a1[f] + g), y)),
                                      maudF8Load(r->s2[f] + g));
                maudf8 s2 = maudF8Sub(maudF8Mul(maudF8Load(k->b2[f] + g), x),
                                      maudF8Mul(maudF8Load(k->a2[f] + g), y));
                maudF8Store(r->s1[f] + g, s1);
                maudF8Store(r->s2[f] + g, s2);
                x = y;
            }
            maudF8Store(v + g, maudF8Mul(x, maudF8Load(k->gain + g)));
        }
        return;
    }
    for (uint32_t g = 0; g < MAUD_REVERB_LINES; g += 4)
    {
        maudf4 x = maudF4Load(v + g);
        for (uint32_t f = 0; f < MAUD_REVERB_FILTERS; ++f)
        {
            maudf4 y = maudF4Add(maudF4Mul(maudF4Load(k->b0[f] + g), x), maudF4Load(r->s1[f] + g));
            maudf4 s1 = maudF4Add(maudF4Sub(maudF4Mul(maudF4Load(k->b1[f] + g), x),
                                            maudF4Mul(maudF4Load(k->a1[f] + g), y)),
                                  maudF4Load(r->s2[f] + g));
            maudf4 s2 = maudF4Sub(maudF4Mul(maudF4Load(k->b2[f] + g), x),
                                  maudF4Mul(maudF4Load(k->a2[f] + g), y));
            maudF4Store(r->s1[f] + g, s1);
            maudF4Store(r->s2[f] + g, s2);
            x = y;
        }
        maudF4Store(v + g, maudF4Mul(x, maudF4Load(k->gain + g)));
    }
}

// The four channels' sums of the lines, each line in order: encodeT
// holds line i's four gains at 4 i.
static inline maudf4 maudReverbEncode(const float* encodeT, const float* v)
{
    maudf4 sum = maudF4Set(0.0f, 0.0f, 0.0f, 0.0f);
    for (uint32_t i = 0; i < MAUD_REVERB_LINES; ++i)
    {
        maudf4 line = maudF4Set(v[i], v[i], v[i], v[i]);
        sum = maudF4Add(sum, maudF4Mul(maudF4Load(encodeT + 4 * i), line));
    }
    return sum;
}

// A butterfly within a vector: lanes a, b to a + b and a - b, the
// difference as a + (-b), which IEEE subtraction is.
static inline maudf4 maudReverbButterfly(maudf4 first, maudf4 second, maudf4 negate)
{
    return maudF4Add(first, maudF4Xor(second, negate));
}

// The 16-point Hadamard matrix on v in place, scaled by a quarter: the
// spans 1 and 2 within each four lines, 4 and 8 across them.
static inline void maudReverbMix(float* v)
{
    const maudf4 negateOdd = maudF4Set(0.0f, -0.0f, 0.0f, -0.0f);
    const maudf4 negateHigh = maudF4Set(0.0f, 0.0f, -0.0f, -0.0f);
    maudf4 h[4];
    for (uint32_t j = 0; j < 4; ++j)
    {
        maudf4 x = maudF4Load(v + 4 * j);
        x = maudReverbButterfly(MAUD_F4_SHUFFLE(x, 0, 0, 2, 2), MAUD_F4_SHUFFLE(x, 1, 1, 3, 3),
                                negateOdd);
        h[j] = maudReverbButterfly(MAUD_F4_SHUFFLE(x, 0, 1, 0, 1), MAUD_F4_SHUFFLE(x, 2, 3, 2, 3),
                                   negateHigh);
    }
    maudf4 a0 = maudF4Add(h[0], h[1]);
    maudf4 a1 = maudF4Sub(h[0], h[1]);
    maudf4 a2 = maudF4Add(h[2], h[3]);
    maudf4 a3 = maudF4Sub(h[2], h[3]);
    maudf4 quarter = maudF4Set(0.25f, 0.25f, 0.25f, 0.25f);
    maudF4Store(v, maudF4Mul(maudF4Add(a0, a2), quarter));
    maudF4Store(v + 4, maudF4Mul(maudF4Add(a1, a3), quarter));
    maudF4Store(v + 8, maudF4Mul(maudF4Sub(a0, a2), quarter));
    maudF4Store(v + 12, maudF4Mul(maudF4Sub(a1, a3), quarter));
}

static inline void maudReverbRunWith(const maudReverbLines* r, const maudReverbBank* k,
                                     const float* in, float* const* bed, uint32_t count, bool wide)
{
    float encodeT[4 * MAUD_REVERB_LINES];
    for (uint32_t i = 0; i < MAUD_REVERB_LINES; ++i)
    {
        for (uint32_t c = 0; c < 4; ++c)
        {
            encodeT[4 * i + c] = r->encode[c][i];
        }
    }
    for (uint32_t n = 0; n < count; ++n)
    {
        float v[MAUD_REVERB_LINES];
        for (uint32_t i = 0; i < MAUD_REVERB_LINES; ++i)
        {
            v[i] = r->lines[i][r->positions[i]];
        }
        maudReverbFilter(r, k, v, wide);
        float sums[4];
        maudF4Store(sums, maudReverbEncode(encodeT, v));
        for (uint32_t c = 0; c < 4; ++c)
        {
            bed[c][n] += sums[c];
        }
        maudReverbMix(v);
        float send = 0.25f * in[n];
        for (uint32_t i = 0; i < MAUD_REVERB_LINES; ++i)
        {
            r->lines[i][r->positions[i]] =
                v[i] + ((MAUD_REVERB_SEND_SIGNS >> i) & 1u ? -send : send);
            r->positions[i] = r->positions[i] + 1 == r->lengths[i] ? 0 : r->positions[i] + 1;
        }
    }
}

#endif // MAUL_AUDIO_SRC_REVERB_RUN_H
