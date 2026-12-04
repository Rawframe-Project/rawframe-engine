// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The font each byte of a text block is drawn in: the first in the
// chain, or a run style's order, that has every character of its
// grapheme cluster, characters of no one script staying in the font
// before them.

#include "text_faces.h"

#include "font_store.h"

#include "maul-unicode/encoding.h"
#include "maul-unicode/properties.h"
#include "maul-unicode/segment.h"

#include <hb.h>
#include <string.h>

enum
{
    // The characters of a cluster whose fonts are looked at.
    MAX_CLUSTER_POINTS = 32,
};

// Whether a font has a glyph for every character of a cluster that
// draws: default ignorables and controls are passed over.
MUI_NODISCARD static bool Covers(const muiFont* font, const uint32_t* points, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
    {
        hb_codepoint_t glyph = 0;
        if (!hb_font_get_nominal_glyph(font->shapingFont, points[i], &glyph))
        {
            return false;
        }
    }
    return true;
}

// Whether a run style's order holds a face.
MUI_NODISCARD static bool Holds(const uint8_t* order, uint32_t count, int64_t face)
{
    for (uint32_t i = 0; i < count; i++)
    {
        if (order[i] == face)
        {
            return true;
        }
    }
    return false;
}

// The place in the chain of the font a cluster of characters, those that
// draw, is drawn in, tried in a run style's order, given the font before
// it, or none (-1).
static uint32_t ChooseFace(const muiFontChain* chain, const uint8_t* order, uint32_t faces,
                           const uint32_t* points, uint32_t count, int64_t before)
{
    if (!Holds(order, faces, before))
    {
        before = -1;
    }
    if (count == 0)
    {
        return before >= 0 ? (uint32_t)before : order[0];
    }
    // Characters of no one script stay in the font before them.
    muniScript script = muniGetScript(points[0]);
    bool common = script == MUNI_SCRIPT_COMMON || script == MUNI_SCRIPT_INHERITED;
    if (common && before >= 0 && Covers(chain->fonts[before], points, count))
    {
        return (uint32_t)before;
    }
    for (uint32_t i = 0; i < faces; i++)
    {
        if (Covers(chain->fonts[order[i]], points, count))
        {
            return order[i];
        }
    }
    // None has them all: the first with the first character, else the
    // font before, else the first font.
    for (uint32_t i = 0; i < faces; i++)
    {
        if (Covers(chain->fonts[order[i]], points, 1))
        {
            return order[i];
        }
    }
    return common && before >= 0 ? (uint32_t)before : order[0];
}

bool muiChooseFaces(const muiTextBlock* block, const muiRunChains* chains, uint32_t first,
                    uint32_t last)
{
    const muiFontChain* chain = &chains->chain;
    if (chain->count == 1 && block->runStyleCount == 0)
    {
        return true;
    }
    uint8_t* faces = (uint8_t*)block->faces.data + first;
    memset(faces, 0, last - first);
    const char* text = (const char*)block->text.data + first;
    uint32_t length = last - first;
    muniSegmentIterator graphemes;
    if (muniInitGraphemeIterator(&graphemes, text, length, false) != muni_success)
    {
        return false;
    }
    int64_t before = -1;
    size_t start = 0;
    size_t end = 0;
    while (muniSegmentIterator_NextBreak(&graphemes, &end) == muni_success)
    {
        if (end == 0)
        {
            continue;
        }
        // The cluster's characters that draw, as many as fit; a cluster
        // longer than that is judged by its start.
        uint32_t points[MAX_CLUSTER_POINTS];
        uint32_t count = 0;
        for (size_t at = start; at < end && count < MAX_CLUSTER_POINTS;)
        {
            uint32_t point = 0;
            size_t size = 1;
            (void)muniDecodeUtf8(text + at, end - at, &point, &size);
            if (!muniIsDefaultIgnorable(point) && muniGetGeneralCategory(point) != muni_gcCc)
            {
                points[count++] = point;
            }
            at += size;
        }
        uint32_t style = muiRunOf(block, first + (uint32_t)start);
        uint32_t face = ChooseFace(chain, chains->order[style], chains->orderCount[style], points,
                                   count, before);
        memset(faces + start, (int)face, end - start);
        before = face;
        start = end;
    }
    return true;
}
