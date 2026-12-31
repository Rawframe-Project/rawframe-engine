// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the X11 backend asks a window manager for about a window. The one
// list of it: what waits while a window manager is at work on the window,
// what is sent once it is through (x11_mode.c), and what test_x11_asks asks
// in every pair all go by it, each in a switch without a default, so a new
// one does not build until each has it.

#ifndef MAUL_WINDOW_SRC_X11_ASK_H
#define MAUL_WINDOW_SRC_X11_ASK_H

// In the order they are sent when several waited: a hidden window is placed
// before it shows, and one is placed and sized before its mode changes.
typedef enum mwinX11Ask
{
    mwin_x11AskHide,
    mwin_x11AskPlace,
    mwin_x11AskSize,
    mwin_x11AskShow,
    mwin_x11AskAbove,
    mwin_x11AskMode,
    mwin_x11AskFocus,
    mwin_x11AskCount,
} mwinX11Ask;

#endif // MAUL_WINDOW_SRC_X11_ASK_H
