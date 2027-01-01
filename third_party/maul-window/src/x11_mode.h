// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The modes of X11 windows, and showing and hiding them. While a window
// shows its mode is the window manager's: a request asks it, and
// _NET_WM_STATE answers, within half a second or the request is denied;
// without a window manager it is unsupported. While the program keeps a
// window hidden no window manager holds it, so the mode is the program's to
// write, for the window manager to read as it maps the window (ICCCM's
// WM_HINTS, EWMH's _NET_WM_STATE).
//
// A window manager takes a window and lets go of it in its own time, and
// what it is asked meanwhile is lost on some. So all that a window manager is
// asked for goes through here (x11_ask.h) and waits: what was asked last
// holds, whatever was asked before it in the same frame. Every wait is
// for half a second from when the window manager was sent what it waits
// for, in the pump; no call blocks.

#ifndef MAUL_WINDOW_SRC_X11_MODE_H
#define MAUL_WINDOW_SRC_X11_MODE_H

#include "x11.h"

// Writes the state a window manager reads as it maps a window that is
// hidden: its mode, and whether it is above the others.
void mwinX11SetStates(const mwinX11Platform* platform, const mwinX11Window* window);

// Places a window at a point of the root window, in pixels.
void mwinX11PlaceWindow(mwinX11Platform* platform, mwinX11Window* window, int32_t x, int32_t y);

// Finds where the X server has a window's content on the root window. False
// when it does not answer.
MWIN_NODISCARD bool mwinX11FindPlace(const mwinX11Platform* platform, const mwinX11Window* window,
                                     int32_t place[2]);

// Sizes a window, in pixels.
void mwinX11SizeWindow(mwinX11Platform* platform, mwinX11Window* window, uint32_t width,
                       uint32_t height);

// Keeps the place and size of a window that is windowed: a window manager may
// move and size one before it says that it is not any more, so those count
// that stay.
void mwinX11KeepOwn(const mwinX11Platform* platform, mwinX11Window* window);

// Keeps a window above the others, or no longer.
void mwinX11KeepAbove(mwinX11Platform* platform, mwinX11Window* window, bool above);

// Gives a window the keyboard, a hidden one as it shows.
void mwinX11FocusWindow(mwinX11Platform* platform, mwinX11Window* window);

// Carries out the mode request at an index, on a monitor's slot or -1: its
// outcome, or -1 for one the window manager answers later.
MWIN_NODISCARD int mwinX11RequestMode(mwinX11Platform* platform, mwinX11Window* window,
                                      uint32_t index, mwinWindowMode mode, int32_t monitor);

// Shows a window in the state it was hidden with: the window manager drops
// the state of a window that is hidden. One it has not let go of yet is
// shown once it has, and the call waits for nothing.
void mwinX11Show(mwinX11Platform* platform, mwinX11Window* window);

// Hides a window, which keeps its mode, or takes the one still asked of the
// window manager. One no window manager took yet is hidden once it has.
void mwinX11Hide(mwinX11Platform* platform, mwinX11Window* window);

// Answers the request to show or hide a window at an index, which has been
// sent or waits: its outcome, or -1 while the window is not shown or hidden
// yet.
MWIN_NODISCARD int mwinX11RequestVisible(mwinX11Platform* platform, mwinX11Window* window,
                                         uint32_t index);

// Looks whether an EWMH window manager runs: the root names its check
// window, which names itself. A window manager that quit leaves the root's
// property behind, naming a window gone.
void mwinX11FindManager(mwinX11Platform* platform);

// Takes note that a window's _NET_WM_STATE changed.
void mwinX11OnState(mwinX11Platform* platform, uint32_t slot);

// Takes note that a window was put into the root window: taken out of a
// window manager's frame, which moves it.
void mwinX11OnUnframed(mwinX11Platform* platform, uint32_t slot);

// Takes note that a window's WM_STATE changed: a window manager took it, or
// let go of it.
void mwinX11OnManaged(mwinX11Platform* platform, uint32_t slot);

// Takes note that a window was mapped or unmapped. Mapping is the last a
// window manager does as it takes a window, so its _NET_WM_STATE holds and
// what is asked is heard.
void mwinX11OnMapped(mwinX11Platform* platform, uint32_t slot, bool mapped);

// Starts the time of what was sent by now: a frame may take longer than a
// window manager is given, so it starts once the requests went out.
void mwinX11StartDeadlines(mwinX11Platform* platform, uint64_t now);

// Goes on without what a window manager is late with, at the time now.
void mwinX11CheckDeadlines(mwinX11Platform* platform, uint64_t now);

// Sends what waited and is heard now, at the end of a pump.
void mwinX11SendWaiting(mwinX11Platform* platform);

#endif // MAUL_WINDOW_SRC_X11_MODE_H
