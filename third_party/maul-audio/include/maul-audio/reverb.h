// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The parametric reverb: a feedback delay network whose decay follows
// reverberation times given per band (up to 800 Hz, 800 Hz to 8 kHz,
// above 8 kHz). It takes the host's mono reverb send and adds a diffuse
// tail into a first-order ambisonic bed, which the binaural and speaker
// decoders render. Where a coupled space decays in two slopes, a reverb
// made with a tail renders the slower one too. One per listener; it
// allocates nothing once made.

#ifndef MAUL_AUDIO_REVERB_H
#define MAUL_AUDIO_REVERB_H

#include "maul-audio/base.h"
#include "maul-audio/direct.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A reverb.
    typedef struct maudReverb maudReverb;

    // How to create a reverb. Build it with maudDefaultReverbDef.
    typedef struct maudReverbDef
    {
        uint32_t cookie;
        // MAUD_ABI_VERSION of the headers the program was built with; the
        // cookie and this stay the first two fields in every version.
        uint32_t version;
        // The rate it runs at, 8,000 to 384,000 Hz.
        uint32_t sampleRate;
        // The longest input delay it will be asked for, 0 to 4 s.
        float maxDelay;
        // Whether it renders a slower second slope (the params' tail):
        // a second network, which doubles its memory and, while a tail
        // sounds, its work. False by default.
        bool enableTail;
        maudAllocator allocator;
    } maudReverbDef;

    // What the reverb does during one call.
    typedef struct maudReverbParams
    {
        // The time to decay by 60 dB in each band, 0.1 to 20 s, met at
        // the bands' geometric centres (126 Hz, 2.5 kHz, 12.6 kHz) and
        // between them smoothly, octave by octave up to the highest
        // octave centre below 0.4 of the rate; frequencies above it
        // decay about as it does.
        float reverbTime[MAUD_BANDS];
        // The send's level per band, -96 to 24 dB (0 leaves it as is):
        // a unit impulse sent gives W 10 ms bins of energy
        // 0.0144 exp(-13.8 t / T60) from 23 ms after the delay, times the
        // level's power. Each band ends at 0.45 of the rate; below
        // 25,142 Hz, where the high band would be narrower than half an
        // octave, the middle band ends there and the high band's level is
        // ignored.
        float level[MAUD_BANDS];
        // The send's delay, 0 to the def's maxDelay seconds.
        float delay;
        // The slower slope per band, as maudReverbResult's tailTime and
        // tailLevel give it, rendered by a reverb made with a tail (and
        // ignored by others): its time, 0.1 to 20 s, or 0 for none in the
        // band; and its level, as level is the first's, -96 to 24 dB. A
        // tail that stops decays at its time and then stops running.
        float tailTime[MAUD_BANDS];
        float tailLevel[MAUD_BANDS];
    } maudReverbParams;

// The cookie of a reverb def, which its default sets and
// maudCreateReverb checks.
#define MAUD_REVERB_DEF_COOKIE 0x6D617276u

    /// Returns the default reverb def: 48 kHz, no input delay.
    ///
    /// The default is built in the program from the headers it includes,
    /// so the version it stamps is the program's.
    ///
    /// @return The def, with a valid cookie and version.
    /// @par Thread safety
    /// Safe from any thread.
    static inline maudReverbDef maudDefaultReverbDef(void)
    {
#ifdef __cplusplus
        maudReverbDef def = {};
#else
    maudReverbDef def = {0};
#endif
        def.cookie = MAUD_REVERB_DEF_COOKIE;
        def.version = MAUD_ABI_VERSION;
        def.sampleRate = 48000;
        return def;
    }

    /// Creates a reverb, silent.
    ///
    /// @param def        The def, from maudDefaultReverbDef.
    /// @param reverbOut  Receives the reverb; NULL on failure.
    /// @return `maud_success`; `maud_errorVersion` for a def stamped with
    ///         another binary interface than the library's, checked
    ///         before anything else of it; `maud_errorInvalid` for a NULL pointer, a
    ///         def without its cookie, a rate or longest delay out of
    ///         range;
    ///         `maud_errorCapacity` when the allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MAUD_NODISCARD MAUD_API maudResult maudCreateReverb(const maudReverbDef* def,
                                                        maudReverb** reverbOut);

    /// Destroys a reverb. NULL is ignored.
    ///
    /// @param reverb  The reverb.
    /// @par Thread safety
    /// Safe from any thread; the reverb is used by one thread at a time.
    MAUD_API void maudDestroyReverb(maudReverb* reverb);

    /// Runs frames of the send through the reverb, adding its tail into a
    /// first-order bed (four channels, ACN order, SN3D), the send delayed
    /// and leveled per band first. When the times or levels change they
    /// move to the new ones across the call (a new delay takes effect at
    /// once); refitting the
    /// filters then takes some tens of microseconds on the calling
    /// thread, bounded and without allocation.
    ///
    /// Samples must be finite: one that is not (NaN or infinite) spoils the
    /// reverb's state, and so its tail after, until maudReverb_Reset.
    ///
    /// @param reverb      The reverb.
    /// @param params      This call's params.
    /// @param samples     frameCount samples of the send.
    /// @param bed         Four channels of frameCount samples, added to; samples
    ///                    may be one of them, each of its frames read before
    ///                    it is added to.
    /// @param frameCount  The frames; 0 does nothing.
    /// @return `maud_success`, or `maud_errorInvalid` for a NULL pointer or
    ///         a time, level or delay out of range or not finite (a tail's
    ///         too); nothing is written then.
    /// @par Thread safety
    /// Safe from any thread; the reverb is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudReverb_Process(maudReverb* reverb,
                                                          const maudReverbParams* params,
                                                          const float* samples, float* const* bed,
                                                          uint32_t frameCount);

    /// Silences a reverb's tail.
    ///
    /// @param reverb  The reverb.
    /// @return `maud_success`, or `maud_errorInvalid` for a NULL pointer.
    /// @par Thread safety
    /// Safe from any thread; the reverb is used by one thread at a time.
    MAUD_NODISCARD MAUD_API maudResult maudReverb_Reset(maudReverb* reverb);

#ifdef __cplusplus
}
#endif

#endif // MAUL_AUDIO_REVERB_H
