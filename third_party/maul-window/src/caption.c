// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The frame's caption, as plain pixels (caption.h).

#include "caption.h"

#include <math.h>

// The size of a button's glyph, in logical units, and how far from a
// button's middle, each way, a pixel can be covered by it: half the
// glyph and a unit, with one to spare.
#define GLYPH 10
#define REACH (GLYPH / 2.0f + 2.0f)

// The distance from a point to a segment.
static float SegmentDistance(float x, float y, float ax, float ay, float bx, float by)
{
    float dx = bx - ax;
    float dy = by - ay;
    float t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float ex = x - (ax + t * dx);
    float ey = y - (ay + t * dy);
    return sqrtf(ex * ex + ey * ey);
}

// The distance from a point to the outline of a square centered at the
// origin.
static float SquareDistance(float x, float y, float half)
{
    return fabsf(fmaxf(fabsf(x) - half, fabsf(y) - half));
}

// How much of a pixel a button's glyph covers, from its center in the
// glyph's units, for a line half a unit thick.
static float Coverage(int button, bool maximized, float x, float y, float pixel)
{
    float half = GLYPH / 2.0f;
    float distance = 0.0f;
    switch (button)
    {
    case mwin_captionClose:
        distance = fminf(SegmentDistance(x, y, -half, -half, half, half),
                         SegmentDistance(x, y, -half, half, half, -half));
        break;
    case mwin_captionMaximize:
        // Restoring shows two squares, one behind the other.
        distance = maximized ? fminf(SquareDistance(x + 1.5f, y - 1.5f, half - 1.5f),
                                     SquareDistance(x - 1.5f, y + 1.5f, half - 1.5f))
                             : SquareDistance(x, y, half);
        break;
    default:
        distance = SegmentDistance(x, y, -half, 0.0f, half, 0.0f);
        break;
    }
    float coverage = (0.5f + pixel / 2.0f - distance) / pixel;
    return coverage < 0.0f ? 0.0f : (coverage > 1.0f ? 1.0f : coverage);
}

// A color over another by an amount, opaque. An amount of 0 or 1 gives
// one of the two whole.
static uint32_t Blend(uint32_t under, uint32_t over, float amount)
{
    if (amount <= 0.0f || amount >= 1.0f)
    {
        return (amount <= 0.0f ? under : over) | 0xFF000000u;
    }
    uint32_t result = 0xFF000000u;
    for (int shift = 0; shift < 24; shift += 8)
    {
        float a = (float)((under >> shift) & 0xFFu);
        float b = (float)((over >> shift) & 0xFFu);
        result |= (uint32_t)lroundf(a + (b - a) * amount) << shift;
    }
    return result;
}

// The buttons' pixels in a row from column first: each button's color,
// with its glyph over it where the glyph can reach.
static void DrawButtons(uint32_t* row, int32_t first, int32_t width, int32_t height, int32_t y,
                        int32_t scale, int32_t size, const mwinCaptionPalette* palette, int hover,
                        bool maximized)
{
    float gy = ((float)y + 0.5f - (float)height / 2.0f) / (float)scale;
    // Every glyph lies within GLYPH / 2 of its button's middle each way,
    // and a pixel at least a unit from it, at a scale of 1 or more, is
    // not covered: its distance is not worked out.
    bool reached = fabsf(gy) <= REACH;
    for (int32_t button = 0; button < mwin_captionButtons; button++)
    {
        int64_t right = (int64_t)width - (int64_t)button * size;
        int64_t left = right - size > first ? right - size : first;
        bool closeHover = button == mwin_captionClose && hover == mwin_captionClose;
        uint32_t color = button == hover ? (closeHover ? palette->closeHover : palette->hover)
                                         : palette->background;
        uint32_t glyph = closeHover ? palette->closeGlyph : palette->glyph;
        float cx = (float)(width - button * size) - (float)size / 2.0f;
        for (int64_t x = left; x < right; x++)
        {
            float gx = ((float)x + 0.5f - cx) / (float)scale;
            row[x] =
                reached && fabsf(gx) <= REACH
                    ? Blend(color, glyph, Coverage(button, maximized, gx, gy, 1.0f / (float)scale))
                    : color | 0xFF000000u;
        }
    }
}

void mwinDrawCaption(uint32_t* pixels, int32_t width, int32_t height, int32_t scale, int32_t size,
                     const mwinCaptionPalette* palette, int hover, bool maximized)
{
    if (width <= 0 || height <= 0 || scale <= 0 || size <= 0)
    {
        return;
    }
    // The columns left of the buttons hold the background alone.
    int64_t buttons = (int64_t)size * mwin_captionButtons;
    int32_t first = width > buttons ? (int32_t)(width - buttons) : 0;
    uint32_t background = palette->background;
    for (int32_t y = 0; y < height; y++)
    {
        uint32_t* row = pixels + (size_t)y * (size_t)width;
        for (int32_t x = 0; x < first; x++)
        {
            row[x] = background;
        }
        DrawButtons(row, first, width, height, y, scale, size, palette, hover, maximized);
    }
}
