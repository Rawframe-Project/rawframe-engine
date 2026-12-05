// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A real FFT in float for the audio thread: size n a power of two from 4
// to 65,536, a complex FFT of n / 2 (radix 2 after a radix-4 first pass,
// its bit reversal folded into the loads and stores, its stages run by
// vector kernels chosen for the CPU) and the split that turns it into
// n / 2 + 1 bins. Its tables live in memory the caller provides, and each
// call takes scratch from its caller too, so a transform allocates
// nothing; a plan is read only, shared by any threads that bring their
// own scratch. Every CPU gives the same bits.

#ifndef MAUL_AUDIO_SRC_REAL_FFT_H
#define MAUL_AUDIO_SRC_REAL_FFT_H

#include <stddef.h>
#include <stdint.h>

typedef struct maudFftKernels maudFftKernels;

typedef struct maudRealFft
{
    uint32_t size;
    // The complex FFT's twiddles from groups of 8, each stage's in turn:
    // for groups of 2h, h = 4, 8, ..., n / 4, e^(-2 pi i j / 2h), j < h,
    // the real parts in wr and the imaginary in wi (n / 2 - 4 each).
    float* wr;
    float* wi;
    // The split's e^(-2 pi i k / n), k < n / 2, interleaved.
    float* split;
    // The bit reversal of n / 2 indices.
    uint32_t* reverse;
    // The stages' kernels for this CPU.
    const maudFftKernels* kernels;
} maudRealFft;

// The bytes a plan's tables take.
size_t maudRealFftBytes(uint32_t size);

// The floats a transform's scratch holds: n.
size_t maudRealFftScratchFloats(uint32_t size);

// Makes a plan for size in memory of maudRealFftBytes(size) bytes,
// aligned for float, and chooses its kernels for this CPU.
void maudInitRealFft(maudRealFft* fft, uint32_t size, void* memory);

// The kernels the plan chose: "baseline" or "avx2".
const char* maudRealFftBackend(const maudRealFft* fft);

// The n / 2 + 1 bins (interleaved real and imaginary parts) of n real
// samples: X[k] = sum over j of x[j] e^(-2 pi i j k / n). scratch holds
// maudRealFftScratchFloats(n) floats, apart from in and bins.
void maudForwardRealFft(const maudRealFft* fft, const float* in, float* bins, float* scratch);

// The n real samples of n / 2 + 1 bins, divided by n: the inverse of
// maudForwardRealFft. scratch holds maudRealFftScratchFloats(n) floats,
// apart from bins and out; bins is left unchanged.
void maudInverseRealFft(const maudRealFft* fft, const float* bins, float* out, float* scratch);

#endif // MAUL_AUDIO_SRC_REAL_FFT_H
