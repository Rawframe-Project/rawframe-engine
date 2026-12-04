// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The system's preferences and facts on Win32: the apps' light or dark
// theme, the accent color and the text scale from the user's registry,
// reduced motion from the client area animation setting, the power
// source and battery saver, the preferred UI languages, and the time
// zone: the dynamic zone's key, as Windows names its zones, mapped to
// the IANA id by the ICU that Windows carries from 10 1903 (icu.dll, its
// CLDR windowsZones table) for the user's region. Windows announces
// changes to top-level windows (a new time zone with WM_TIMECHANGE); any
// of those messages reads everything again, and the core posts what
// changed. Window frames follow the theme, as Windows' own apps do.

#ifndef MAUL_WINDOW_SRC_WIN32_SYSTEM_H
#define MAUL_WINDOW_SRC_WIN32_SYSTEM_H

#include "win32.h"

// Reads the facts, the locales and the time zone into the context.
void mwinWin32ReadSystem(mwinWin32Platform* platform);

// Lets go of what reading them loaded.
void mwinWin32StopSystem(mwinWin32Platform* platform);

// The IANA id that a map gives a Windows zone's key in a region (two
// letters, else null), in out of MWIN_TIME_ZONE_BYTES: its length, 0 for
// none, where the map fails, has none, or gives more than the room or
// anything but ASCII.
uint32_t mwinWin32ZoneOf(mwinWin32ZoneMap map, const WCHAR* key, const char* region, char* out);

// Gives a window's frame the theme's look: a dark title bar in a dark
// theme.
void mwinWin32ApplyTheme(const mwinWin32Window* window);

// The text scale of the setting's percent: 1 for one out of range.
float mwinWin32TextScaleOf(DWORD percent);

// The power facts of Windows' power status.
void mwinWin32PowerFacts(const SYSTEM_POWER_STATUS* power, mwinSystemFacts* facts);

// Joins the preferred UI languages Windows lists, each ending in a null
// and the list in two, count units in all, with commas in place: the
// list's length in units.
uint32_t mwinWin32JoinLocales(WCHAR* units, ULONG count);

// Whether a message of a window's announces a change of the facts.
MWIN_NODISCARD bool mwinWin32IsSystemChange(UINT message, WPARAM wParam);

#endif // MAUL_WINDOW_SRC_WIN32_SYSTEM_H
