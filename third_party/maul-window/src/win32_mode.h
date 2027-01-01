// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The modes of Win32 windows. Windows has no way to maximize, minimize or
// restore a hidden window that does not show it, so the mode of a hidden
// window waits until it shows. Borderless fullscreen is a popup over the
// monitor, and needs no such wait.

#ifndef MAUL_WINDOW_SRC_WIN32_MODE_H
#define MAUL_WINDOW_SRC_WIN32_MODE_H

#include "win32.h"

// The window styles of a window style, not of a fullscreen window. Custom
// chrome keeps a caption's styles, with which Windows snaps, animates and
// shadows the window, and draws none of it.
MWIN_NODISCARD DWORD mwinWin32StyleOf(mwinWindowStyle style);

// Gives a window just made its def's mode, and shows it if its def asks.
void mwinWin32ShowFirst(mwinWin32Window* window);

// Carries out a mode request: for borderless fullscreen the monitor's slot,
// -1 for the window's own.
MWIN_NODISCARD mwinOutcome mwinWin32SetMode(mwinWin32Window* window, mwinWindowMode mode,
                                            int32_t monitor);

// Has a fullscreen window cover its monitor, whose place and size may have
// changed, or the nearest one when its own is gone: nothing to any other
// window, or while it is minimized.
void mwinWin32CoverMonitor(mwinWin32Window* window);

// Shows a window in its mode, or hides it.
void mwinWin32SetVisible(mwinWin32Window* window, bool visible);

// Takes a WM_SHOWWINDOW that says why in its lParam: hides the window as
// its owner is minimized, and shows it again as the owner comes back. False
// for any other reason.
MWIN_NODISCARD bool mwinWin32FollowOwner(mwinWin32Window* window, LPARAM why);

#endif // MAUL_WINDOW_SRC_WIN32_MODE_H
