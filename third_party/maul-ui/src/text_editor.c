// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Placing an editing block's selection through a node's laid-out text:
// moves, presses and drags. A press selects a cluster edge, a word or a
// paragraph by its click count, as every platform's double and triple
// click; a drag extends by the same unit, keeping what the press selected.
// A move without Shift over a selection collapses it to the edge that way
// instead of moving on, as every platform's arrows.

#include "maul-ui/text_editor.h"

#include "fpenv.h"
#include "invariant.h"
#include "minmax.h"
#include "text_editing.h"
#include "text_entry.h"
#include "text_host.h"
#include "text_service.h"

#include "maul-ui/layout.h"
#include "maul-ui/text_edit.h"
#include "maul-unicode/segment.h"

#include <math.h>

// A node's editing block and its content box.
static muiResult EditingOf(const muiTextHost* host, muiNodeId nodeId, muiTextBlock** blockOut,
                           muiRect* contentOut)
{
    if (host == nullptr || host->service == nullptr || host->context == nullptr)
    {
        return muiRefuseText(host != nullptr ? host->service : nullptr);
    }
    uint64_t key = muiNode_GetHostKey(host->context, nodeId);
    muiTextBlockId blockId = {(uint32_t)key, (uint32_t)(key >> 32)};
    *contentOut = muiNode_GetContentRect(host->context, nodeId);
    return blockId.index1 != 0 ? muiEditBlock(host->service, blockId, blockOut)
                               : muiRefuseText(host->service);
}

static muiTextSelection Collapsed(muiTextPosition at)
{
    return (muiTextSelection){at.offset, at};
}

// A selection's edge a horizontal move goes to: by logical order for a
// cluster move, by where the carets are drawn for left and right.
static muiResult EdgeOf(const muiTextHost* host, muiNodeId nodeId, float width,
                        const muiTextSelection* selection, muiTextMovement movement,
                        muiTextPosition* edgeOut)
{
    muiTextPosition anchor = {selection->anchor, mui_affinityDownstream};
    bool caretFirst = selection->caret.offset < selection->anchor;
    bool towardEnd = movement == mui_moveNextCluster;
    if (movement == mui_moveLeft || movement == mui_moveRight)
    {
        muiTextCaret a;
        muiTextCaret b;
        muiResult result = muiCaretOf(host, nodeId, width, anchor, &a);
        result =
            result == mui_success ? muiCaretOf(host, nodeId, width, selection->caret, &b) : result;
        if (result != mui_success)
        {
            return result;
        }
        // Toward the end means toward the caret's side when it is first
        // to the right, as a left-to-right line has it.
        caretFirst = b.x < a.x || (b.x == a.x && caretFirst);
        towardEnd = movement == mui_moveRight;
    }
    *edgeOut = caretFirst == towardEnd ? anchor : selection->caret;
    return mui_success;
}

muiResult muiEditMove(const muiTextHost* host, muiNodeId nodeId, muiTextMovement movement,
                      bool extend)
{
    muiTextBlock* block = nullptr;
    muiRect content;
    muiResult result = (uint32_t)movement <= mui_moveTextEnd
                           ? EditingOf(host, nodeId, &block, &content)
                           : muiRefuseText(host != nullptr ? host->service : nullptr);
    if (result != mui_success)
    {
        return result;
    }
    muiTextEditing* editing = &block->editing;
    muiTextSelection selection = editing->selection;
    bool vertical = movement == mui_moveLineUp || movement == mui_moveLineDown;
    bool cluster = movement <= mui_moveRight;
    muiTextPosition moved = selection.caret;
    if (!extend && cluster && selection.anchor != selection.caret.offset)
    {
        result = EdgeOf(host, nodeId, content.width, &selection, movement, &moved);
    }
    else
    {
        muiTextCaret caret;
        if (vertical && editing->preferredX < 0.0f)
        {
            result = muiCaretOf(host, nodeId, content.width, selection.caret, &caret);
            editing->preferredX = result == mui_success ? caret.x : -1.0f;
        }
        result = result == mui_success
                     ? muiMoveText(host, nodeId, content.width, selection.caret, movement,
                                   muiMax(editing->preferredX, 0.0f), &moved)
                     : result;
    }
    if (result != mui_success)
    {
        return result;
    }
    muiPlaceSelection(block,
                      extend ? (muiTextSelection){selection.anchor, moved} : Collapsed(moved));
    muiEndPress(editing);
    if (!vertical)
    {
        editing->preferredX = -1.0f;
    }
    return mui_success;
}

static MUI_NOINLINE muiResult TextEditMoveWorker(const muiTextHost* host, muiNodeId nodeId,
                                                 muiTextMovement movement, bool extend)
{
    bool held = false;
    muiResult status = muiEnterTextHost(host, &held);
    if (status == mui_success)
    {
        status = muiEditMove(host, nodeId, movement, extend);
        muiLeaveTextHost(host, held);
    }
    return status;
}

muiResult muiNode_MoveEditCaret(const muiTextHost* host, muiNodeId nodeId, muiTextMovement movement,
                                bool extend)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = TextEditMoveWorker(host, nodeId, movement, extend);
    muiFloatEnvLeave(floatEnv);
    return result;
}

// The word, or the white space between words, at an offset: a segment of
// Unicode's word boundaries; at the text's end, the one before it. Found
// from the offset, so a selection by words in a long text does not read
// it from its start on every move.
static void WordAround(const muiTextBlock* block, uint32_t at, uint32_t* startOut, uint32_t* endOut)
{
    muniSegmentIterator iterator;
    size_t start = 0;
    size_t end = block->length;
    // At the end, the segment that ends there: the one around its last
    // byte, which stands for the last code point.
    size_t offset = at < block->length || at == 0 ? at : (size_t)at - 1u;
    if (muniInitWordIterator(&iterator, block->text.data, block->length, false) != muni_success ||
        muniSegmentIterator_FindBreaksAround(&iterator, offset, &start, &end) != muni_success)
    {
        start = 0;
        end = block->length;
    }
    *startOut = (uint32_t)start;
    *endOut = (uint32_t)end;
}

// The length of the paragraph separator starting at a byte, or 0: UAX
// #9's paragraph separators (bidi class B), LF and CR alone, the
// information separators U+001C to U+001E, NEL and U+2029, as Cocoa's
// paragraph ranges end at LF, CR and U+2029. A line separator, U+2028,
// and VT and FF break a line inside a paragraph.
static uint32_t SeparatorAt(const unsigned char* text, uint32_t length, uint32_t at)
{
    // Both scans of ParagraphAround stay before the text's end.
    MUI_ASSERT(at < length);
    unsigned char byte = text[at];
    if (byte == '\n' || byte == '\r' || (byte >= 0x1C && byte <= 0x1E))
    {
        return 1;
    }
    if (byte == 0xC2 && at + 1 < length && text[at + 1] == 0x85)
    {
        return 2;
    }
    return byte == 0xE2 && at + 2 < length && text[at + 1] == 0x80 && text[at + 2] == 0xA9 ? 3 : 0;
}

// The paragraph at an offset, without the separator ending it.
static void ParagraphAround(const muiTextBlock* block, uint32_t at, uint32_t* startOut,
                            uint32_t* endOut)
{
    const unsigned char* text = block->text.data;
    uint32_t end = at;
    while (end < block->length && SeparatorAt(text, block->length, end) == 0)
    {
        end++;
    }
    // Back from the offset to the last separator starting before it: no
    // byte of a separator starts another, so the first found is the one a
    // scan from the text's start would end on.
    uint32_t start = 0;
    for (uint32_t i = at; i > 0; i--)
    {
        uint32_t size = SeparatorAt(text, block->length, i - 1);
        if (size != 0)
        {
            start = i - 1 + size;
            break;
        }
    }
    *startOut = start < at ? start : at;
    *endOut = end;
}

static void UnitAround(const muiTextBlock* block, uint8_t grain, uint32_t at, uint32_t* startOut,
                       uint32_t* endOut)
{
    // A hit answers an offset of the text it laid out, the editing block's
    // own (muiHitText).
    MUI_ASSERT(at <= block->length);
    if (grain == MUI_GRAIN_WORD && (block->editing.rules.flags & mui_editPassword) != 0)
    {
        // A password is one word: its words stay unseen.
        *startOut = 0;
        *endOut = block->length;
    }
    else if (grain == MUI_GRAIN_WORD)
    {
        WordAround(block, at, startOut, endOut);
    }
    else if (grain == MUI_GRAIN_PARAGRAPH)
    {
        ParagraphAround(block, at, startOut, endOut);
    }
    else
    {
        *startOut = at;
        *endOut = at;
    }
}

// Extends the selection from what the press selected to the unit at a
// position.
static void ExtendTo(muiTextBlock* block, muiTextPosition position)
{
    muiTextEditing* editing = &block->editing;
    // What a press selected is a unit around an offset, or the anchor; an
    // edit, or a change of the text, ends the press (muiEndPress).
    MUI_ASSERT(editing->pressStart <= editing->pressEnd && editing->pressEnd <= block->length);
    uint32_t start = 0;
    uint32_t end = 0;
    UnitAround(block, editing->grain, (uint32_t)position.offset, &start, &end);
    muiTextSelection selection;
    if (position.offset < editing->pressStart)
    {
        muiTextPosition caret = {start, editing->grain == MUI_GRAIN_CLUSTER
                                            ? position.affinity
                                            : mui_affinityDownstream};
        selection = (muiTextSelection){editing->pressEnd, caret};
    }
    else if (end > editing->pressEnd)
    {
        muiTextPosition caret = {end, editing->grain == MUI_GRAIN_CLUSTER ? position.affinity
                                                                          : mui_affinityDownstream};
        selection = (muiTextSelection){editing->pressStart, caret};
    }
    else
    {
        selection =
            (muiTextSelection){editing->pressStart, {editing->pressEnd, mui_affinityDownstream}};
    }
    muiPlaceSelection(block, selection);
}

// The position at a point of a node's border box.
static muiResult PositionAt(const muiTextHost* host, muiNodeId nodeId, const muiRect* content,
                            float x, float y, muiTextPosition* positionOut)
{
    return isfinite(x) && isfinite(y) ? muiHitText(host, nodeId, content->width, x - content->x,
                                                   y - content->y, positionOut)
                                      : muiRefuseText(host->service);
}

muiResult muiEditPress(const muiTextHost* host, muiNodeId nodeId, float x, float y,
                       uint32_t clickCount, bool extend)
{
    muiTextBlock* block = nullptr;
    muiRect content;
    muiTextPosition position = {0, mui_affinityDownstream};
    muiResult result = clickCount != 0 ? EditingOf(host, nodeId, &block, &content)
                                       : muiRefuseText(host != nullptr ? host->service : nullptr);
    result = result == mui_success ? PositionAt(host, nodeId, &content, x, y, &position) : result;
    if (result != mui_success)
    {
        return result;
    }
    muiTextEditing* editing = &block->editing;
    editing->grain = (uint8_t)((clickCount - 1) % 3);
    editing->preferredX = -1.0f;
    if (extend)
    {
        // From the anchor, as Shift and a press extend on every platform.
        editing->pressStart = (uint32_t)editing->selection.anchor;
        editing->pressEnd = (uint32_t)editing->selection.anchor;
        ExtendTo(block, position);
        return mui_success;
    }
    UnitAround(block, editing->grain, (uint32_t)position.offset, &editing->pressStart,
               &editing->pressEnd);
    muiPlaceSelection(block, editing->grain == MUI_GRAIN_CLUSTER
                                 ? Collapsed(position)
                                 : (muiTextSelection){editing->pressStart,
                                                      {editing->pressEnd, mui_affinityDownstream}});
    return mui_success;
}

static MUI_NOINLINE muiResult TextEditPressWorker(const muiTextHost* host, muiNodeId nodeId,
                                                  float x, float y, uint32_t clickCount,
                                                  bool extend)
{
    bool held = false;
    muiResult status = muiEnterTextHost(host, &held);
    if (status == mui_success)
    {
        status = muiEditPress(host, nodeId, x, y, clickCount, extend);
        muiLeaveTextHost(host, held);
    }
    return status;
}

muiResult muiNode_HandleEditPress(const muiTextHost* host, muiNodeId nodeId, float x, float y,
                                  uint32_t clickCount, bool extend)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = TextEditPressWorker(host, nodeId, x, y, clickCount, extend);
    muiFloatEnvLeave(floatEnv);
    return result;
}

muiResult muiEditDrag(const muiTextHost* host, muiNodeId nodeId, float x, float y)
{
    muiTextBlock* block = nullptr;
    muiRect content;
    muiTextPosition position = {0, mui_affinityDownstream};
    muiResult result = EditingOf(host, nodeId, &block, &content);
    result = result == mui_success ? PositionAt(host, nodeId, &content, x, y, &position) : result;
    if (result == mui_success)
    {
        block->editing.preferredX = -1.0f;
        ExtendTo(block, position);
    }
    return result;
}

static MUI_NOINLINE muiResult TextEditDragWorker(const muiTextHost* host, muiNodeId nodeId, float x,
                                                 float y)
{
    bool held = false;
    muiResult status = muiEnterTextHost(host, &held);
    if (status == mui_success)
    {
        status = muiEditDrag(host, nodeId, x, y);
        muiLeaveTextHost(host, held);
    }
    return status;
}

muiResult muiNode_HandleEditDrag(const muiTextHost* host, muiNodeId nodeId, float x, float y)
{
    uint64_t floatEnv = muiFloatEnvEnter();
    muiResult result = TextEditDragWorker(host, nodeId, x, y);
    muiFloatEnvLeave(floatEnv);
    return result;
}
