// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Shaping a text block. Buffers carry no language, so the result does not
// depend on the process's locale.

#include "text_shape.h"

#include "font_instance.h"
#include "invariant.h"
#include "text_blocks.h"
#include "text_faces.h"
#include "text_window.h"

#include "maul-unicode/bidi.h"
#include "maul-unicode/encoding.h"
#include "maul-unicode/properties.h"

#include <hb.h>
#include <string.h>

enum
{
    // The characters HarfBuzz reads as context on each side of an item,
    // its HB_BUFFER_CONTEXT_LENGTH, and the bytes they can take.
    CONTEXT_POINTS = 5,
    CONTEXT_BYTES = CONTEXT_POINTS * 4
};

// The bidi levels of a paragraph's bytes from start up to end, each of
// Maul Unicode's paragraphs within them with the base direction.
MUI_NODISCARD static bool ResolveLevels(muiTextService* service, muiTextBlock* block,
                                        uint32_t start, uint32_t end, bool rtl)
{
    if (!muiReserve(&service->allocator, &service->workspace, end - start + 1u))
    {
        return false;
    }
    const char* text = block->text.data;
    uint8_t* levels = block->levels.data;
    muniBidiDirection direction = rtl ? muni_bidiRightToLeft : muni_bidiLeftToRight;
    for (uint32_t offset = start; offset < end;)
    {
        size_t paragraph = 0;
        uint8_t level = 0;
        if (muniResolveBidi(text + offset, end - offset, direction, levels + offset,
                            service->workspace.data, &paragraph, &level) != muni_success ||
            paragraph == 0)
        {
            return false;
        }
        offset += (uint32_t)paragraph;
    }
    return true;
}

// The first script run ending past an offset.
static uint32_t ScriptAt(const muiTextBlock* block, uint32_t offset)
{
    const muiTextScript* scripts = block->scripts.data;
    uint32_t low = 0;
    uint32_t high = block->scriptCount;
    while (low < high)
    {
        uint32_t middle = low + (high - low) / 2;
        low = scripts[middle].end <= offset ? middle + 1 : low;
        high = scripts[middle].end <= offset ? high : middle;
    }
    return low;
}

// Splits a paragraph's bytes from first up to last where the level,
// script, font or run style changes; writes the items when items is not
// NULL, and returns their count.
static uint32_t SplitItems(const muiTextBlock* block, const muiFontChain* chain, uint32_t first,
                           uint32_t last, muiTextItem* items)
{
    const uint8_t* levels = block->levels.data;
    // With one font in the chain and one style, every byte is in it.
    const uint8_t* faces =
        chain->count > 1 || block->runStyleCount != 0 ? block->faces.data : nullptr;
    const muiTextScript* scripts = block->scripts.data;
    uint32_t count = 0;
    uint32_t script = ScriptAt(block, first);
    for (uint32_t start = first; start < last;)
    {
        while (scripts[script].end <= start)
        {
            script++;
        }
        uint32_t end = start + 1;
        uint32_t face = faces != nullptr ? faces[start] : 0;
        uint32_t style = muiRunOf(block, start);
        while (end < scripts[script].end && levels[end] == levels[start] &&
               (faces == nullptr || faces[end] == face) && muiRunOf(block, end) == style)
        {
            end++;
        }
        if (items != nullptr)
        {
            items[count] = (muiTextItem){
                .start = start,
                .end = end,
                .level = levels[start],
                .script = scripts[script].script,
                .face = face,
                .units = chain->fonts[face]->metrics.unitsPerEm,
                .style = style,
                .scale = muiRunScale(block, style),
            };
        }
        count++;
        start = end;
    }
    return count;
}

// Glyphs being appended to: the buffer, how many it holds, and the
// per-byte unsafe-to-break marks to set, if any.
typedef struct Output
{
    muiBuffer* glyphs;
    uint32_t* count;
    uint8_t* unsafe;
} Output;

// Decodes at most most characters of a text from at up to end as the
// rest of the library reads them, an ill-formed sequence's maximal
// subpart as one U+FFFD as the Encoding Standard has it, into points and
// the byte each starts at into starts; their count.
static uint32_t Decode(const char* text, uint32_t at, uint32_t end, uint32_t most, uint32_t* points,
                       uint32_t* starts)
{
    uint32_t count = 0;
    while (at < end && count < most)
    {
        uint32_t point = 0;
        size_t size = 1;
        (void)muniDecodeUtf8(text + at, end - at, &point, &size);
        points[count] = point;
        starts[count++] = at;
        at += (uint32_t)size;
    }
    return count;
}

// Shapes bytes from to up to to of a piece of text as one item of the
// level and script, the piece being the context, and appends its glyphs
// with clusters as offsets in the whole text, which starts offset bytes
// before the piece; an item starting at begins or ending at ends starts
// or ends the text for HarfBuzz.
MUI_NODISCARD static bool ShapeWithin(muiTextService* service, hb_buffer_t* buffer, hb_font_t* font,
                                      const muiTextBlock* block, uint32_t offset, uint32_t length,
                                      uint32_t begins, uint32_t ends, const muiTextItem* range,
                                      Output* out)
{
    hb_buffer_clear_contents(buffer);
    hb_buffer_set_direction(buffer, (range->level & 1) != 0 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(buffer, (hb_script_t)range->script);
    // Default ignorables, such as bidi controls, draw nothing, so they
    // get no glyphs.
    unsigned int flags = HB_BUFFER_FLAG_REMOVE_DEFAULT_IGNORABLES;
    flags |= range->start == begins ? HB_BUFFER_FLAG_BOT : 0u;
    flags |= range->end == ends ? HB_BUFFER_FLAG_EOT : 0u;
    hb_buffer_set_flags(buffer, (hb_buffer_flags_t)flags);
    // HarfBuzz's own UTF-8 decoding would make each byte of an ill-formed
    // sequence a U+FFFD and a cluster of its own, so the item goes in as
    // the code points the rest of the library reads, with the context
    // before and after it that the piece has.
    uint32_t itemBytes = range->end - range->start;
    if (!muiReserveItems(&service->allocator, &service->shapePoints,
                         ((uint64_t)itemBytes + CONTEXT_BYTES + CONTEXT_POINTS) * 2u, 0,
                         sizeof(uint32_t)))
    {
        return false;
    }
    uint32_t* points = service->shapePoints.data;
    uint32_t* starts = points + itemBytes + CONTEXT_BYTES + CONTEXT_POINTS;
    uint32_t first = range->start - offset < CONTEXT_BYTES ? offset : range->start - CONTEXT_BYTES;
    while (first < range->start && !muiIsCharacterStart(block, first))
    {
        first++;
    }
    const char* text = block->text.data;
    uint32_t before = Decode(text, first, range->start, CONTEXT_BYTES, points, starts);
    uint32_t inside =
        Decode(text, range->start, range->end, itemBytes, points + before, starts + before);
    uint32_t after = Decode(text, range->end, offset + length, CONTEXT_POINTS,
                            points + before + inside, starts + before + inside);
    hb_buffer_add_codepoints(buffer, points, (int)(before + inside + after), before, (int)inside);
    hb_shape(font, buffer, nullptr, 0);
    if (!hb_buffer_allocation_successful(buffer))
    {
        return false;
    }
    unsigned int count = hb_buffer_get_length(buffer);
    if (!muiReserveItems(&service->allocator, out->glyphs, (uint64_t)*out->count + count,
                         *out->count, sizeof(muiShapedGlyph)))
    {
        return false;
    }
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, nullptr);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, nullptr);
    muiShapedGlyph* glyphs = (muiShapedGlyph*)out->glyphs->data + *out->count;
    // A damaged font's cmap or substitutions can name a glyph it does not
    // have: its missing glyph is drawn instead.
    unsigned int glyphCount = hb_face_get_glyph_count(hb_font_get_face(font));
    for (unsigned int i = 0; i < count; i++)
    {
        // HarfBuzz's clusters are the indexes of the item's code points,
        // never of its context's.
        MUI_ASSERT(infos[i].cluster >= before && infos[i].cluster < before + inside);
        uint32_t cluster = starts[infos[i].cluster];
        uint32_t glyph = infos[i].codepoint < glyphCount ? infos[i].codepoint : 0;
        glyphs[i] = (muiShapedGlyph){glyph, cluster, positions[i].x_advance, positions[i].x_offset,
                                     positions[i].y_offset};
        if (out->unsafe != nullptr &&
            (hb_glyph_info_get_glyph_flags(&infos[i]) & HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0)
        {
            out->unsafe[cluster] = 1;
        }
    }
    *out->count += count;
    return true;
}

// ShapeWithin for a line of the whole text.
MUI_NODISCARD static bool ShapeRange(muiTextService* service, hb_buffer_t* buffer, hb_font_t* font,
                                     const muiTextBlock* block, uint32_t offset, uint32_t length,
                                     const muiTextItem* range, Output* out)
{
    return ShapeWithin(service, buffer, font, block, offset, length, 0, block->length, range, out);
}

static hb_buffer_t* MakeBuffer(const muiTextService* service)
{
    hb_buffer_t* buffer = hb_buffer_create();
    if (!hb_buffer_allocation_successful(buffer))
    {
        hb_buffer_destroy(buffer);
        return nullptr;
    }
    hb_buffer_set_unicode_funcs(buffer, service->unicode);
    return buffer;
}

// Sums of a paragraph's advances, in ems, and of its cluster starts,
// before each of its bytes from first up to last and at last, from 0 at
// first. A cluster's advance counts at its first byte.
static void SumAdvances(muiTextBlock* block, uint32_t first, uint32_t last,
                        const muiTextItem* items, uint32_t itemCount, const muiShapedGlyph* glyphs)
{
    double* advances = (double*)block->advances.data + first;
    uint32_t* clusters = (uint32_t*)block->clusters.data + first;
    uint32_t length = last - first;
    memset(advances, 0, (length + 1u) * sizeof(double));
    memset(clusters, 0, (length + 1u) * sizeof(uint32_t));
    for (uint32_t k = 0; k < itemCount; k++)
    {
        const muiShapedGlyph* own = glyphs + items[k].firstGlyph;
        // In ems of the node's size: a run's own size over it.
        double perUnit = (double)items[k].scale / (double)items[k].units;
        for (uint32_t i = 0; i < items[k].glyphCount; i++)
        {
            advances[own[i].cluster - first + 1] += (double)own[i].advance * perUnit;
            clusters[own[i].cluster - first + 1] = 1;
        }
    }
    for (uint32_t i = 1; i <= length; i++)
    {
        advances[i] += advances[i - 1];
        clusters[i] += clusters[i - 1];
    }
}

// The HarfBuzz font of an item's face in a chain.
static hb_font_t* ShaperOf(const muiFontChain* chain, const muiTextItem* item)
{
    return muiShapingFontOf(chain->fonts[item->face], chain->keys[item->face]);
}

// What shaping a region of whole paragraphs makes: its items and glyphs,
// apart from the block's; the per-byte tables go into the block's.
typedef struct Region
{
    muiBuffer items;
    uint32_t itemCount;
    muiBuffer glyphs;
    uint32_t glyphCount;
} Region;

static void FreeRegion(const muiAllocator* allocator, Region* region)
{
    muiFreeBuffer(allocator, &region->items);
    muiFreeBuffer(allocator, &region->glyphs);
}

// Shapes a paragraph from first up to last on its own: its levels,
// fonts, items and glyphs, HarfBuzz taking it as the whole text, and its
// sums, appended to a region.
MUI_NODISCARD static bool ShapeParagraph(muiTextService* service, muiTextBlock* block,
                                         const muiRunChains* chains, bool rtl, uint32_t first,
                                         uint32_t last, hb_buffer_t* buffer, Region* region)
{
    const muiFontChain* chain = &chains->chain;
    if (!ResolveLevels(service, block, first, last, rtl) ||
        !muiChooseFaces(block, chains, first, last))
    {
        return false;
    }
    memset((uint8_t*)block->unsafe.data + first, 0, last - first);
    uint32_t count = SplitItems(block, chain, first, last, nullptr);
    uint32_t kept = region->itemCount;
    if (!muiReserveItems(&service->allocator, &region->items, (uint64_t)kept + count + 1u, kept,
                         sizeof(muiTextItem)))
    {
        return false;
    }
    muiTextItem* items = (muiTextItem*)region->items.data + kept;
    (void)SplitItems(block, chain, first, last, items);
    region->itemCount += count;
    bool shaped = true;
    Output out = {&region->glyphs, &region->glyphCount, block->unsafe.data};
    for (uint32_t i = 0; shaped && i < count; i++)
    {
        items[i].firstGlyph = region->glyphCount;
        hb_font_t* shaper = ShaperOf(chain, &items[i]);
        shaped = shaper != nullptr && ShapeWithin(service, buffer, shaper, block, first,
                                                  last - first, first, last, &items[i], &out);
        items[i].glyphCount = region->glyphCount - items[i].firstGlyph;
    }
    if (shaped)
    {
        SumAdvances(block, first, last, items, count, region->glyphs.data);
    }
    return shaped;
}

// Shapes the paragraphs from start up to end into a region; the block's
// per-byte tables hold room for its whole text.
MUI_NODISCARD static bool ShapeRegion(muiTextService* service, muiTextBlock* block,
                                      const muiRunChains* chains, bool rtl, uint32_t start,
                                      uint32_t end, Region* region)
{
    hb_buffer_t* buffer = MakeBuffer(service);
    bool shaped = buffer != nullptr;
    const char* text = block->text.data;
    // An empty text's sums are its start's.
    ((double*)block->advances.data)[start] = 0.0;
    ((uint32_t*)block->clusters.data)[start] = 0;
    for (uint32_t at = start; shaped && at < end;)
    {
        uint32_t next = muiParagraphEnd(text, end, at);
        shaped = ShapeParagraph(service, block, chains, rtl, at, next, buffer, region);
        at = next;
    }
    hb_buffer_destroy(buffer);
    // The sums at the region's end start the paragraph after it.
    if (shaped && end < block->length)
    {
        ((double*)block->advances.data)[end] = 0.0;
        ((uint32_t*)block->clusters.data)[end] = 0;
    }
    return shaped;
}

// Room in the block's per-byte tables for its text, keeping kept entries.
MUI_NODISCARD static bool ReserveTables(muiTextService* service, muiTextBlock* block,
                                        const muiFontChain* chain, size_t kept)
{
    const muiAllocator* allocator = &service->allocator;
    size_t entries = (size_t)block->length + 1u;
    bool faces = chain->count > 1 || block->runStyleCount != 0;
    return muiReserveKeeping(allocator, &block->levels, entries, kept) &&
           (!faces || muiReserveKeeping(allocator, &block->faces, entries, kept)) &&
           muiReserveKeeping(allocator, &block->unsafe, entries, kept) &&
           muiReserveItems(allocator, &block->advances, entries, kept, sizeof(double)) &&
           muiReserveItems(allocator, &block->clusters, entries, kept, sizeof(uint32_t));
}

// Shapes the block's whole text.
MUI_NODISCARD static bool Shape(muiTextService* service, muiTextBlock* block,
                                const muiRunChains* chains, bool rtl)
{
    block->shapings++;
    block->glyphCount = 0;
    block->itemCount = 0;
    Region region = {0};
    bool shaped = ReserveTables(service, block, &chains->chain, 0) &&
                  ShapeRegion(service, block, chains, rtl, 0, block->length, &region);
    if (shaped)
    {
        muiFreeBuffer(&service->allocator, &block->items);
        muiFreeBuffer(&service->allocator, &block->glyphs);
        block->items = region.items;
        block->itemCount = region.itemCount;
        block->glyphs = region.glyphs;
        block->glyphCount = region.glyphCount;
        region = (Region){0};
    }
    FreeRegion(&service->allocator, &region);
    return shaped;
}

// Moves a table's entries from from on (count of them, each of a size)
// to to.
static void MoveEntries(muiBuffer* buffer, size_t size, uint32_t from, uint32_t to, size_t count)
{
    if (buffer->data != nullptr && count != 0)
    {
        memmove((char*)buffer->data + (size_t)to * size, (char*)buffer->data + (size_t)from * size,
                count * size);
    }
}

// The block's items and glyphs with the region's in place of those from
// start up to oldEnd of the text it was shaped for, those after moved by
// delta bytes.
MUI_NODISCARD static bool SpliceItems(muiTextService* service, muiTextBlock* block, uint32_t start,
                                      uint32_t oldEnd, int64_t delta, const Region* region)
{
    muiTextItem* items = block->items.data;
    uint32_t before = 0;
    while (before < block->itemCount && items[before].end <= start)
    {
        before++;
    }
    uint32_t after = before;
    while (after < block->itemCount && items[after].start < oldEnd)
    {
        after++;
    }
    uint32_t glyphsBefore =
        before > 0 ? items[before - 1].firstGlyph + items[before - 1].glyphCount : 0;
    uint32_t glyphsAfter = after < block->itemCount ? items[after].firstGlyph : block->glyphCount;
    uint32_t tailItems = block->itemCount - after;
    uint32_t tailGlyphs = block->glyphCount - glyphsAfter;
    uint32_t itemCount = before + region->itemCount + tailItems;
    uint32_t glyphCount = glyphsBefore + region->glyphCount + tailGlyphs;
    const muiAllocator* allocator = &service->allocator;
    if (!muiReserveItems(allocator, &block->items, (uint64_t)itemCount + 1u, block->itemCount,
                         sizeof(muiTextItem)) ||
        !muiReserveItems(allocator, &block->glyphs, (uint64_t)glyphCount + 1u, block->glyphCount,
                         sizeof(muiShapedGlyph)))
    {
        return false;
    }
    MoveEntries(&block->items, sizeof(muiTextItem), after, before + region->itemCount, tailItems);
    MoveEntries(&block->glyphs, sizeof(muiShapedGlyph), glyphsAfter,
                glyphsBefore + region->glyphCount, tailGlyphs);
    items = block->items.data;
    muiShapedGlyph* glyphs = block->glyphs.data;
    const muiTextItem* own = region->items.data;
    for (uint32_t i = 0; i < region->itemCount; i++)
    {
        items[before + i] = own[i];
        items[before + i].firstGlyph += glyphsBefore;
    }
    if (region->glyphCount != 0)
    {
        memcpy(glyphs + glyphsBefore, region->glyphs.data,
               region->glyphCount * sizeof(muiShapedGlyph));
    }
    for (uint32_t i = before + region->itemCount; i < itemCount; i++)
    {
        items[i].start = (uint32_t)((int64_t)items[i].start + delta);
        items[i].end = (uint32_t)((int64_t)items[i].end + delta);
        items[i].firstGlyph = items[i].firstGlyph - glyphsAfter + glyphsBefore + region->glyphCount;
    }
    for (uint32_t i = glyphsBefore + region->glyphCount; i < glyphCount; i++)
    {
        glyphs[i].cluster = (uint32_t)((int64_t)glyphs[i].cluster + delta);
    }
    block->itemCount = itemCount;
    block->glyphCount = glyphCount;
    return true;
}

// Whether the shaping a block's tables hold could be broken before an
// offset of its paragraph: a cluster starts there and HarfBuzz did not
// mark it unsafe to break.
MUI_NODISCARD static bool SafeBefore(const muiTextBlock* block, uint32_t offset)
{
    const uint32_t* clusters = block->clusters.data;
    const uint8_t* unsafe = block->unsafe.data;
    return clusters[offset + 1] != clusters[offset] && unsafe[offset] == 0;
}

// The item of the shaped text, in its own offsets, that holds an offset.
static uint32_t ItemAt(const muiTextBlock* block, uint32_t offset)
{
    const muiTextItem* items = block->items.data;
    uint32_t low = 0;
    uint32_t high = block->itemCount;
    while (low < high)
    {
        uint32_t middle = low + (high - low) / 2;
        low = items[middle].end <= offset ? middle + 1 : low;
        high = items[middle].end <= offset ? high : middle;
    }
    return low;
}

// Whether two items are shaped alike: the same level, script, font and
// run style.
MUI_NODISCARD static bool SameKind(const muiTextItem* a, const muiTextItem* b)
{
    return a->level == b->level && a->script == b->script && a->face == b->face &&
           a->units == b->units && a->style == b->style && a->scale == b->scale;
}

// Whether an item of the shaped text, at index in its own offsets, runs
// from start up to end there and is shaped as another is.
MUI_NODISCARD static bool Matches(const muiTextBlock* block, uint32_t index, int64_t start,
                                  int64_t end, const muiTextItem* item)
{
    const muiTextItem* old = (const muiTextItem*)block->items.data + index;
    return index < block->itemCount && old->start == start && old->end == end &&
           SameKind(old, item);
}

// Appends the glyphs of an item of the shaped text whose clusters lie
// from first up to last there, their clusters moved by delta.
MUI_NODISCARD static bool KeepGlyphs(muiTextService* service, const muiTextBlock* block,
                                     uint32_t index, uint32_t first, uint32_t last, int64_t delta,
                                     Region* region)
{
    const muiTextItem* old = (const muiTextItem*)block->items.data + index;
    if (!muiReserveItems(&service->allocator, &region->glyphs,
                         (uint64_t)region->glyphCount + old->glyphCount, region->glyphCount,
                         sizeof(muiShapedGlyph)))
    {
        return false;
    }
    const muiShapedGlyph* glyphs = (const muiShapedGlyph*)block->glyphs.data + old->firstGlyph;
    muiShapedGlyph* out = region->glyphs.data;
    for (uint32_t i = 0; i < old->glyphCount; i++)
    {
        if (glyphs[i].cluster >= first && glyphs[i].cluster < last)
        {
            muiShapedGlyph glyph = glyphs[i];
            glyph.cluster = (uint32_t)((int64_t)glyph.cluster + delta);
            out[region->glyphCount++] = glyph;
        }
    }
    return true;
}

typedef uint8_t Windowed;

enum
{
    // Shaped: the region holds the paragraph's items and glyphs.
    windowShaped,
    // Not kept: the paragraph is to be shaped whole.
    windowWhole,
    // Memory ran out.
    windowFailed,
};

enum
{
    // The unchanged bytes kept between a window's ends and an edit, past
    // the context HarfBuzz reads and the lookups of common fonts.
    WINDOW_MARGIN = 32
};

typedef muiTextWindow Window;

// Whether the context HarfBuzz is given beside a window's end at, before
// it or after it, within the paragraph from start up to end, holds only
// characters transparent to joining (marks and format characters) while
// more text lies beyond: HarfBuzz reads CONTEXT_POINTS of context, so it
// would join the letter at that end of the window as if the text stopped
// there, and flag its clusters otherwise than shaping the whole item.
MUI_NODISCARD static bool HidesJoining(const muiTextBlock* block, uint32_t start, uint32_t end,
                                       uint32_t at, bool before)
{
    uint32_t points[CONTEXT_BYTES + 1];
    uint32_t starts[CONTEXT_BYTES + 1];
    uint32_t first = at;
    if (before)
    {
        first = at - start < CONTEXT_BYTES ? start : at - CONTEXT_BYTES;
        while (first < at && !muiIsCharacterStart(block, first))
        {
            first++;
        }
    }
    uint32_t count = before ? Decode(block->text.data, first, at, CONTEXT_BYTES, points, starts)
                            : Decode(block->text.data, at, end, CONTEXT_POINTS + 1, points, starts);
    uint32_t seen = count < CONTEXT_POINTS ? count : CONTEXT_POINTS;
    bool beyond = count > seen || (before && first > start);
    for (uint32_t i = before ? count - seen : 0; beyond && i < (before ? count : seen); i++)
    {
        muniGeneralCategory category = muniGetGeneralCategory(points[i]);
        beyond = category == muni_gcMn || category == muni_gcMe || category == muni_gcCf;
    }
    return beyond;
}

// Finds a window around the block's changed bytes in its stale paragraph:
// from and up to places at least WINDOW_MARGIN unchanged bytes away where
// the old shaping was safe to break and HarfBuzz sees what joins across
// them (HidesJoining). False when it would be the whole paragraph.
MUI_NODISCARD static bool FindWindow(const muiTextBlock* block, int64_t delta, Window* window)
{
    uint32_t start = block->stale.start;
    uint32_t end = block->stale.end;
    uint32_t from = block->changed.start;
    uint32_t to = block->changed.end;
    from = from >= start + WINDOW_MARGIN ? from - WINDOW_MARGIN : start;
    while (from > start &&
           (!SafeBefore(block, from) || HidesJoining(block, start, end, from, true)))
    {
        from--;
    }
    to = to + WINDOW_MARGIN <= end ? to + WINDOW_MARGIN : end;
    // The paragraph's last byte is never a window's end: the sums at its
    // end are the next paragraph's start, so they tell no cluster there.
    while (to < end &&
           (to + 1 == end || !SafeBefore(block, to) || HidesJoining(block, start, end, to, false)))
    {
        to++;
    }
    *window = (Window){start, end, from, to, delta};
    return from > start || to < end;
}

// Whether every item of the paragraph now is the old one where it lies
// outside the window, and where it reaches past the window's ends.
MUI_NODISCARD static bool KeepsItems(const muiTextBlock* block, const Window* window,
                                     const muiTextItem* items, uint32_t count)
{
    const muiTextItem* olds = block->items.data;
    int64_t delta = window->delta;
    for (uint32_t i = 0; i < count; i++)
    {
        const muiTextItem* item = &items[i];
        bool kept = true;
        if (item->end <= window->from)
        {
            kept = Matches(block, ItemAt(block, item->start), item->start, item->end, item);
        }
        else if (item->start >= window->to)
        {
            int64_t from = (int64_t)item->start - delta;
            kept = Matches(block, ItemAt(block, (uint32_t)from), from, (int64_t)item->end - delta,
                           item);
        }
        else
        {
            // HarfBuzz shapes an item against its script's own direction
            // by reversing its graphemes, and a window of such an item
            // came out unlike the whole item's, so it is shaped whole.
            hb_direction_t native = hb_script_get_horizontal_direction((hb_script_t)item->script);
            kept = native != (((item->level & 1) != 0) ? HB_DIRECTION_LTR : HB_DIRECTION_RTL);
            // An item reaching past a window's end was one item across it
            // before too, so that the end was safe within HarfBuzz's
            // shaping of it, not only an item's end.
            if (kept && item->start < window->from)
            {
                uint32_t left = ItemAt(block, window->from - 1);
                kept = left < block->itemCount && olds[left].start == item->start &&
                       olds[left].end > window->from && SameKind(&olds[left], item);
            }
            if (kept && item->end > window->to)
            {
                int64_t last = (int64_t)window->to - delta;
                uint32_t right = ItemAt(block, (uint32_t)last);
                kept = right < block->itemCount && olds[right].end == (int64_t)item->end - delta &&
                       olds[right].start < last && SameKind(&olds[right], item);
            }
        }
        if (!kept)
        {
            return false;
        }
    }
    return true;
}

// Appends an item's glyphs: the old ones outside the window, moved by
// the change after it; for an item the window reaches, the old glyphs
// before the window, the window shaped, and the old glyphs after it, in
// visual order.
MUI_NODISCARD static Windowed ShapeItem(muiTextService* service, muiTextBlock* block,
                                        const muiFontChain* chain, const Window* window,
                                        hb_buffer_t* buffer, Region* region,
                                        const muiTextItem* item)
{
    int64_t delta = window->delta;
    if (item->end <= window->from)
    {
        return KeepGlyphs(service, block, ItemAt(block, item->start), item->start, item->end, 0,
                          region)
                   ? windowShaped
                   : windowFailed;
    }
    if (item->start >= window->to)
    {
        uint32_t from = (uint32_t)((int64_t)item->start - delta);
        return KeepGlyphs(service, block, ItemAt(block, from), from,
                          (uint32_t)((int64_t)item->end - delta), delta, region)
                   ? windowShaped
                   : windowFailed;
    }
    muiTextItem piece = *item;
    piece.start = item->start > window->from ? item->start : window->from;
    piece.end = item->end < window->to ? item->end : window->to;
    uint32_t right = (uint32_t)((int64_t)window->to - delta);
    bool reversed = (item->level & 1) != 0;
    hb_font_t* shaper = ShaperOf(chain, item);
    Output out = {&region->glyphs, &region->glyphCount, block->unsafe.data};
    bool shaped = true;
    for (int part = 0; shaped && part < 3; part++)
    {
        int which = reversed ? 2 - part : part;
        if (which == 0 && item->start < window->from)
        {
            shaped = KeepGlyphs(service, block, ItemAt(block, window->from - 1), item->start,
                                window->from, 0, region);
        }
        else if (which == 1)
        {
            shaped = shaper != nullptr && ShapeWithin(service, buffer, shaper, block, window->start,
                                                      window->end - window->start, window->start,
                                                      window->end, &piece, &out);
        }
        else if (which == 2 && item->end > window->to)
        {
            shaped = KeepGlyphs(service, block, ItemAt(block, right), right,
                                (uint32_t)((int64_t)item->end - delta), delta, region);
        }
    }
    if (!shaped)
    {
        return windowFailed;
    }
    // Shaped with what comes before it, the window's first cluster must be
    // safe to break, as the old shaping there was.
    bool safe = piece.start != window->from || window->from == item->start ||
                ((const uint8_t*)block->unsafe.data)[window->from] == 0;
    return safe ? windowShaped : windowWhole;
}

// Shapes again one paragraph in which edits changed only the block's
// changed bytes: its levels, fonts and items are found again whole, but
// only a window around the change is shaped (FindWindow), as browsers
// keep shaping results across an edit. The glyphs outside it are the old
// ones. The tables hold the old entries before the change, and after it
// moved by delta. When an item outside the window changed, the window's
// start is unsafe to break in the new shaping, or the window did not
// settle (muiWindowSettled), the paragraph is to be shaped whole:
// HarfBuzz's flag alone does not hold everywhere, as a space and an
// Arabic mark in an Arabic item shaped from a place it marks safe came
// out in another order.
MUI_NODISCARD static Windowed ShapeWindow(muiTextService* service, muiTextBlock* block,
                                          const muiRunChains* chains, bool rtl, int64_t delta,
                                          Region* region)
{
    Window window;
    if (!FindWindow(block, delta, &window))
    {
        return windowWhole;
    }
    const muiFontChain* chain = &chains->chain;
    if (!ResolveLevels(service, block, window.start, window.end, rtl) ||
        !muiChooseFaces(block, chains, window.start, window.end))
    {
        return windowFailed;
    }
    uint32_t count = SplitItems(block, chain, window.start, window.end, nullptr);
    if (!muiReserveItems(&service->allocator, &region->items, (uint64_t)count + 1u, 0,
                         sizeof(muiTextItem)))
    {
        return windowFailed;
    }
    muiTextItem* items = region->items.data;
    (void)SplitItems(block, chain, window.start, window.end, items);
    region->itemCount = count;
    if (!KeepsItems(block, &window, items, count))
    {
        return windowWhole;
    }
    memset((uint8_t*)block->unsafe.data + window.from, 0, window.to - window.from);
    hb_buffer_t* buffer = MakeBuffer(service);
    if (buffer == nullptr)
    {
        return windowFailed;
    }
    Windowed result = windowShaped;
    for (uint32_t i = 0; result == windowShaped && i < count; i++)
    {
        items[i].firstGlyph = region->glyphCount;
        result = ShapeItem(service, block, chain, &window, buffer, region, &items[i]);
        items[i].glyphCount = region->glyphCount - items[i].firstGlyph;
    }
    hb_buffer_destroy(buffer);
    bool settled =
        muiWindowSettled(block, &window, items, count, region->glyphs.data, region->glyphCount);
    result = result == windowShaped && !settled ? windowWhole : result;
    if (result == windowShaped)
    {
        SumAdvances(block, window.start, window.end, items, count, region->glyphs.data);
        // The sums at the paragraph's end start the paragraph after it.
        if (window.end < block->length)
        {
            ((double*)block->advances.data)[window.end] = 0.0;
            ((uint32_t*)block->clusters.data)[window.end] = 0;
        }
    }
    return result;
}

// Whether a block's stale text is one paragraph holding every byte edits
// changed, whose shaping can be kept outside a window around them.
MUI_NODISCARD static bool OneParagraphChanged(const muiTextBlock* block)
{
    const muiStale* stale = &block->stale;
    const muiStale* changed = &block->changed;
    return changed->on && changed->start >= stale->start && changed->end <= stale->end &&
           stale->start < stale->end &&
           muiParagraphEnd(block->text.data, stale->end, stale->start) == stale->end;
}

// Shapes again only the block's stale paragraphs: the per-byte tables'
// entries after them move by the change in length, and the items and
// glyphs of the paragraphs between are replaced, as shaping the whole
// text would make them, paragraph by paragraph. Within one paragraph,
// only a window around the bytes edits changed is shaped when the rest
// can be kept (ShapeWindow).
MUI_NODISCARD static bool Reshape(muiTextService* service, muiTextBlock* block,
                                  const muiRunChains* chains, bool rtl)
{
    uint32_t start = block->stale.start;
    uint32_t end = block->stale.end;
    int64_t delta = (int64_t)block->length - (int64_t)block->shapedLength;
    uint32_t oldEnd = (uint32_t)((int64_t)end - delta);
    bool windowed = OneParagraphChanged(block);
    // The entries move from the change's end when a window may keep the
    // paragraph's bytes after it, else from the paragraphs' end.
    uint32_t from = windowed ? (uint32_t)((int64_t)block->changed.end - delta) : oldEnd;
    uint32_t to = (uint32_t)((int64_t)from + delta);
    MUI_ASSERT(from <= block->shapedLength);
    size_t tail = (size_t)block->shapedLength - from + 1u;
    bool faces = chains->chain.count > 1 || block->runStyleCount != 0;
    if (!ReserveTables(service, block, &chains->chain, (size_t)block->shapedLength + 1u))
    {
        return false;
    }
    MoveEntries(&block->levels, 1, from, to, tail);
    if (faces)
    {
        MoveEntries(&block->faces, 1, from, to, tail);
    }
    MoveEntries(&block->unsafe, 1, from, to, tail);
    MoveEntries(&block->advances, sizeof(double), from, to, tail);
    MoveEntries(&block->clusters, sizeof(uint32_t), from, to, tail);
    Region region = {0};
    Windowed result =
        windowed ? ShapeWindow(service, block, chains, rtl, delta, &region) : windowWhole;
    if (result == windowWhole)
    {
        FreeRegion(&service->allocator, &region);
        region = (Region){0};
        result = ShapeRegion(service, block, chains, rtl, start, end, &region) ? windowShaped
                                                                               : windowFailed;
    }
    bool shaped =
        result == windowShaped && SpliceItems(service, block, start, oldEnd, delta, &region);
    FreeRegion(&service->allocator, &region);
    return shaped;
}

bool muiShapeTextBlock(muiTextService* service, muiTextBlock* block, const muiRunChains* chains,
                       bool rtl)
{
    bool same =
        block->shaped && block->shapedChain == chains->chain.identity && block->shapedRtl == rtl;
    if (same && !block->stale.on)
    {
        return true;
    }
    block->shaped = same && block->runStyleCount == 0 ? Reshape(service, block, chains, rtl)
                                                      : Shape(service, block, chains, rtl);
    block->shapedChain = chains->chain.identity;
    block->shapedRtl = rtl;
    block->shapedLength = block->length;
    block->stale.on = false;
    block->changed.on = false;
    return block->shaped;
}

bool muiIsBreakUnsafe(const muiTextBlock* block, uint32_t offset)
{
    if (offset == 0 || offset >= block->length)
    {
        return false;
    }
    const uint32_t* clusters = block->clusters.data;
    const uint8_t* unsafe = block->unsafe.data;
    return clusters[offset + 1] == clusters[offset] || unsafe[offset] != 0;
}

bool muiShapeTextLine(muiTextService* service, const muiTextBlock* block, const muiFontChain* chain,
                      uint32_t start, uint32_t end, muiTextLineShape* out)
{
    out->glyphCount = 0;
    out->itemCount = 0;
    const muiTextItem* items = block->items.data;
    uint32_t pieces = 0;
    for (uint32_t i = 0; i < block->itemCount; i++)
    {
        pieces += items[i].end > start && items[i].start < end ? 1u : 0u;
    }
    if (!muiReserveItems(&service->allocator, out->items, (uint64_t)pieces + 1u, 0,
                         sizeof(muiTextItem)))
    {
        return false;
    }
    hb_buffer_t* buffer = MakeBuffer(service);
    bool shaped = buffer != nullptr;
    Output glyphs = {out->glyphs, &out->glyphCount, nullptr};
    muiTextItem* own = out->items->data;
    for (uint32_t i = 0; shaped && i < block->itemCount; i++)
    {
        if (items[i].end <= start || items[i].start >= end)
        {
            continue;
        }
        muiTextItem* piece = &own[out->itemCount++];
        *piece = items[i];
        piece->start = items[i].start > start ? items[i].start : start;
        piece->end = items[i].end < end ? items[i].end : end;
        piece->firstGlyph = out->glyphCount;
        hb_font_t* shaper = ShaperOf(chain, piece);
        shaped = shaper != nullptr &&
                 ShapeRange(service, buffer, shaper, block, start, end - start, piece, &glyphs);
        piece->glyphCount = out->glyphCount - piece->firstGlyph;
    }
    hb_buffer_destroy(buffer);
    return shaped;
}
