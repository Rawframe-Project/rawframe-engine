// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A pitch shifter: moves a signal's frequencies up or down by a ratio and
// keeps its duration, as many frames out as in, at a fixed latency. It
// stands apart from contexts, streams and the other effects; a host runs
// it on any frames, in its callback or anywhere else.

#ifndef MAUL_AUDIO_PITCH_H
#define MAUL_AUDIO_PITCH_H

#include "maul-audio/base.h"
#include "maul-audio/layout.h"

#ifdef __cplusplus
extern "C"
{
#endif

// The smallest and largest transform a pitch shifter takes, in frames.
#define MAUD_MIN_PITCH_WINDOW 256u
#define MAUD_MAX_PITCH_WINDOW 8192u

// The largest shift each way, in semitones: two octaves.
#define MAUD_MAX_PITCH_SEMITONES 24.0f

    // A pitch shifter. Build its def with maudDefaultPitchShifterDef.
    // Every quarter of a window it transforms the last windowSize frames
    // of each channel, finds the peaks of their summed magnitudes, and
    // moves each peak with the frequencies around it to the shifted
    // frequency, all channels alike, so the phase and level differences
    // between channels hold. A longer window resolves low notes better and
    // costs latency.
    typedef struct maudPitchShifterDef
    {
        uint32_t cookie;
        // MAUD_ABI_VERSION of the headers the program was built with; the
        // cookie and this stay the first two fields in every version.
        uint32_t version;
        // The frames' rate, from 8,000 to 384,000, and their layout.
        uint32_t sampleRate;
        maudChannelLayout layout;
        // The transform's size in frames, a power of two from
        // MAUD_MIN_PITCH_WINDOW to MAUD_MAX_PITCH_WINDOW, and the
        // shifter's latency: 2,048 at 48 kHz is 43 ms and resolves
        // frequencies 23 Hz apart.
        uint32_t windowSize;
        maudAllocator allocator;
    } maudPitchShifterDef;

    // One call's params.
    typedef struct maudPitchShiftParams
    {
        // The shift in semitones, -MAUD_MAX_PITCH_SEMITONES to
        // MAUD_MAX_PITCH_SEMITONES: frequencies are multiplied by
        // 2^(semitones / 12), so 12 is an octave up and 0 leaves them.
        float semitones;
    } maudPitchShiftParams;

    typedef struct maudPitchShifter maudPitchShifter;

// The cookie of a pitch shifter def, which its default sets and
// maudCreatePitchShifter checks.
#define MAUD_PITCH_SHIFTER_DEF_COOKIE 0x6D707368u

    /// Returns the default pitch shifter def: 48,000, stereo, a window of
    /// 2,048 frames, the default allocator.
    ///
    /// The default is built in the program from the headers it includes,
    /// so the version it stamps is the program's.
    ///
    /// @return The def, with a valid cookie and version.
    /// @par Thread safety
    /// Safe from any thread.
    static inline maudPitchShifterDef maudDefaultPitchShifterDef(void)
    {
#ifdef __cplusplus
        maudPitchShifterDef def = {};
#else
    maudPitchShifterDef def = {0};
#endif
        def.cookie = MAUD_PITCH_SHIFTER_DEF_COOKIE;
        def.version = MAUD_ABI_VERSION;
        def.sampleRate = 48000;
        def.layout = maud_layoutStereo;
        def.windowSize = 2048;
        return def;
    }

    /// Creates a pitch shifter, holding silence.
    ///
    /// @param def         The def, from maudDefaultPitchShifterDef.
    /// @param shifterOut  Receives the pitch shifter; NULL on failure.
    /// @return `maud_success`; `maud_errorVersion` for a def stamped with
    ///         another binary interface than the library's, checked
    ///         before anything else of it; `maud_errorInvalid` for a NULL
    ///         pointer or a def out of range; `maud_errorCapacity` when the
    ///         allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudCreatePitchShifter(const maudPitchShifterDef* def,
                                                              maudPitchShifter** shifterOut);

    /// Destroys a pitch shifter. NULL is ignored.
    ///
    /// @param shifter  The pitch shifter.
    /// @par Thread safety
    /// Safe from any thread; the pitch shifter is used by one thread at a
    /// time.
    MAUD_API void maudDestroyPitchShifter(maudPitchShifter* shifter);

    /// Reads a pitch shifter's latency: the frames between a frame going
    /// in and its shifted self coming out, the def's windowSize.
    ///
    /// @param shifter    The pitch shifter.
    /// @param framesOut  Receives the latency in frames.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL pointer.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The pitch shifter is
    /// used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudPitchShifter_GetLatency(const maudPitchShifter* shifter,
                                                                   uint32_t* framesOut);

    /// Shifts interleaved frames, in any count, in place allowed: each
    /// frame out is the shifted frame that went in the latency before it,
    /// silence at first. The shift moves from the previous call's params to
    /// these across the call, a step each quarter window; the first call
    /// after creation or a reset starts at these. The frames out do not
    /// depend on how the frames in are cut while the params hold.
    ///
    /// At 0 semitones from creation or a reset the frames come out as they
    /// went in, within float rounding. Frequencies shifted past half the
    /// rate are dropped.
    ///
    /// Samples must be finite: one that is not (NaN or infinite) spoils the
    /// shifter's state, and so its frames after, until
    /// maudPitchShifter_Reset.
    ///
    /// @param shifter     The pitch shifter.
    /// @param params      This call's params.
    /// @param frames      frameCount frames in the def's layout; may be NULL
    ///                    when frameCount is 0.
    /// @param framesOut   frameCount frames in the def's layout; may be
    ///                    frames itself.
    /// @param frameCount  The frames; 0 does nothing.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL shifter or
    ///         params, NULL frames or framesOut with a frameCount, or a
    ///         shift out of range or not finite; nothing is taken or
    ///         written then.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The pitch shifter is
    /// used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudPitchShifter_Process(maudPitchShifter* shifter,
                                                                const maudPitchShiftParams* params,
                                                                const float* frames,
                                                                float* framesOut,
                                                                uint32_t frameCount);

    /// Forgets the frames and the shift: the shifter holds silence again.
    ///
    /// @param shifter  The pitch shifter.
    /// @return `maud_success`; `maud_errorInvalid` for a NULL shifter.
    /// @par Thread safety
    /// Real-time safe: no allocation, lock or wait. The pitch shifter is
    /// used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudPitchShifter_Reset(maudPitchShifter* shifter);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_PITCH_H
