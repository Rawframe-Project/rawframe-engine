// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Text blocks: a block's text, what was found in it when it was set (line
// break opportunities and script runs), and its shaping for one font chain
// and direction, kept until either changes.

#ifndef MAUL_UI_SRC_TEXT_BLOCK_H
#define MAUL_UI_SRC_TEXT_BLOCK_H

#include "pool.h"

#include "maul-ui/base.h"
#include "maul-ui/text_editor.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Memory from an allocator that grows to what is asked, its old contents
// dropped.
typedef struct muiBuffer
{
    void* data;
    size_t bytes;
} muiBuffer;

// Whether buffer holds at least bytes; false, keeping it, when memory
// runs out. Its first kept bytes stay as they were; the rest are
// undefined.
MUI_NODISCARD bool muiReserveKeeping(const muiAllocator* allocator, muiBuffer* buffer, size_t bytes,
                                     size_t kept);

// As muiReserveKeeping, keeping nothing.
MUI_NODISCARD bool muiReserve(const muiAllocator* allocator, muiBuffer* buffer, size_t bytes);

// As muiReserveKeeping, for count items of size bytes each, the first
// kept of them kept; false, asking the allocator for nothing, when the
// bytes do not fit a size_t, as when memory runs out. The count is 64
// bits so that a sum of 32-bit counts reaches here whole.
MUI_NODISCARD bool muiReserveItems(const muiAllocator* allocator, muiBuffer* buffer, uint64_t count,
                                   size_t kept, size_t size);

void muiFreeBuffer(const muiAllocator* allocator, muiBuffer* buffer);

// Room Maul Unicode's answers for one paragraph take, kept across the
// paragraphs of an analysis (src/text_analysis.h).
typedef struct muiAnalysisScratch
{
    muiBuffer offsets;
    muiBuffer mandatory;
    muiBuffer runs;
} muiAnalysisScratch;

// A caller's byte offset as the text component counts offsets, in 32
// bits: one past UINT32_MAX becomes UINT32_MAX, which is past every
// text as it is (MUI_MAX_TEXT_BYTES), so a check against a text answers
// the same.
static inline uint32_t muiTextOffsetOf(size_t offset)
{
    return offset < UINT32_MAX ? (uint32_t)offset : UINT32_MAX;
}

// mui_success, mui_errorInvalid or mui_errorLimit for a composition's
// segments over length bytes of text.
muiResult muiSegmentsStatus(const muiCompositionSegment* segments, uint32_t count, size_t length);

// A line break opportunity before the byte at offset.
typedef struct muiTextBreak
{
    uint32_t offset;
    uint32_t mandatory;
} muiTextBreak;

// A script run ending before the byte at end; script is an ISO 15924
// tag, as HarfBuzz's.
typedef struct muiTextScript
{
    uint32_t end;
    uint32_t script;
} muiTextScript;

// A glyph as HarfBuzz shaped it, in its font's units: its id, the byte
// offset of its cluster, its advance and its offset, y up.
typedef struct muiShapedGlyph
{
    uint32_t id;
    uint32_t cluster;
    int32_t advance;
    int32_t offsetX;
    int32_t offsetY;
} muiShapedGlyph;

// Bytes of one bidi level, one script and one font, and their glyphs, in
// visual order; face is the font's place in the chain they were shaped
// with, and units its units per em.
typedef struct muiTextItem
{
    uint32_t start;
    uint32_t end;
    uint32_t firstGlyph;
    uint32_t glyphCount;
    uint32_t level;
    uint32_t script;
    uint32_t face;
    uint32_t units;
    // Its run style (src/text_runs.h), 0 the node's, and that style's
    // size over the node's.
    uint32_t style;
    float scale;
} muiTextItem;

// An edit undo keeps: the bytes from start, removed long, became the
// inserted bytes; both are in the history's bytes from bytes, removed
// first. The selections before and after it, and what made it.
typedef struct muiTextEdit
{
    uint32_t start;
    uint32_t removed;
    uint32_t inserted;
    // Where its bytes begin in the history's buffer, which may pass 4 GiB:
    // a text and its replacement each hold up to MUI_MAX_TEXT_BYTES.
    size_t bytes;
    muiTextSelection before;
    muiTextSelection after;
    uint8_t kind;
} muiTextEdit;

// A block's editing state: its rules, its selection, the x vertical
// moves keep (below 0 for none), the unit and the range a press selected
// for drags, and its history: entryCount muiTextEdit, done of them not
// undone, over byteCount bytes; the kind of the last edit while typing
// or deleting may still join it, else 0; the text's revision it last
// saw.
typedef struct muiTextEditing
{
    bool on;
    muiTextEditRules rules;
    muiTextSelection selection;
    float preferredX;
    // How far the text is scrolled in the content box, the caret kept
    // in view (src/text_boxes.h).
    float scrollX;
    float scrollY;
    uint8_t grain;
    uint32_t pressStart;
    uint32_t pressEnd;
    muiBuffer entries;
    uint32_t entryCount;
    uint32_t done;
    muiBuffer bytes;
    size_t byteCount;
    uint8_t open;
    uint64_t revision;
} muiTextEditing;

// The end of the paragraph a text has at from: past its mandatory break
// (UAX #14's BK, CR, LF and NL: VT, FF, LS and PS, CR, LF, CR LF and
// NEL), or the text's end. A block's analysis and shaping go paragraph
// by paragraph, so an edit redoes only the paragraphs it reaches.
uint32_t muiParagraphEnd(const char* text, uint32_t length, uint32_t from);

// Paragraphs edits have changed since something was made of a text:
// while on, from start up to end of the text now; what was made holds
// before them, and after them moved by the change in length.
typedef struct muiStale
{
    bool on;
    uint32_t start;
    uint32_t end;
} muiStale;

// A block's lines for a break mode (src/text_lines.h), kept between
// layouts: count muiTextLine and, per line, its glyphs' width (float),
// the widest of them, for the text of length bytes, the block's whole
// shaping numbered shaping (0 none), a line scale of size and spacing,
// and, wrapping, a width.
typedef struct muiLineCache
{
    muiBuffer lines;
    muiBuffer widths;
    uint32_t count;
    uint32_t length;
    uint64_t shaping;
    float size;
    float spacing;
    float width;
    float widest;
    muiStale stale;
} muiLineCache;

enum
{
    // Wrapping, only mandatory breaks, and every opportunity.
    MUI_LINE_CACHES = 3
};

// A block's words as accessibility reads them (src/text_access.c), kept
// between sends: count muiAccessWord in words, made for the text of
// revision revision, length bytes long, but for the paragraphs stale
// names; none made until made is true.
typedef struct muiWordCache
{
    muiBuffer words;
    uint32_t count;
    uint32_t length;
    uint64_t revision;
    bool made;
    muiStale stale;
} muiWordCache;

typedef struct muiTextBlock muiTextBlock;

struct muiTextBlock
{
    // The text, length bytes.
    muiBuffer text;
    uint32_t length;
    // muiTextBreak, the end of the text included when it is not empty.
    muiBuffer breaks;
    uint32_t breakCount;
    // muiTextScript.
    muiBuffer scripts;
    uint32_t scriptCount;
    // The shaping, valid when shaped, for the font chain of identity
    // shapedChain and shapedRtl, of a text shapedLength bytes long, with
    // the paragraphs edits changed since, and within them the bytes they
    // changed, in changed when on; shapings counts the times the whole
    // text was shaped, which the line caches follow.
    bool shaped;
    bool shapedRtl;
    uint64_t shapedChain;
    uint32_t shapedLength;
    muiStale stale;
    muiStale changed;
    uint64_t shapings;
    muiLineCache lineCaches[MUI_LINE_CACHES];
    // A byte per byte: the place in the chain of the font it is drawn in.
    muiBuffer faces;
    // A bidi level per byte.
    muiBuffer levels;
    // muiTextItem, in logical order.
    muiBuffer items;
    uint32_t itemCount;
    // muiShapedGlyph.
    muiBuffer glyphs;
    uint32_t glyphCount;
    // A byte per byte: 1 where HarfBuzz marks the cluster starting there
    // unsafe to break.
    muiBuffer unsafe;
    // length + 1 sums from the start of each paragraph: of advances in
    // ems (double), as glyphs of fonts of different units per em add, and
    // of clusters (uint32_t). A paragraph's end is the next one's start,
    // where its sums start again from 0, so differences are taken within
    // a paragraph, as a line's always lie.
    muiBuffer advances;
    muiBuffer clusters;
    // An input method's composition, while compositionLength is not 0:
    // its bytes from compositionStart, and segmentCount
    // muiCompositionSegment in segments.
    uint32_t compositionStart;
    uint32_t compositionLength;
    muiBuffer segments;
    uint32_t segmentCount;
    // spanCount muiTextSpan, in the order given.
    muiBuffer spans;
    uint32_t spanCount;
    // With spans that shape: runStyleCount muiRunStyle in runStyles, and a
    // byte per byte, its run style, in runs; for the node's style and the
    // spans runKey stands for (src/text_runs.h). runKey is 0 for none.
    muiBuffer runStyles;
    uint32_t runStyleCount;
    muiBuffer runs;
    uint64_t runKey;
    // Counts the changes of the text, so an editor sees those it did not
    // make.
    uint64_t revision;
    // Editing, while editing.on (src/text_editing.h).
    muiTextEditing editing;
    // A password's mask: a bullet per grapheme cluster, made for the
    // text of revision maskRevision, laid out in its place
    // (src/text_mask.h); NULL until made.
    muiTextBlock* mask;
    uint64_t maskRevision;
    // What accessibility last read of it (src/text_access.c): where its
    // lines start (uint32_t), its lines' boxes (muiAccessLineBox) and its
    // clusters (muiAccessCluster); and its words, which edits follow.
    muiBuffer accessLines;
    muiWordCache accessWords;
    muiBuffer accessLineBoxes;
    muiBuffer accessClusters;
};

typedef struct muiTextBlockStore
{
    muiPool pool;
    // Block i is blocks[i - 1].
    muiTextBlock* blocks;
} muiTextBlockStore;

// Frees what a block holds and zeroes it.
void muiReleaseTextBlock(const muiAllocator* allocator, muiTextBlock* block);

// Destroys block slot of a store, then frees what it held:
// its id goes stale first, so host code the release runs (the allocator's
// free) finds it gone rather than half freed (Maul conventions, Threads).
void muiDropTextBlock(const muiAllocator* allocator, muiTextBlockStore* store, uint32_t slot);

#endif // MAUL_UI_SRC_TEXT_BLOCK_H
