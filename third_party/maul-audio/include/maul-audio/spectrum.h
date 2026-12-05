// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A spectrum analyzer: the power of a signal in frequency bands the host
// chooses, for meters, visuals and anything that follows a signal's
// bands. It stands apart from contexts, streams and effects; a host runs
// it on any frames, in its callback or anywhere else.

#ifndef MAUL_AUDIO_SPECTRUM_H
#define MAUL_AUDIO_SPECTRUM_H

#include "maul-audio/base.h"
#include "maul-audio/layout.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The largest transform a spectrum analyzer takes, in frames: 0.34 s at
// 48 kHz.
#define MAUD_MAX_SPECTRUM_SIZE 16384u

// The most bands a spectrum analyzer reports: a third of an octave from
// 20 Hz to 20 kHz takes 30.
#define MAUD_MAX_SPECTRUM_BANDS 64u

    // How maudGetSpectrumBandEdges spaces bands.
    typedef int32_t maudBandSpacing;
    enum
    {
        // Equal widths in hertz.
        maud_bandSpacingLinear = 0,
        // Equal ratios between edges: octaves, thirds of an octave.
        maud_bandSpacingLogarithmic = 1,
    };

    // A spectrum analyzer. Build its def with maudDefaultSpectrumAnalyzerDef.
    // Every hop it takes the last fftSize frames of each channel under a
    // Hann window, transforms them, and adds the channels' powers; each band
    // sums the power of the frequencies inside its edges. A frequency
    // between two bands is shared by the share of it each band covers, so a
    // band narrower than the transform's resolution still reads the power
    // density there times its width.
    typedef struct maudSpectrumAnalyzerDef
    {
        uint32_t cookie;
        // MAUD_ABI_VERSION of the headers the program was built with; the
        // cookie and this stay the first two fields in every version.
        uint32_t version;
        // The frames' rate, from 8,000 to 384,000, and their layout.
        uint32_t sampleRate;
        maudChannelLayout layout;
        // The transform's size in frames, a power of two from 64 to
        // MAUD_MAX_SPECTRUM_SIZE: its resolution is sampleRate / fftSize
        // hertz.
        uint32_t fftSize;
        // The frames between analyses, from 1 to fftSize.
        uint32_t hop;
        // The bands, from 1 to MAUD_MAX_SPECTRUM_BANDS, and their
        // bandCount + 1 edges in hertz, rising strictly from 0 or more to
        // sampleRate / 2 or less: band b runs from bandEdges[b] to
        // bandEdges[b + 1]. maudGetSpectrumBandEdges spaces them.
        uint32_t bandCount;
        float bandEdges[MAUD_MAX_SPECTRUM_BANDS + 1];
        // How long a band's power takes to rise and to fall by 1 - 1/e of
        // a step, in seconds, from 0 (at once) to 10.
        float attack;
        float release;
        maudAllocator allocator;
    } maudSpectrumAnalyzerDef;

    typedef struct maudSpectrumAnalyzer maudSpectrumAnalyzer;

// The cookie of a spectrum analyzer def, which its default sets and
// maudCreateSpectrumAnalyzer checks.
#define MAUD_SPECTRUM_ANALYZER_DEF_COOKIE 0x6D737061u

    /// Returns the default spectrum analyzer def: 48,000, mono, a transform
    /// of 2,048 frames every 1,024, ten octave bands centred on 31.25 Hz to
    /// 16 kHz (edges 22.1 Hz to 22.6 kHz), rising at once and falling over
    /// 0.3 s, the default allocator.
    ///
    /// The default is built in the program from the headers it includes,
    /// so the version it stamps is the program's.
    ///
    /// @return The def, with a valid cookie and version.
    /// @par Thread safety
    /// Safe from any thread.
    static inline maudSpectrumAnalyzerDef maudDefaultSpectrumAnalyzerDef(void)
    {
#ifdef __cplusplus
        maudSpectrumAnalyzerDef def = {};
#else
    maudSpectrumAnalyzerDef def = {0};
#endif
        def.cookie = MAUD_SPECTRUM_ANALYZER_DEF_COOKIE;
        def.version = MAUD_ABI_VERSION;
        def.sampleRate = 48000;
        def.layout = maud_layoutMono;
        def.fftSize = 2048;
        def.hop = 1024;
        def.bandCount = 10;
        // 31.25 Hz times 2^(b - 1/2), b from 0 to 10.
        float edge = 22.0970869f;
        for (uint32_t b = 0; b <= 10; ++b)
        {
            def.bandEdges[b] = edge;
            edge *= 2.0f;
        }
        def.attack = 0.0f;
        def.release = 0.3f;
        return def;
    }

    /// Spaces count bands from low to high hertz: equal widths, or equal
    /// ratios (count bands of an octave each from low to low * 2^count,
    /// for one). Writes count + 1 edges.
    ///
    /// @param spacing   maud_bandSpacingLinear or
    ///                  maud_bandSpacingLogarithmic.
    /// @param count     The bands, from 1 to MAUD_MAX_SPECTRUM_BANDS.
    /// @param low       The lowest edge in hertz: 0 or more, above 0 for
    ///                  logarithmic spacing.
    /// @param high      The highest edge in hertz, above low.
    /// @param edgesOut  Receives count + 1 edges, rising; left as it was
    ///                  on failure.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL edgesOut, a
    ///         spacing or count out of range, or edges that are not
    ///         finite, not rising or, for logarithmic spacing, not above 0.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudGetSpectrumBandEdges(maudBandSpacing spacing,
                                                                uint32_t count, float low,
                                                                float high, float* edgesOut);

    /// Creates a spectrum analyzer, its bands all 0.
    ///
    /// @param def          The def, from maudDefaultSpectrumAnalyzerDef.
    /// @param analyzerOut  Receives the spectrum analyzer; NULL on failure.
    /// @return `maud_success`; `maud_errorVersion` for a def stamped with
    ///         another binary interface than the library's, checked
    ///         before anything else of it; `maud_errorInvalid` for a NULL
    ///         pointer or a def out of range; `maud_errorCapacity` when the
    ///         allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudCreateSpectrumAnalyzer(
        const maudSpectrumAnalyzerDef* def, maudSpectrumAnalyzer** analyzerOut);

    /// Destroys a spectrum analyzer. NULL is ignored.
    ///
    /// @param analyzer  The spectrum analyzer.
    /// @par Thread safety
    /// Safe from any thread; the spectrum analyzer is used by one thread at
    /// a time.
    MAUD_API void maudDestroySpectrumAnalyzer(maudSpectrumAnalyzer* analyzer);

    /// Takes interleaved frames, in any count, and analyzes each hop they
    /// complete; the bands after them do not depend on how the frames are
    /// cut. Hops count from the first frame since creation or a reset, the
    /// frames before it taken as silence.
    ///
    /// Samples must be finite: one that is not (NaN or infinite) spoils the
    /// analyzer's bands until it is reset. Samples within 2^64 of zero
    /// keep its powers finite: a power past the float range reads as
    /// FLT_MAX.
    ///
    /// @param analyzer    The spectrum analyzer.
    /// @param frames      frameCount frames in the def's layout; may be NULL
    ///                    when frameCount is 0.
    /// @param frameCount  How many.
    /// @param hopsOut     Receives the hops analyzed during the call, 0 on
    ///                    failure; may be NULL.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer, or
    ///         NULL frames with a frameCount.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The spectrum analyzer
    /// is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpectrumAnalyzer_Analyze(maudSpectrumAnalyzer* analyzer,
                                                                    const float* frames,
                                                                    uint32_t frameCount,
                                                                    uint32_t* hopsOut);

    /// Reads each band's power after the last hop analyzed, smoothed by the
    /// def's attack and release. A band's power is the mean square of what
    /// the channels hold in it, added over the channels: a sine of peak
    /// amplitude a reads a^2 / 2 in its band, so a full-scale sine reads
    /// -3.01 dB, and the same sine in both channels of a stereo pair 0 dB.
    ///
    /// @param analyzer    The spectrum analyzer.
    /// @param powersOut   Receives count powers, linear; may be NULL.
    /// @param decibelsOut Receives count powers in dB, 10 log10 of each,
    ///                    -200 for 0 or less; may be NULL.
    /// @param count       The bands to read, from the first: 1 to the
    ///                    def's bandCount.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer or a
    ///         count out of range, with nothing written.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The spectrum analyzer
    /// is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpectrumAnalyzer_GetBands(
        const maudSpectrumAnalyzer* analyzer, float* powersOut, float* decibelsOut, uint32_t count);

    /// Reads the last hop's power at each frequency of the transform,
    /// unsmoothed, in the bands' units: frequency k is k * sampleRate /
    /// fftSize hertz, for k from 0 to fftSize / 2. A host that draws its
    /// own spectrum reads these.
    ///
    /// @param analyzer   The spectrum analyzer.
    /// @param powersOut  Receives count powers, linear.
    /// @param count      The frequencies to read, from 0 Hz: 1 to fftSize /
    ///                   2 + 1.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer or
    ///         powersOut, or a count out of range, with nothing written.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The spectrum analyzer
    /// is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpectrumAnalyzer_GetBins(
        const maudSpectrumAnalyzer* analyzer, float* powersOut, uint32_t count);

    /// Forgets the frames and the powers: the bands read 0, and hops count
    /// again from the next frame.
    ///
    /// @param analyzer  The spectrum analyzer.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The spectrum analyzer
    /// is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudSpectrumAnalyzer_Reset(maudSpectrumAnalyzer* analyzer);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_SPECTRUM_H
