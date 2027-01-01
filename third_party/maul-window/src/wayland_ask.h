// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What is asked of a compositor whose configures may have been sent before it
// read that: a wl_display.sync after the request tells when it had.

#ifndef MAUL_WINDOW_SRC_WAYLAND_ASK_H
#define MAUL_WINDOW_SRC_WAYLAND_ASK_H

#include "wayland.h"

// Has a listener told, with the window, once the compositor has read what
// was sent.
struct wl_callback* mwinWaylandAwaitRead(mwinWaylandWindow* window,
                                         const struct wl_callback_listener* listener);

// Asks for a window to be minimized, for the program or by the frame's
// button. It counts as minimized at once, as no configure tells of it, and
// until one activates it that was sent after the compositor had read this.
void mwinWaylandMinimize(mwinWaylandWindow* window);

// Waits no longer for the compositor to read that.
void mwinWaylandForgetMinimize(mwinWaylandWindow* window);

#endif // MAUL_WINDOW_SRC_WAYLAND_ASK_H
