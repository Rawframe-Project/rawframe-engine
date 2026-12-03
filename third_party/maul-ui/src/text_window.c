// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Whether a window shaped again around an edit settled: its glyphs away
// from the change are the old ones, so the old glyphs kept outside it
// are what shaping the whole paragraph would give.

#include "text_window.h"

enum
{
    // The unchanged bytes beside the clusters an edit changed whose
    // glyphs may change with it: the window's other unchanged bytes must
    // keep their old glyphs.
    WINDOW_NEAR = 16
};

// Glyphs of some items, those of clusters from first up to last, in the
// items' order and each item's visual order.
typedef struct GlyphWalk
{
    const muiTextItem* items;
    uint32_t count;
    const muiShapedGlyph* glyphs;
    uint32_t first;
    uint32_t last;
    uint32_t item;
    uint32_t glyph;
} GlyphWalk;

static const muiShapedGlyph* NextGlyph(GlyphWalk* walk)
{
    for (; walk->item < walk->count; walk->item++, walk->glyph = 0)
    {
        const muiTextItem* item = &walk->items[walk->item];
        if (item->end <= walk->first || item->start >= walk->last)
        {
            continue;
        }
        while (walk->glyph < item->glyphCount)
        {
            const muiShapedGlyph* glyph = &walk->glyphs[item->firstGlyph + walk->glyph++];
            if (glyph->cluster >= walk->first && glyph->cluster < walk->last)
            {
                return glyph;
            }
        }
    }
    return nullptr;
}

// Whether the new glyphs of the clusters from first up to last are the
// old ones from first - delta, glyph for glyph; seen counts those
// compared.
MUI_NODISCARD static bool SameStretch(const muiTextBlock* block, const muiTextItem* items,
                                      uint32_t itemCount, const muiShapedGlyph* glyphs,
                                      uint32_t first, uint32_t last, int64_t delta, uint32_t* seen)
{
    GlyphWalk now = {items, itemCount, glyphs, first, last, 0, 0};
    GlyphWalk old = {block->items.data,
                     block->itemCount,
                     block->glyphs.data,
                     (uint32_t)((int64_t)first - delta),
                     (uint32_t)((int64_t)last - delta),
                     0,
                     0};
    *seen = 0;
    for (;; (*seen)++)
    {
        const muiShapedGlyph* a = NextGlyph(&now);
        const muiShapedGlyph* b = NextGlyph(&old);
        if (a == nullptr || b == nullptr)
        {
            return a == b;
        }
        if (a->id != b->id || (int64_t)a->cluster != (int64_t)b->cluster + delta ||
            a->advance != b->advance || a->offsetX != b->offsetX || a->offsetY != b->offsetY)
        {
            return false;
        }
    }
}

bool muiWindowSettled(const muiTextBlock* block, const muiTextWindow* window,
                      const muiTextItem* items, uint32_t itemCount, const muiShapedGlyph* glyphs,
                      uint32_t glyphCount)
{
    // The clusters of the new shaping holding the changed bytes: from the
    // last to start at or before the change's start up to the first to
    // start at or after its end, within the window.
    uint32_t first = window->from;
    uint32_t last = window->to;
    for (uint32_t i = 0; i < glyphCount; i++)
    {
        uint32_t cluster = glyphs[i].cluster;
        if (cluster > first && cluster <= block->changed.start)
        {
            first = cluster;
        }
        if (cluster < last && cluster >= block->changed.end)
        {
            last = cluster;
        }
    }
    // The window's unchanged bytes away from them, before and after.
    uint32_t before = first >= window->from + WINDOW_NEAR ? first - WINDOW_NEAR : window->from;
    uint32_t after = last + WINDOW_NEAR <= window->to ? last + WINDOW_NEAR : window->to;
    uint32_t seenBefore = 0;
    uint32_t seenAfter = 0;
    return SameStretch(block, items, itemCount, glyphs, window->from, before, 0, &seenBefore) &&
           SameStretch(block, items, itemCount, glyphs, after, window->to, window->delta,
                       &seenAfter) &&
           (window->from == window->start || seenBefore > 0) &&
           (window->to == window->end || seenAfter > 0);
}
