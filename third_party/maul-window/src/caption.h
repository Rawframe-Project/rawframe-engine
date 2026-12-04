// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The caption of the frame the Wayland backend draws (wayland_frame.h),
// as plain pixels, so that it is tested on any platform: the
// background, and from the right the close, maximize and minimize
// buttons, each a square as tall as the caption with its glyph drawn
// with coverage. The background left of the buttons is filled whole,
// a row at a time; a button's pixels away from its glyph take the
// button's color without a blend. The frame draws its buttons alone
// with it, as a surface of their own over the caption's.

#ifndef MAUL_WINDOW_SRC_CAPTION_H
#define MAUL_WINDOW_SRC_CAPTION_H

#include "maul-window/base.h"

// The caption buttons, from the right.
enum
{
    mwin_captionClose = 0,
    mwin_captionMaximize = 1,
    mwin_captionMinimize = 2,
    mwin_captionButtons = 3,
};

// The caption's colors, premultiplied ARGB.
typedef struct mwinCaptionPalette
{
    uint32_t background;
    uint32_t glyph;
    uint32_t hover;
    uint32_t closeHover;
    uint32_t closeGlyph;
} mwinCaptionPalette;

// Draws a caption of width by height pixels, rows of width pixels, at a
// scale, its buttons size pixels wide, with the button under the pointer
// (-1 for none) shown and the maximize button as a restore one for a
// maximized window. The background left of the buttons is the
// palette's as given; a button's pixels are opaque.
void mwinDrawCaption(uint32_t* pixels, int32_t width, int32_t height, int32_t scale, int32_t size,
                     const mwinCaptionPalette* palette, int hover, bool maximized);

#endif // MAUL_WINDOW_SRC_CAPTION_H
