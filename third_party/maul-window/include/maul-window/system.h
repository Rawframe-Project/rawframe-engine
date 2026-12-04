// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the system says about the user's preferences and the machine:
// the theme and accent color, reduced motion and text scale, the power
// source, the preferred locales and the time zone. Each has a
// notification when it changes; the values are read at any time.

#ifndef MAUL_WINDOW_SYSTEM_H
#define MAUL_WINDOW_SYSTEM_H

#include "maul-window/context.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The longest time zone id kept, in bytes; the time zone database's
// longest is 32.
#define MWIN_TIME_ZONE_BYTES 64

    // The system's light or dark look.
    typedef int32_t mwinTheme;

    enum
    {
        mwin_themeUnknown = 0,
        mwin_themeLight = 1,
        mwin_themeDark = 2,
    };

    // The system's preferences and facts.
    typedef struct mwinSystemFacts
    {
        mwinTheme theme;
        // The accent color as 0xRRGGBBAA, valid when hasAccent is set.
        bool hasAccent;
        uint32_t accent;
        // The user asked for less motion.
        bool reducedMotion;
        // The user's text scale, 1 for the platform's default size.
        float textScale;
        mwinTristate onBattery;
        mwinTristate lowPower;
        // Windows shows its snap layouts over a window's maximize hit
        // region (Windows 11); a named optional capability, false
        // elsewhere.
        bool snapLayouts;
    } mwinSystemFacts;

    /// Reads the system's preferences and facts.
    ///
    /// @param context   The context.
    /// @param factsOut  Receives them. Zeroed on failure.
    /// @return `mwin_success`; `mwin_errorInvalid` for a NULL argument.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinContext_GetSystemFacts(const mwinContext* context,
                                                                  mwinSystemFacts* factsOut);

    /// Reads the user's preferred locales, most preferred first, as BCP 47
    /// tags separated by commas ("de-DE,en-GB"); empty where the platform
    /// does not say. A list longer than the localeBytes limit keeps the
    /// longest beginning of it that fits: the first tag that does not fit
    /// is left out with every tag after it. Windows hands over its list
    /// only whole, so there such a list keeps only its first language,
    /// the one Windows shows, where it fits.
    ///
    /// @param context    The context.
    /// @param bufferOut  Receives the list, not NUL-terminated. May be NULL
    ///                   when capacity is 0. Zeroed over capacity on failure,
    ///                   so a buffer too short holds none of it. On success,
    ///                   the bytes past those it reports are left as they
    ///                   were.
    /// @param capacity   The bytes bufferOut holds.
    /// @param lengthOut  Receives the list's length in bytes. On
    ///                   `mwin_errorCapacity`, the bytes needed; 0 on any
    ///                   other failure.
    /// @return `mwin_success`; `mwin_errorCapacity` when the list does not
    ///         fit; `mwin_errorInvalid` for a NULL argument.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinContext_GetPreferredLocales(const mwinContext* context,
                                                                       char* bufferOut,
                                                                       size_t capacity,
                                                                       size_t* lengthOut);

    /// Reads the system's time zone as its id in the IANA time zone
    /// database ("Europe/Istanbul"); empty where the platform does not
    /// say. Only the id: the zone's rules, its offsets and their changes,
    /// are the time zone database's, which the program brings. An id the
    /// platform gives that cannot be one, with a byte other than ASCII
    /// letters, digits and `/_+-`, a part that is empty or does not
    /// begin with a letter, or longer than MWIN_TIME_ZONE_BYTES, is
    /// taken as none. mwin_eventTimeZoneChanged says it changed.
    ///
    /// @param context    The context.
    /// @param bufferOut  Receives the id, not NUL-terminated. May be NULL
    ///                   when capacity is 0. Zeroed over capacity on failure,
    ///                   so a buffer too short holds none of it. On success,
    ///                   the bytes past those it reports are left as they
    ///                   were.
    /// @param capacity   The bytes bufferOut holds; MWIN_TIME_ZONE_BYTES
    ///                   holds every id.
    /// @param lengthOut  Receives the id's length in bytes. On
    ///                   `mwin_errorCapacity`, the bytes needed; 0 on any
    ///                   other failure.
    /// @return `mwin_success`; `mwin_errorCapacity` when the id does not
    ///         fit; `mwin_errorInvalid` for a NULL argument.
    /// @par Thread safety
    /// Main thread only.
    MWIN_NODISCARD MWIN_API mwinResult mwinContext_GetTimeZone(const mwinContext* context,
                                                               char* bufferOut, size_t capacity,
                                                               size_t* lengthOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_WINDOW_SYSTEM_H
