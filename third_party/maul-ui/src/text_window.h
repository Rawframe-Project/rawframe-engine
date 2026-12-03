// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Whether shaping a window around an edit again kept the glyphs of the
// rest of its paragraph (src/text_shape.c).

#ifndef MAUL_UI_SRC_TEXT_WINDOW_H
#define MAUL_UI_SRC_TEXT_WINDOW_H

#include "text_block.h"

#include <stdbool.h>
#include <stdint.h>

// A paragraph being shaped again around an edit: the paragraph, from
// start up to end of the text now, the window shaped again within it,
// and the change in length, by which the old text's offsets after the
// window move.
typedef struct muiTextWindow
{
    uint32_t start;
    uint32_t end;
    uint32_t from;
    uint32_t to;
    int64_t delta;
} muiTextWindow;

// Whether the window's new glyphs, of items and glyphs as shaped now, are
// the old ones of the block glyph for glyph where its unchanged text is
// more than a few bytes from the clusters holding the block's changed
// bytes, with at least one glyph so compared on each side the paragraph
// keeps old glyphs. An edit can reach past any margin, as an inserted
// regional indicator pairs every one after it anew, or a letter changes
// the joining of the next across marks; then they differ there, or no
// glyph of the window lies far enough from the change to show that its
// reach ended.
MUI_NODISCARD bool muiWindowSettled(const muiTextBlock* block, const muiTextWindow* window,
                                    const muiTextItem* items, uint32_t itemCount,
                                    const muiShapedGlyph* glyphs, uint32_t glyphCount);

#endif // MAUL_UI_SRC_TEXT_WINDOW_H
