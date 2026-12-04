// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The message box as the platform built for shows it: one of
// win32_message_box.c, macos_message_box.m, web_message_box.c or
// posix_message_box.c, or none, when message_box.c answers that there
// is none.

#ifndef MAUL_WINDOW_SRC_MESSAGE_BOX_H
#define MAUL_WINDOW_SRC_MESSAGE_BOX_H

#include "maul-window/services.h"

// The button a platform's box was answered with: its first (OK, Yes),
// its second (Cancel, No), or neither, the box closed.
typedef enum mwinBoxButton
{
    mwin_boxClosed = -1,
    mwin_boxFirst = 0,
    mwin_boxSecond = 1,
} mwinBoxButton;

// Shows a checked def and waits: the button it was answered with in
// *buttonOut, written only on success. As mwinShowMessageBox otherwise.
mwinResult mwinPlatformMessageBox(const mwinMessageBoxDef* def, mwinBoxButton* buttonOut);

#endif // MAUL_WINDOW_SRC_MESSAGE_BOX_H
