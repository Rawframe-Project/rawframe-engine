// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Offline analysis of a whole signal: its loudness (ITU-R BS.1770-4 and
// EBU Tech 3342), its onsets, its tempo and its beats, saved as bytes a
// program stores and reads back. The same frames give the same bytes on
// every platform, compiler and build, so a result computed once can be
// shipped and trusted wherever it is read. It stands apart from
// contexts, streams and effects, and runs on the host's threads, never
// on an audio thread.

#ifndef MAUL_AUDIO_ANALYSIS_H
#define MAUL_AUDIO_ANALYSIS_H

#include "maul-audio/base.h"
#include "maul-audio/layout.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The most frames a signal analyzer takes: 93 minutes at 48 kHz.
#define MAUD_MAX_ANALYSIS_FRAMES 268435456u

// The most channels an analysis holds: the widest layout's.
#define MAUD_MAX_ANALYSIS_CHANNELS 12u

// The step of the loudness curves, in milliseconds.
#define MAUD_LOUDNESS_STEP_MS 100u

// The level a loudness, a peak or a curve point reads when there is none
// to measure: silence, or a signal too short for its window.
#define MAUD_ANALYSIS_SILENT_DB (-200.0f)

    // A signal analyzer. Build its def with maudDefaultSignalAnalyzerDef.
    typedef struct maudSignalAnalyzerDef
    {
        uint32_t cookie;
        // MAUD_ABI_VERSION of the headers the program was built with; the
        // cookie and this stay the first two fields in every version.
        uint32_t version;
        // The frames' rate, from 8,000 to 384,000, and their layout. The
        // loudness weighs each channel by its speaker's position as
        // BS.1770-4 does: the low-frequency channel not at all, a speaker
        // within 30 degrees of the horizon and 60 to 120 degrees to a side
        // by 1.41, every other by 1.
        uint32_t sampleRate;
        maudChannelLayout layout;
        // The most frames the analyzer takes, from 1 to
        // MAUD_MAX_ANALYSIS_FRAMES; its memory grows with them.
        uint32_t maxFrames;
        // The strength an onset needs, from 0 to 100: a strength is how far
        // the spectrum's rise stands above its local mean, in multiples of
        // its mean over the whole signal.
        float onsetThreshold;
        // The tempos considered, in beats per minute: 30 to 300, the
        // lowest below the highest.
        float lowestTempo;
        float highestTempo;
        maudAllocator allocator;
    } maudSignalAnalyzerDef;

    typedef struct maudSignalAnalyzer maudSignalAnalyzer;

// The cookie of a signal analyzer def, which its default sets and
// maudCreateSignalAnalyzer checks.
#define MAUD_SIGNAL_ANALYZER_DEF_COOKIE 0x6D736961u

    /// Returns the default signal analyzer def: 48,000, stereo, up to ten
    /// minutes, onsets of strength 2 or more, tempos from 60 to 180, the
    /// default allocator.
    ///
    /// The default is built in the program from the headers it includes,
    /// so the version it stamps is the program's.
    ///
    /// @return The def, with a valid cookie and version.
    /// @par Thread safety
    /// Safe from any thread.
    static inline maudSignalAnalyzerDef maudDefaultSignalAnalyzerDef(void)
    {
#ifdef __cplusplus
        maudSignalAnalyzerDef def = {};
#else
    maudSignalAnalyzerDef def = {0};
#endif
        def.cookie = MAUD_SIGNAL_ANALYZER_DEF_COOKIE;
        def.version = MAUD_ABI_VERSION;
        def.sampleRate = 48000;
        def.layout = maud_layoutStereo;
        def.maxFrames = 48000u * 600u;
        def.onsetThreshold = 2.0f;
        def.lowestTempo = 60.0f;
        def.highestTempo = 180.0f;
        return def;
    }

    /// Creates a signal analyzer with every buffer it needs for the def's
    /// maxFrames.
    ///
    /// @param def          The def, from maudDefaultSignalAnalyzerDef.
    /// @param analyzerOut  Receives the signal analyzer; NULL on failure.
    /// @return `maud_success`; `maud_errorVersion` for a def stamped with
    ///         another binary interface than the library's, checked
    ///         before anything else of it; `maud_errorInvalid` for a NULL
    ///         pointer or a def out of range; `maud_errorCapacity` when the
    ///         allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudCreateSignalAnalyzer(const maudSignalAnalyzerDef* def,
                                                                maudSignalAnalyzer** analyzerOut);

    /// Destroys a signal analyzer. NULL is ignored.
    ///
    /// @param analyzer  The signal analyzer.
    /// @par Thread safety
    /// Safe from any thread; the signal analyzer is used by one thread at a
    /// time.
    MAUD_API void maudDestroySignalAnalyzer(maudSignalAnalyzer* analyzer);

    /// Takes the signal's next interleaved frames, in any count: the bytes
    /// saved after them do not depend on how the frames are cut.
    ///
    /// Samples must be finite: one that is not spoils the analysis until
    /// the analyzer is reset.
    ///
    /// @param analyzer    The signal analyzer.
    /// @param frames      frameCount frames in the def's layout; may be NULL
    ///                    when frameCount is 0.
    /// @param frameCount  How many.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer, or
    ///         NULL frames with a frameCount; `maud_errorCapacity` when the
    ///         frames would take the signal past the def's maxFrames, with
    ///         none of them taken.
    /// @par Thread safety
    /// Safe from any thread; the signal analyzer is used by one thread at a
    /// time. Not for an audio thread: it computes a true peak, which costs
    /// tens of operations a sample.
    MAUD_NODISCARD MAUD_API maudResult maudSignalAnalyzer_Feed(maudSignalAnalyzer* analyzer,
                                                               const float* frames,
                                                               uint32_t frameCount);

    /// Analyzes the frames taken so far and writes the result, the format
    /// docs/internals/file-formats.md describes, which
    /// maudLoadSignalAnalysis reads back. Frames may follow, and a later
    /// save covers them too.
    ///
    /// @param analyzer  The signal analyzer.
    /// @param bytes     Receives the result; may be NULL to learn its size.
    /// @param capacity  The bytes bytes holds.
    /// @param sizeOut   Receives the result's size in bytes, also when
    ///                  capacity is short.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer or
    ///         sizeOut; `maud_errorCapacity` when bytes is NULL or capacity
    ///         is short, with nothing written to bytes.
    /// @par Thread safety
    /// Safe from any thread; the signal analyzer is used by one thread at a
    /// time. Not for an audio thread: it works through the whole signal.
    MAUD_NODISCARD MAUD_API maudResult maudSignalAnalyzer_Save(maudSignalAnalyzer* analyzer,
                                                               void* bytes, size_t capacity,
                                                               size_t* sizeOut);

    /// Forgets the frames taken: the next frame starts a new signal.
    ///
    /// @param analyzer  The signal analyzer.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL analyzer.
    /// @par Thread safety
    /// Safe from any thread; the signal analyzer is used by one thread at a
    /// time.
    MAUD_NODISCARD MAUD_API maudResult maudSignalAnalyzer_Reset(maudSignalAnalyzer* analyzer);

    // Where an analysis's saved bytes are read from.
    typedef struct maudSignalAnalysisDef
    {
        uint32_t cookie;
        // MAUD_ABI_VERSION of the headers the program was built with; the
        // cookie and this stay the first two fields in every version.
        uint32_t version;
        // The bytes maudSignalAnalyzer_Save wrote, and their count. They
        // are checked whole before anything is kept, and copied, so the
        // caller may free them once the analysis is loaded.
        const void* bytes;
        size_t byteCount;
        maudAllocator allocator;
    } maudSignalAnalysisDef;

    typedef struct maudSignalAnalysis maudSignalAnalysis;

// The cookie of a signal analysis def, which its default sets and
// maudLoadSignalAnalysis checks.
#define MAUD_SIGNAL_ANALYSIS_DEF_COOKIE 0x6D736172u

    /// Returns the default signal analysis def: no bytes, the default
    /// allocator.
    ///
    /// The default is built in the program from the headers it includes,
    /// so the version it stamps is the program's.
    ///
    /// @return The def, with a valid cookie and version.
    /// @par Thread safety
    /// Safe from any thread.
    static inline maudSignalAnalysisDef maudDefaultSignalAnalysisDef(void)
    {
#ifdef __cplusplus
        maudSignalAnalysisDef def = {};
#else
    maudSignalAnalysisDef def = {0};
#endif
        def.cookie = MAUD_SIGNAL_ANALYSIS_DEF_COOKIE;
        def.version = MAUD_ABI_VERSION;
        return def;
    }

    // What an analysis found. Levels read MAUD_ANALYSIS_SILENT_DB when there
    // is nothing to measure.
    typedef struct maudSignalAnalysisInfo
    {
        // The signal's rate, its channels and its length in frames.
        uint32_t sampleRate;
        uint32_t channelCount;
        uint32_t frameCount;
        // The integrated loudness in LUFS, gated as BS.1770-4 gates it,
        // and the loudness range in LU, as EBU Tech 3342 measures it.
        float integratedLoudness;
        float loudnessRange;
        // The highest sample, in dBFS, and the true peak, in dBTP: the
        // highest value between samples, found at four times the rate below
        // 96,000, twice below 192,000, and at the rate above.
        float samplePeak;
        float truePeak;
        // The points of each loudness curve, one every
        // MAUD_LOUDNESS_STEP_MS.
        uint32_t curvePointCount;
        // The tempo in beats per minute, within the def's range, or 0 when
        // the signal has no onsets; and how sure it is, from 0 (no
        // periodicity) to 1 (a strict pulse).
        float tempo;
        float tempoConfidence;
        uint32_t onsetCount;
        uint32_t beatCount;
    } maudSignalAnalysisInfo;

    // An onset: where a sound starts, and how strongly.
    typedef struct maudOnset
    {
        // The frame it starts at, from the signal's first.
        uint32_t frame;
        // Its strength, at least the def's onsetThreshold.
        float strength;
    } maudOnset;

    // Which loudness curve to read.
    typedef int32_t maudLoudnessCurve;
    enum
    {
        // Over the last 400 ms.
        maud_loudnessMomentary = 0,
        // Over the last 3 s.
        maud_loudnessShortTerm = 1,
    };

    /// Loads an analysis from the bytes maudSignalAnalyzer_Save wrote,
    /// checked whole first: its size, its checksum, every count against
    /// the limits and the others, and every value against its range.
    ///
    /// @param def          The def, from maudDefaultSignalAnalysisDef.
    /// @param analysisOut  Receives the analysis; NULL on failure.
    /// @return `maud_success`; `maud_errorVersion` for a def stamped with
    ///         another binary interface than the library's, or bytes of
    ///         another format version; `maud_errorInvalid` for a NULL
    ///         pointer or no bytes; `maud_errorFormat` for bytes that are
    ///         not a well-formed analysis; `maud_errorCapacity` when the
    ///         allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudLoadSignalAnalysis(const maudSignalAnalysisDef* def,
                                                              maudSignalAnalysis** analysisOut);

    /// Destroys an analysis. NULL is ignored.
    ///
    /// @param analysis  The analysis.
    /// @par Thread safety
    /// Safe from any thread; the analysis is used by one thread at a time,
    /// the one destroying it.
    MAUD_API void maudDestroySignalAnalysis(maudSignalAnalysis* analysis);

    /// Reads what an analysis found.
    ///
    /// @param analysis  The analysis.
    /// @param infoOut   Receives it.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer.
    /// @par Thread safety
    /// Safe from any thread. An analysis does not change once loaded.
    MAUD_NODISCARD MAUD_API maudResult
    maudSignalAnalysis_GetInfo(const maudSignalAnalysis* analysis, maudSignalAnalysisInfo* infoOut);

    /// Reads points of a loudness curve, in LUFS. Point i is the loudness
    /// of the window that ends (i + 1) * MAUD_LOUDNESS_STEP_MS after the
    /// signal's start, the time before the start taken as silence.
    ///
    /// @param analysis  The analysis.
    /// @param curve     maud_loudnessMomentary or maud_loudnessShortTerm.
    /// @param first     The first point to read.
    /// @param count     How many; first + count at most the info's
    ///                  curvePointCount.
    /// @param pointsOut Receives count points.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer, a
    ///         curve out of range, or points past the curve's end, with
    ///         nothing written.
    /// @par Thread safety
    /// Safe from any thread. An analysis does not change once loaded.
    MAUD_NODISCARD MAUD_API maudResult
    maudSignalAnalysis_GetLoudnessCurve(const maudSignalAnalysis* analysis, maudLoudnessCurve curve,
                                        uint32_t first, uint32_t count, float* pointsOut);

    /// Reads onsets, in the order they come.
    ///
    /// @param analysis  The analysis.
    /// @param first     The first onset to read.
    /// @param count     How many; first + count at most the info's
    ///                  onsetCount.
    /// @param onsetsOut Receives count onsets.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer or
    ///         onsets past the last, with nothing written.
    /// @par Thread safety
    /// Safe from any thread. An analysis does not change once loaded.
    MAUD_NODISCARD MAUD_API maudResult maudSignalAnalysis_GetOnsets(
        const maudSignalAnalysis* analysis, uint32_t first, uint32_t count, maudOnset* onsetsOut);

    /// Reads beats, as the frames they fall on, in the order they come.
    ///
    /// @param analysis  The analysis.
    /// @param first     The first beat to read.
    /// @param count     How many; first + count at most the info's
    ///                  beatCount.
    /// @param framesOut Receives count frames.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer or
    ///         beats past the last, with nothing written.
    /// @par Thread safety
    /// Safe from any thread. An analysis does not change once loaded.
    MAUD_NODISCARD MAUD_API maudResult maudSignalAnalysis_GetBeats(
        const maudSignalAnalysis* analysis, uint32_t first, uint32_t count, uint32_t* framesOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_ANALYSIS_H
