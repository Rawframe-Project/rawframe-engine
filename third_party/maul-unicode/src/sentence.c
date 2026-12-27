// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Sentence boundaries, UAX #29 rules SB3 to SB998. Rule SB5 makes Extend
// and Format transparent. A sentence can end after "SATerm Close* Sp*";
// the state tracks how far into such an ending the text is. Rule SB8
// looks ahead without limit: after "ATerm Close* Sp*" there is no
// boundary when a lowercase letter follows before any letter, separator
// or terminator. The engine holds the boundary while it reads on.

#include "segmenter.h"
#include "tables.h"

#include "maul-unicode/properties.h"

#define BIT(value) (1u << (value))

// Where a sentence ending stands.
enum
{
    EndingNone = 0,
    EndingTerm = 1,  // SATerm Close*
    EndingSpace = 2, // SATerm Close* Sp+
};
static_assert((int)EndingSpace == (int)muni_sentenceEndingLast,
              "segment.c checks the ending up to it");

enum
{
    ParaSep = BIT(muni_sbSep) | BIT(muni_sbCr) | BIT(muni_sbLf),
    Ignored = BIT(muni_sbExtend) | BIT(muni_sbFormat),
    SATerm = BIT(muni_sbSTerm) | BIT(muni_sbATerm),
    UpperLower = BIT(muni_sbUpper) | BIT(muni_sbLower),
    // What stops the SB8 lookahead, Lower aside.
    Stops = BIT(muni_sbOLetter) | BIT(muni_sbUpper) | ParaSep | SATerm,
};

MUNI_NODISCARD static bool In(uint8_t value, uint32_t set)
{
    return ((set >> (value & 31u)) & 1u) != 0;
}

// SB8 to SB11: after "SATerm Close* Sp*".
static muniDecision DecideEnding(const muniSentenceRules* state, uint8_t value)
{
    if (In(value, BIT(muni_sbSContinue) | SATerm))
    {
        return muni_decideJoin; // SB8a
    }
    if (state->ending == EndingTerm && In(value, BIT(muni_sbClose) | BIT(muni_sbSp) | ParaSep))
    {
        return muni_decideJoin; // SB9
    }
    if (In(value, BIT(muni_sbSp) | ParaSep))
    {
        return muni_decideJoin; // SB10
    }
    if (state->aterm && value == muni_sbLower)
    {
        return muni_decideJoin; // SB8
    }
    if (state->aterm && !In(value, Stops))
    {
        return muni_decideHold; // SB8, until a Lower or a stop
    }
    return muni_decideBreak; // SB11
}

// SB3 to SB998 in order.
static muniDecision DecideRules(const muniSentenceRules* state, uint8_t value)
{
    if (state->actual == muni_sbCr && value == muni_sbLf)
    {
        return muni_decideJoin; // SB3
    }
    if (In(state->actual, ParaSep))
    {
        return muni_decideBreak; // SB4
    }
    if (In(value, Ignored))
    {
        return muni_decideJoin; // SB5
    }
    if (state->previous == muni_sbATerm && value == muni_sbNumeric)
    {
        return muni_decideJoin; // SB6
    }
    if (In(state->before, UpperLower) && state->previous == muni_sbATerm && value == muni_sbUpper)
    {
        return muni_decideJoin; // SB7
    }
    if (state->ending != EndingNone)
    {
        return DecideEnding(state, value);
    }
    return muni_decideJoin; // SB998
}

static muniDecision Decide(const muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    (void)codePoint;
    return DecideRules(&segmenter->rules.sentence, value);
}

// While SB8 holds: a Lower keeps the sentence going, a stop ends it at
// the held boundary, and anything else is read past.
static muniDecision Resolve(const muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    (void)segmenter;
    (void)codePoint;
    if (value == muni_segmentEnd)
    {
        return muni_decideBreak;
    }
    if (value == muni_sbLower)
    {
        return muni_decideJoin;
    }
    return In(value, Stops) ? muni_decideBreak : muni_decideContinue;
}

static uint8_t NextEnding(const muniSentenceRules* state, uint8_t value)
{
    if (In(value, SATerm))
    {
        return EndingTerm;
    }
    if (value == muni_sbClose && state->ending == EndingTerm)
    {
        return EndingTerm;
    }
    if (value == muni_sbSp && state->ending != EndingNone)
    {
        return EndingSpace;
    }
    return EndingNone;
}

static void Absorb(muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    (void)codePoint;
    muniSentenceRules* state = &segmenter->rules.sentence;
    // SB5 skips Extend and Format, except at the start and after a
    // paragraph separator, where they count as themselves.
    bool skipped = In(value, Ignored) && segmenter->started && !In(state->actual, ParaSep);
    if (!skipped)
    {
        state->ending = NextEnding(state, value);
        if (In(value, SATerm))
        {
            state->aterm = value == muni_sbATerm;
        }
        state->before = state->previous;
        state->previous = value;
    }
    state->actual = value;
}

static uint8_t Lookup(const muniSegmenter* segmenter, uint32_t codePoint)
{
    uint8_t value = muniLookupSentenceBreak(codePoint);
    uint32_t count = segmenter->rules.sentence.overrideCount;
    return count == 0
               ? value
               : muniOverrideClass(segmenter->overrides, count, codePoint, value, muni_sbClose);
}

// Reads past the code points no rule can break before, most of a
// sentence, with the state in locals. While no sentence ending is open
// and the previous code point is neither an ATerm nor a paragraph
// separator, the rules join every code point but a terminator or a
// paragraph separator: SB4 and SB6 to SB11 need one before the position.
// Absorbing such a code point opens no ending and moves only the classes
// before. Reads nothing while a hold is open, and stops at a terminator
// or a paragraph separator, which the engine decides, and in the last
// four bytes of the piece.
static void Skip(muniSegmenter* segmenter)
{
    muniSentenceRules* state = &segmenter->rules.sentence;
    muniCursor* cursor = &segmenter->cursor;
    if (!segmenter->started || segmenter->holding || cursor->pendingCount != 0 ||
        state->ending != EndingNone || state->previous == muni_sbATerm ||
        In(state->actual, ParaSep))
    {
        return;
    }
    const uint8_t* text = cursor->text;
    size_t start = cursor->position;
    size_t position = start;
    size_t length = cursor->length;
    uint8_t actual = state->actual;
    uint8_t previous = state->previous;
    uint8_t before = state->before;
    while (length - position >= 4)
    {
        uint32_t codePoint;
        size_t size;
        (void)muniStepUtf8(text + position, length - position, &codePoint, &size);
        uint8_t value = Lookup(segmenter, codePoint);
        if (In(value, ParaSep | SATerm))
        {
            break;
        }
#ifndef NDEBUG
        muniSentenceRules now = *state;
        now.actual = actual;
        now.previous = previous;
        now.before = before;
        MUNI_ASSERT(DecideRules(&now, value) == muni_decideJoin &&
                    NextEnding(&now, value) == EndingNone);
#endif
        if (!In(value, Ignored))
        {
            before = previous;
            previous = value;
        }
        actual = value;
        position += size;
    }
    cursor->offset += position - start;
    cursor->position = position;
    state->actual = actual;
    state->previous = previous;
    state->before = before;
}

muniResult muniNextSentenceSegment(muniSegmenter* segmenter, size_t* offsetOut)
{
    return muniSegmenterNext(segmenter, offsetOut, Lookup, Decide, Resolve, Absorb, nullptr, Skip);
}

// After a paragraph separator, which SB4 breaks after and which ends any
// SB8 hold and every sentence ending, the state is that of the start of
// the text: the class before the separator is read only after an ATerm
// (SB7), and whether the last terminator was an ATerm only within an
// ending, which a later terminator starts. A terminator ends any SB8 hold
// too and starts an ending whatever came before, so after one, or after
// one and a space, the ending and its kind are known; with no Extend or
// Format before the terminator, which SB5 would skip, the class before is
// the code point before.
size_t muniSentenceWindow(const muniSegmenter* segmenter, uint32_t before, uint32_t last,
                          uint32_t next)
{
    (void)next;
    uint8_t second = Lookup(segmenter, last);
    if (In(second, ParaSep))
    {
        return 1;
    }
    uint8_t first = Lookup(segmenter, before);
    if (!In(first, Ignored) && (In(second, SATerm) || (In(first, SATerm) && second == muni_sbSp)))
    {
        return 2;
    }
    return 0;
}
