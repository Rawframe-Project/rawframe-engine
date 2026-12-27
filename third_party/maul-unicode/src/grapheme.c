// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Extended grapheme cluster boundaries, UAX #29 rules GB3 to GB999. The
// rules look back, never ahead, so a boundary before a code point is
// decided from that code point and the state the iterator carries:
//
// - the previous code point's Grapheme_Cluster_Break;
// - whether the text since the last InCB=Linker is Linker Extend*, for GB9c;
// - whether it is Extended_Pictographic Extend* (and then ZWJ), for GB11;
// - whether an odd number of regional indicators precedes, for GB12 and
//   GB13.

#include "grapheme.h"

#include "tables.h"

#include "maul-unicode/properties.h"

// Where a GB11 emoji sequence stands.
enum
{
    EmojiNone = 0,
    EmojiPictographic = 1, // Extended_Pictographic Extend*
    EmojiJoined = 2,       // Extended_Pictographic Extend* ZWJ
};
static_assert((int)EmojiJoined == (int)muni_graphemeEmojiLast,
              "segment.c checks the emoji state up to it");

MUNI_NODISCARD static bool IsControl(uint8_t value)
{
    return value == muni_gcbControl || value == muni_gcbCr || value == muni_gcbLf;
}

// GB6 to GB8: Hangul syllable sequences stay together.
MUNI_NODISCARD static bool JoinsHangul(uint8_t before, uint8_t after)
{
    if (before == muni_gcbL)
    {
        return after == muni_gcbL || after == muni_gcbV || after == muni_gcbLv ||
               after == muni_gcbLvt;
    }
    if (before == muni_gcbLv || before == muni_gcbV)
    {
        return after == muni_gcbV || after == muni_gcbT;
    }
    return (before == muni_gcbLvt || before == muni_gcbT) && after == muni_gcbT;
}

bool muniGraphemeIsBoundary(const muniGraphemeRules* state, uint8_t properties)
{
    uint8_t before = state->previous;
    uint8_t after = properties & muni_graphemePropertyBreak;
    if (before == muni_gcbCr && after == muni_gcbLf)
    {
        return false; // GB3
    }
    if (IsControl(before) || IsControl(after))
    {
        return true; // GB4, GB5
    }
    if (JoinsHangul(before, after))
    {
        return false; // GB6 to GB8
    }
    if (after == muni_gcbExtend || after == muni_gcbZwj || after == muni_gcbSpacingMark ||
        before == muni_gcbPrepend)
    {
        return false; // GB9, GB9a, GB9b
    }
    if (state->linker && (properties & muni_graphemePropertyConjunct) >> 4 == muni_incbConsonant)
    {
        return false; // GB9c
    }
    if (state->emoji == EmojiJoined && before == muni_gcbZwj &&
        (properties & muni_graphemePropertyPictographic) != 0)
    {
        return false; // GB11
    }
    if (before == muni_gcbRegionalIndicator && after == muni_gcbRegionalIndicator &&
        state->oddRegional)
    {
        return false; // GB12, GB13
    }
    return true; // GB999
}

void muniGraphemeAdvance(muniGraphemeRules* state, uint8_t properties)
{
    if (properties == 0)
    {
        // Other, no Indic_Conjunct_Break and nothing Extended_Pictographic,
        // as most letters are: every field starts over.
        state->linker = false;
        state->emoji = EmojiNone;
        state->oddRegional = false;
        state->previous = muni_gcbOther;
        return;
    }
    uint8_t value = properties & muni_graphemePropertyBreak;
    uint8_t conjunct = (properties & muni_graphemePropertyConjunct) >> 4;
    if (conjunct == muni_incbLinker)
    {
        state->linker = true;
    }
    else if (conjunct != muni_incbExtend)
    {
        state->linker = false;
    }
    if ((properties & muni_graphemePropertyPictographic) != 0)
    {
        state->emoji = EmojiPictographic;
    }
    else if (value == muni_gcbExtend && state->emoji == EmojiPictographic)
    {
        state->emoji = EmojiPictographic;
    }
    else if (value == muni_gcbZwj && state->emoji == EmojiPictographic)
    {
        state->emoji = EmojiJoined;
    }
    else
    {
        state->emoji = EmojiNone;
    }
    state->oddRegional = value == muni_gcbRegionalIndicator && !state->oddRegional;
    state->previous = value;
}

// muniGraphemeAdvance sets every field from the code point alone, except
// that InCB=Extend carries a linker on, Extend and ZWJ carry an emoji
// sequence on, and a regional indicator flips the count. An open linker
// would join a consonant (GB9c) that a segmenter started at the code
// point breaks before, so InCB=Extend, ZWJ among it, ends no window. An
// open emoji sequence decides only after a ZWJ (GB11), and an open count
// only between two regional indicators, where that segmenter, counting
// one, joins; either way it never breaks where the whole text joins, and
// the boundary check refuses a position it does not break at.
bool muniGraphemeRestarts(uint32_t codePoint)
{
    return codePoint < 0x80 || muniLookupIndicConjunctBreak(codePoint) != muni_incbExtend;
}

// The value the engine carries is the code point's grapheme properties.
static void Absorb(muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    (void)codePoint;
    muniGraphemeAdvance(&segmenter->rules.grapheme, value);
}

// Before a code point whose grapheme properties are 0 (Other, no
// Indic_Conjunct_Break and nothing Extended_Pictographic, as most
// letters are) the rules join only after a prepended character (GB9b):
// such a code point is no control, no extending character, no spacing
// mark, no part of a Hangul syllable, no consonant and no regional
// indicator. Before the rest of ASCII they join only LF after CR (GB3)
// and anything but a control after a prepended character (GB9b): it is
// a control only when it is CR, LF or Control.
static muniDecision Decide(const muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    const muniGraphemeRules* state = &segmenter->rules.grapheme;
    bool boundary;
    if (value == 0)
    {
        boundary = state->previous != muni_gcbPrepend;
        MUNI_ASSERT(boundary == muniGraphemeIsBoundary(state, value));
    }
    else if (codePoint < 0x80)
    {
        boundary = !(state->previous == muni_gcbCr && value == muni_gcbLf) &&
                   !(state->previous == muni_gcbPrepend && !IsControl(value));
        MUNI_ASSERT(boundary == muniGraphemeIsBoundary(state, value));
    }
    else
    {
        boundary = muniGraphemeIsBoundary(state, value);
    }
    return boundary ? muni_decideBreak : muni_decideJoin;
}

// ASCII's grapheme properties without the table: its Grapheme_Cluster_Break
// is CR, LF, Control for the other C0 controls and DEL, or Other, and it
// has no Indic_Conjunct_Break and nothing Extended_Pictographic.
static uint8_t Lookup(const muniSegmenter* segmenter, uint32_t codePoint)
{
    (void)segmenter;
    if (codePoint < 0x80)
    {
        uint8_t value = codePoint == '\r'                       ? muni_gcbCr
                        : codePoint == '\n'                     ? muni_gcbLf
                        : codePoint < 0x20 || codePoint == 0x7F ? muni_gcbControl
                                                                : muni_gcbOther;
        MUNI_ASSERT(value == muniLookupGraphemeProperties(codePoint));
        return value;
    }
    return muniLookupGraphemeProperties(codePoint);
}

// The engine with the grapheme rules, in both entries below. The engine
// is called here once, so it stays inlined with the rules (segmenter.h).
static MUNI_ALWAYS_INLINE muniResult Step(muniSegmenter* segmenter, size_t* offsetOut)
{
    // Decide never holds, so Decide stands in for the resolve rule too.
    return muniSegmenterNext(segmenter, offsetOut, Lookup, Decide, Decide, Absorb, nullptr,
                             nullptr);
}

muniResult muniNextGraphemeSegment(muniSegmenter* segmenter, size_t* offsetOut)
{
    return Step(segmenter, offsetOut);
}

muniResult muniFillGraphemeSegments(muniSegmenter* segmenter, size_t* offsets, size_t capacity,
                                    size_t* countOut)
{
    size_t count = 0;
    muniResult status = muni_success;
    while (count < capacity)
    {
        size_t offset;
        status = Step(segmenter, &offset);
        if (status != muni_success)
        {
            break;
        }
        offsets[count] = offset;
        count += 1;
    }
    *countOut = count;
    return status;
}

// The rules read only the state muniGraphemeAdvance keeps.
size_t muniGraphemeWindow(const muniSegmenter* segmenter, uint32_t before, uint32_t last,
                          uint32_t next)
{
    (void)segmenter;
    (void)before;
    (void)next;
    return muniGraphemeRestarts(last) ? 1 : 0;
}
