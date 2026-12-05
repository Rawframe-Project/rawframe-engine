// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// One input added into several outputs, each under its own linear gain
// ramp (ramp.h's maudRampGain): an ambisonic encode's channels, a
// panner's speakers. The frames go a chunk at a time: each frame's
// place in the ramp is converted once for every output, and each output
// is one vector pass over the chunk, by kernels chosen at run time
// (cpu_avx2.h). Every kernel spells maudRampGain's arithmetic lane by
// lane, so the bits are those of the scalar loop on every backend.

#ifndef MAUL_AUDIO_SRC_RAMP_MIX_H
#define MAUL_AUDIO_SRC_RAMP_MIX_H

#include "cpu_avx2.h"
#include "simd.h"

#include <stdbool.h>
#include <stdint.h>

// An output and its ramp: frame n's gain is a + step (n + 1), held
// between low and high (the ramp's ends, the smaller first).
typedef struct maudRampTarget
{
    float* out;
    float a;
    float step;
    float low;
    float high;
} maudRampTarget;

// The frames a chunk takes, and so the places held on the stack.
#define MAUD_RAMP_MIX_CHUNK 256

// Adds in, frames of it, into each target's out under its ramp, the
// targets in order; isSigned as maudRampSigned(frames). in must not
// share a byte with any out.
void maudMixRamps(const maudRampTarget* targets, uint32_t count, const float* in, uint32_t frames,
                  bool isSigned);

// The kernels in use: "baseline" or "avx2".
const char* maudRampMixBackend(void);

// A chunk's kernel: frames of in from first, place[i] being frame
// first + i's place in the ramps.
typedef void maudRampMixKernel(const maudRampTarget* targets, uint32_t count, const float* in,
                               const float* place, uint32_t first, uint32_t frames);

extern maudRampMixKernel maudRampMixBaseline;
#if defined(MAUD_HAS_AVX2)
extern maudRampMixKernel maudRampMixAvx2;
#endif

// A ramp's gains at eight frames' places, each held as maudRampGain
// holds it.
static inline maudf8 maudRampMixGain8(maudf8 place, maudf8 a, maudf8 step, maudf8 low, maudf8 high)
{
    maudf8 gain = maudF8Add(a, maudF8Mul(step, place));
    return maudF8Select(maudF8LT(gain, low), low, maudF8Select(maudF8GT(gain, high), high, gain));
}

// One output's frames from i: eight lanes where wide, then four, then
// one.
static inline void maudRampMixFrom(const maudRampTarget* t, const float* in, const float* place,
                                   uint32_t first, uint32_t i, uint32_t frames, bool wide)
{
    float* out = t->out + first;
    if (wide)
    {
        maudf8 a = maudF8Set1(t->a);
        maudf8 step = maudF8Set1(t->step);
        maudf8 low = maudF8Set1(t->low);
        maudf8 high = maudF8Set1(t->high);
        for (; i + 8 <= frames; i += 8)
        {
            maudf8 gain = maudRampMixGain8(maudF8Load(place + i), a, step, low, high);
            maudF8Store(out + i,
                        maudF8Add(maudF8Load(out + i), maudF8Mul(gain, maudF8Load(in + i))));
        }
    }
    maudf4 a = maudF4Set(t->a, t->a, t->a, t->a);
    maudf4 step = maudF4Set(t->step, t->step, t->step, t->step);
    maudf4 low = maudF4Set(t->low, t->low, t->low, t->low);
    maudf4 high = maudF4Set(t->high, t->high, t->high, t->high);
    for (; i + 4 <= frames; i += 4)
    {
        maudf4 gain = maudF4Add(a, maudF4Mul(step, maudF4Load(place + i)));
        gain =
            maudF4Select(maudF4LT(gain, low), low, maudF4Select(maudF4GT(gain, high), high, gain));
        maudF4Store(out + i, maudF4Add(maudF4Load(out + i), maudF4Mul(gain, maudF4Load(in + i))));
    }
    for (; i < frames; ++i)
    {
        float gain = t->a + t->step * place[i];
        gain = gain < t->low ? t->low : (gain > t->high ? t->high : gain);
        out[i] += gain * in[i];
    }
}

// A chunk, written once against simd.h and built per backend. Where
// wide, two outputs share each eight frames' loads of the places and
// the input; each frame of an output still gets its outputs' shares in
// the targets' order.
static inline void maudRampMixChunk(const maudRampTarget* targets, uint32_t count, const float* in,
                                    const float* place, uint32_t first, uint32_t frames, bool wide)
{
    uint32_t c = 0;
    if (wide)
    {
        for (; c + 2 <= count; c += 2)
        {
            const maudRampTarget* t0 = &targets[c];
            const maudRampTarget* t1 = &targets[c + 1];
            float* out0 = t0->out + first;
            float* out1 = t1->out + first;
            maudf8 a0 = maudF8Set1(t0->a);
            maudf8 step0 = maudF8Set1(t0->step);
            maudf8 low0 = maudF8Set1(t0->low);
            maudf8 high0 = maudF8Set1(t0->high);
            maudf8 a1 = maudF8Set1(t1->a);
            maudf8 step1 = maudF8Set1(t1->step);
            maudf8 low1 = maudF8Set1(t1->low);
            maudf8 high1 = maudF8Set1(t1->high);
            uint32_t i = 0;
            for (; i + 8 <= frames; i += 8)
            {
                maudf8 at = maudF8Load(place + i);
                maudf8 x = maudF8Load(in + i);
                maudf8 gain0 = maudRampMixGain8(at, a0, step0, low0, high0);
                maudF8Store(out0 + i, maudF8Add(maudF8Load(out0 + i), maudF8Mul(gain0, x)));
                maudf8 gain1 = maudRampMixGain8(at, a1, step1, low1, high1);
                maudF8Store(out1 + i, maudF8Add(maudF8Load(out1 + i), maudF8Mul(gain1, x)));
            }
            maudRampMixFrom(t0, in, place, first, i, frames, false);
            maudRampMixFrom(t1, in, place, first, i, frames, false);
        }
    }
    for (; c < count; ++c)
    {
        maudRampMixFrom(&targets[c], in, place, first, 0, frames, wide);
    }
}

#endif // MAUL_AUDIO_SRC_RAMP_MIX_H
