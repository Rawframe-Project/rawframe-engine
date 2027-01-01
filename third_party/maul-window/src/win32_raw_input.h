// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Raw Input registrations, taken and given back. Windows keeps one a
// process for each kind of device, so taking one replaces what the
// program, or another library in it, had registered itself. What was there
// is kept and registered again when the library is done.

#ifndef MAUL_WINDOW_SRC_WIN32_RAW_INPUT_H
#define MAUL_WINDOW_SRC_WIN32_RAW_INPUT_H

#include "maul-window/base.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// The registrations of a process looked through for the one to keep. In a
// process with more, none is kept, and the library's is only removed.
#define MWIN_WIN32_RAW_INPUTS 64

// One kind of device's registration: the library's while held, and the
// one it replaced, if there was one.
typedef struct mwinWin32RawInput
{
    RAWINPUTDEVICE ours;
    RAWINPUTDEVICE before;
    bool replaced;
    bool held;
} mwinWin32RawInput;

// Registers a kind of device: false when Windows refuses. Nothing is done
// while it is held.
MWIN_NODISCARD bool mwinWin32TakeRawInput(mwinWin32RawInput* taken, RAWINPUTDEVICE device);

// Registers again what was there before, or removes the library's
// registration when there was nothing, or its window is gone. One the
// program has made since stays.
void mwinWin32GiveRawInputBack(mwinWin32RawInput* taken);

#endif // MAUL_WINDOW_SRC_WIN32_RAW_INPUT_H
