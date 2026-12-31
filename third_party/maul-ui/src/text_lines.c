// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A block's lines kept between layouts. Lines never cross a mandatory
// break, and a paragraph's sums start from its own start, so its lines,
// their widths and their glyphs' widths are its own: an edit breaks again
// the paragraphs it reached, as shaping shapes them again. A block whose
// spans set run styles has lines of their own heights and is broken whole
// each time, as it is shaped.

#include "text_lines.h"

#include "invariant.h"
#include "minmax.h"
#include "text_service.h"

#include <math.h>
#include <string.h>

MUI_NODISCARD static bool Matches(const muiLineCache* cache, const muiTextBlock* block,
                                  const muiLineScale* scale, muiBreakMode mode, float width)
{
    return cache->shaping == block->shapings && cache->size == scale->size &&
           cache->spacing == scale->spacing && (mode != mui_breakWrap || cache->width == width);
}

// The first of count lines starting at or past an offset.
static uint32_t LineFrom(const muiTextLine* lines, uint32_t count, uint32_t offset)
{
    uint32_t low = 0;
    uint32_t high = count;
    while (low < high)
    {
        uint32_t middle = low + (high - low) / 2;
        low = lines[middle].start < offset ? middle + 1 : low;
        high = lines[middle].start < offset ? high : middle;
    }
    return low;
}

// Makes room for count lines at first in a cache whose lines from after
// on (tail of them) move there, by delta bytes.
MUI_NODISCARD static bool MakeRoom(const muiAllocator* allocator, muiLineCache* cache,
                                   uint32_t first, uint32_t count, uint32_t after, uint32_t tail,
                                   int64_t delta)
{
    uint64_t total = (uint64_t)first + count + tail;
    if (!muiReserveItems(allocator, &cache->lines, total + 1u, cache->count, sizeof(muiTextLine)) ||
        !muiReserveItems(allocator, &cache->widths, total + 1u, cache->count, sizeof(float)))
    {
        return false;
    }
    muiTextLine* lines = cache->lines.data;
    float* widths = cache->widths.data;
    if (tail != 0)
    {
        memmove(lines + first + count, lines + after, tail * sizeof(muiTextLine));
        memmove(widths + first + count, widths + after, tail * sizeof(float));
    }
    for (uint32_t i = first + count; i < total; i++)
    {
        // A line after the edit moves by its change and stays in the text.
        MUI_ASSERT((int64_t)lines[i].start + delta >= 0);
        lines[i].start = (uint32_t)((int64_t)lines[i].start + delta);
        lines[i].end = (uint32_t)((int64_t)lines[i].end + delta);
        lines[i].next = (uint32_t)((int64_t)lines[i].next + delta);
    }
    cache->count = (uint32_t)total;
    return true;
}

// The widest of count widths, each 0 or more. Four at a time, each its
// own maximum, so that no comparison waits for the one before it.
static float Widest(const float* widths, uint32_t count)
{
    float widest[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t i = 0;
    for (; count - i >= 4; i += 4)
    {
        for (uint32_t lane = 0; lane < 4; lane++)
        {
            widest[lane] = muiMax(widest[lane], widths[i + lane]);
        }
    }
    for (; i < count; i++)
    {
        widest[0] = muiMax(widest[0], widths[i]);
    }
    return muiMax(muiMax(widest[0], widest[1]), muiMax(widest[2], widest[3]));
}

// Breaks again the cache's stale paragraphs, all of them when it was
// made for another shaping, line scale or width.
MUI_NODISCARD static bool Refresh(muiParagraph* paragraph, muiLineCache* cache, muiBreakMode mode,
                                  float width)
{
    const muiTextBlock* block = paragraph->block;
    muiTextService* service = paragraph->service;
    if (!Matches(cache, block, &paragraph->scale, mode, width))
    {
        *cache = (muiLineCache){cache->lines,
                                cache->widths,
                                0,
                                block->length,
                                block->shapings,
                                paragraph->scale.size,
                                paragraph->scale.spacing,
                                width,
                                0.0f,
                                {true, 0, block->length}};
    }
    if (!cache->stale.on)
    {
        return true;
    }
    uint32_t start = cache->stale.start;
    uint32_t end = cache->stale.end;
    int64_t delta = (int64_t)block->length - (int64_t)cache->length;
    uint64_t capacity = (uint64_t)muiCountBreaksWithin(block, start, end) + 1u;
    if (!muiReserveItems(&service->allocator, &service->lines, capacity, 0, sizeof(muiTextLine)))
    {
        return false;
    }
    muiTextLine* region = service->lines.data;
    uint32_t count = muiBreakLinesWithin(block, &paragraph->scale, mode, width, start, end, region,
                                         (uint32_t)capacity);
    // A line ends at a break opportunity or the region's end, each at most
    // once.
    MUI_ASSERT(count <= capacity);
    // The lines before the paragraphs, and those after, the text's empty
    // last line among them unless they reach the end, which breaks it.
    const muiTextLine* old = cache->lines.data;
    uint32_t first = LineFrom(old, cache->count, start);
    uint32_t after = end == block->length
                         ? cache->count
                         : LineFrom(old, cache->count, (uint32_t)((int64_t)end - delta));
    // The stale region begins and ends at the same place of the old text
    // as of the new, moved by the edit.
    MUI_ASSERT(first <= after && after <= cache->count);
    if (!MakeRoom(&service->allocator, cache, first, count, after, cache->count - after, delta))
    {
        return false;
    }
    muiTextLine* lines = cache->lines.data;
    float* widths = cache->widths.data;
    memcpy(lines + first, region, count * sizeof(muiTextLine));
    for (uint32_t i = first; i < first + count; i++)
    {
        muiLineGlyphs glyphs;
        if (!muiGetLineGlyphs(paragraph, &lines[i], &glyphs))
        {
            cache->shaping = 0;
            return false;
        }
        widths[i] = glyphs.width;
    }
    cache->widest = Widest(widths, cache->count);
    cache->length = block->length;
    cache->stale.on = false;
    return true;
}

// The cache of a mode, refreshed.
static muiLineCache* Kept(muiParagraph* paragraph, muiBreakMode mode, float width)
{
    MUI_ASSERT(mode < MUI_LINE_CACHES);
    muiLineCache* cache = &paragraph->block->lineCaches[mode];
    if (!Refresh(paragraph, cache, mode, width))
    {
        paragraph->service->failures++;
        return nullptr;
    }
    return cache;
}

bool muiLayLines(muiParagraph* paragraph, muiBreakMode mode, float width, uint32_t* countOut)
{
    if (paragraph->block->runStyleCount != 0)
    {
        return muiBreakParagraph(paragraph, mode, width, countOut);
    }
    muiTextService* service = paragraph->service;
    const muiLineCache* cache = Kept(paragraph, mode, width);
    if (cache == nullptr || !muiReserveItems(&service->allocator, &service->lines,
                                             (uint64_t)cache->count + 1u, 0, sizeof(muiTextLine)))
    {
        service->failures += cache != nullptr ? 1u : 0u;
        return false;
    }
    muiTextLine* lines = service->lines.data;
    memcpy(lines, cache->lines.data, cache->count * sizeof(muiTextLine));
    // Every line as tall as the paragraph's, as muiBreakParagraph places
    // them with no run styles.
    for (uint32_t i = 0; i < cache->count; i++)
    {
        lines[i].top = (float)i * paragraph->lineHeight;
        lines[i].height = paragraph->lineHeight;
        lines[i].baseline = lines[i].top + paragraph->baseline;
    }
    *countOut = cache->count;
    return true;
}

bool muiMeasureLines(muiParagraph* paragraph, muiBreakMode mode, float width, float* widestOut,
                     float* heightOut)
{
    uint32_t count = 0;
    if (paragraph->block->runStyleCount != 0)
    {
        if (!muiBreakParagraph(paragraph, mode, width, &count))
        {
            return false;
        }
        const muiTextLine* lines = paragraph->service->lines.data;
        float widest = 0.0f;
        for (uint32_t i = 0; i < count; i++)
        {
            muiLineGlyphs glyphs;
            if (!muiGetLineGlyphs(paragraph, &lines[i], &glyphs))
            {
                return false;
            }
            widest = muiMax(widest, glyphs.width);
        }
        *widestOut = widest;
        *heightOut = muiParagraphHeight(lines, count);
        return true;
    }
    const muiLineCache* cache = Kept(paragraph, mode, width);
    if (cache == nullptr)
    {
        return false;
    }
    *widestOut = cache->widest;
    // As the last line's top and height add up.
    *heightOut = cache->count != 0
                     ? (float)(cache->count - 1u) * paragraph->lineHeight + paragraph->lineHeight
                     : 0.0f;
    return true;
}
