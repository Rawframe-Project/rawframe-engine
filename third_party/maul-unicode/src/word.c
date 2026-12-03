// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Word boundaries, UAX #29 rules WB3 to WB999, and the kind of word each
// segment is. Rule WB4 makes Extend,
// Format and ZWJ transparent, so the letter and number rules look at the
// previous two code points that are not those. Three rules look one code
// point ahead: WB6 (a letter, then MidLetter, keeps together only when a
// letter follows), WB7b (the same for a Hebrew letter and a double quote)
// and WB12 (the same for numbers). Those hold the boundary before the
// middle code point until the next code point after rule WB4 is seen.

#include "complex.h"
#include "segmenter.h"
#include "tables.h"
#include "word_kind.h"

#include "maul-unicode/properties.h"
#include "maul-unicode/segment.h"

#define BIT(value) (1u << (value))

enum
{
    Newlines = BIT(muni_wbNewline) | BIT(muni_wbCr) | BIT(muni_wbLf),
    Ignored = BIT(muni_wbExtend) | BIT(muni_wbFormat) | BIT(muni_wbZwj),
    AHLetter = BIT(muni_wbALetter) | BIT(muni_wbHebrewLetter),
    MidNumLetQ = BIT(muni_wbMidNumLet) | BIT(muni_wbSingleQuote),
    MidLetterQ = BIT(muni_wbMidLetter) | MidNumLetQ,
    MidNumQ = BIT(muni_wbMidNum) | MidNumLetQ,
    Numeric = BIT(muni_wbNumeric),
    Katakana = BIT(muni_wbKatakana),
    ExtendNumLet = BIT(muni_wbExtendNumLet),
    Hebrew = BIT(muni_wbHebrewLetter),
};

MUNI_NODISCARD static bool In(uint8_t value, uint32_t set)
{
    return ((set >> (value & 31u)) & 1u) != 0;
}

// WB3 to WB4: the rules about the actual previous code point.
static muniDecision DecideAdjacent(const muniWordRules* state, uint8_t value, uint32_t codePoint)
{
    if (state->actual == muni_wbCr && value == muni_wbLf)
    {
        return muni_decideJoin; // WB3
    }
    if (In(state->actual, Newlines) || In(value, Newlines))
    {
        return muni_decideBreak; // WB3a, WB3b
    }
    if (state->actual == muni_wbZwj &&
        (muniLookupEmoji(codePoint) & muni_emojiExtendedPictographic) != 0)
    {
        return muni_decideJoin; // WB3c
    }
    if (state->actual == muni_wbWSegSpace && value == muni_wbWSegSpace)
    {
        return muni_decideJoin; // WB3d
    }
    if (In(value, Ignored))
    {
        return muni_decideJoin; // WB4
    }
    return muni_decideContinue;
}

// WB5 to WB7c: letters.
static muniDecision DecideLetters(const muniWordRules* state, uint8_t value)
{
    uint8_t previous = state->previous;
    if (In(previous, AHLetter) && In(value, AHLetter))
    {
        return muni_decideJoin; // WB5
    }
    if (previous == muni_wbHebrewLetter && value == muni_wbSingleQuote)
    {
        return muni_decideJoin; // WB7a, which also ends WB6 when it fails
    }
    if (In(previous, AHLetter) && In(value, MidLetterQ))
    {
        return muni_decideHold; // WB6
    }
    if (In(state->before, AHLetter) && In(previous, MidLetterQ) && In(value, AHLetter))
    {
        return muni_decideJoin; // WB7
    }
    if (previous == muni_wbHebrewLetter && value == muni_wbDoubleQuote)
    {
        return muni_decideHold; // WB7b
    }
    if (state->before == muni_wbHebrewLetter && previous == muni_wbDoubleQuote &&
        value == muni_wbHebrewLetter)
    {
        return muni_decideJoin; // WB7c
    }
    return muni_decideContinue;
}

// WB8 to WB13b: numbers, katakana and connectors.
static muniDecision DecideNumbers(const muniWordRules* state, uint8_t value)
{
    uint8_t previous = state->previous;
    if (In(previous, AHLetter | Numeric) && In(value, AHLetter | Numeric))
    {
        return muni_decideJoin; // WB8, WB9, WB10 (WB5 took letter pairs)
    }
    if (state->before == muni_wbNumeric && In(previous, MidNumQ) && value == muni_wbNumeric)
    {
        return muni_decideJoin; // WB11
    }
    if (previous == muni_wbNumeric && In(value, MidNumQ))
    {
        return muni_decideHold; // WB12
    }
    if (previous == muni_wbKatakana && value == muni_wbKatakana)
    {
        return muni_decideJoin; // WB13
    }
    if (In(previous, AHLetter | Numeric | Katakana | ExtendNumLet) && value == muni_wbExtendNumLet)
    {
        return muni_decideJoin; // WB13a
    }
    if (previous == muni_wbExtendNumLet && In(value, AHLetter | Numeric | Katakana))
    {
        return muni_decideJoin; // WB13b
    }
    return muni_decideContinue;
}

// WB3 to WB999 in order.
static muniDecision DecideAll(const muniWordRules* state, uint8_t value, uint32_t codePoint)
{
    muniDecision decision = DecideAdjacent(state, value, codePoint);
    if (decision == muni_decideContinue)
    {
        decision = DecideLetters(state, value);
    }
    if (decision == muni_decideContinue)
    {
        decision = DecideNumbers(state, value);
    }
    if (decision != muni_decideContinue)
    {
        return decision;
    }
    if (state->previous == muni_wbRegionalIndicator && value == muni_wbRegionalIndicator &&
        state->oddRegional)
    {
        return muni_decideJoin; // WB15, WB16
    }
    return muni_decideBreak; // WB999
}

// What the rules decide between two adjacent code points when no code
// point that WB4 skips lies between them, so that the actual previous
// code point is the previous one: for each class of the previous code
// point, the classes after it that join, that start a hold, and that the
// rules decide only with more than the two (WB3c reads Extended_
// Pictographic, WB7, WB7c and WB11 the code point before, and WB15 and
// WB16 the count of regional indicators). The rest break. Rows not
// named join only Extend, Format and ZWJ (WB4).
typedef struct WordPair
{
    uint32_t join;
    uint32_t hold;
    uint32_t more;
} WordPair;

static const WordPair s_pairs[muni_wbWSegSpace + 1] = {
    [muni_wbOther] = {Ignored, 0, 0},
    [muni_wbCr] = {BIT(muni_wbLf), 0, 0},
    [muni_wbLf] = {0, 0, 0},
    [muni_wbNewline] = {0, 0, 0},
    [muni_wbExtend] = {Ignored, 0, 0},
    [muni_wbZwj] = {0, 0, ~0u},
    [muni_wbRegionalIndicator] = {Ignored, 0, BIT(muni_wbRegionalIndicator)},
    [muni_wbFormat] = {Ignored, 0, 0},
    [muni_wbKatakana] = {Ignored | Katakana | ExtendNumLet, 0, 0},
    [muni_wbHebrewLetter] = {Ignored | AHLetter | Numeric | ExtendNumLet | BIT(muni_wbSingleQuote),
                             (MidLetterQ & ~BIT(muni_wbSingleQuote)) | BIT(muni_wbDoubleQuote), 0},
    [muni_wbALetter] = {Ignored | AHLetter | Numeric | ExtendNumLet, MidLetterQ, 0},
    [muni_wbSingleQuote] = {Ignored, 0, AHLetter | Numeric},
    [muni_wbDoubleQuote] = {Ignored, 0, Hebrew},
    [muni_wbMidNumLet] = {Ignored, 0, AHLetter | Numeric},
    [muni_wbMidLetter] = {Ignored, 0, AHLetter},
    [muni_wbMidNum] = {Ignored, 0, Numeric},
    [muni_wbNumeric] = {Ignored | AHLetter | Numeric | ExtendNumLet, MidNumQ, 0},
    [muni_wbExtendNumLet] = {Ignored | AHLetter | Numeric | Katakana | ExtendNumLet, 0, 0},
    [muni_wbWSegSpace] = {Ignored | BIT(muni_wbWSegSpace), 0, 0},
};

static muniDecision Decide(const muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    const muniWordRules* state = &segmenter->rules.word;
    muniComplexAnswer complex = muniComplexBreakAt(segmenter);
    if (complex != muni_complexNone)
    {
        // Inside an SA run the caller's segmenter replaces the rules,
        // except that WB4 keeps marks with their letters.
        return complex == muni_complexBreak && !In(value, Ignored) ? muni_decideBreak
                                                                   : muni_decideJoin;
    }
    if (state->actual == state->previous)
    {
        // Load keeps previous within the classes.
        const WordPair* pair = &s_pairs[state->previous];
        if (!In(value, pair->more))
        {
            muniDecision decision = In(value, pair->join)   ? muni_decideJoin
                                    : In(value, pair->hold) ? muni_decideHold
                                                            : muni_decideBreak;
            MUNI_ASSERT(decision == DecideAll(state, value, codePoint));
            return decision;
        }
    }
    return DecideAll(state, value, codePoint);
}

// While a hold is open, previous is the middle code point and before is
// what precedes it. The hold resolves at the next code point after WB4.
static muniDecision Resolve(const muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    (void)codePoint;
    const muniWordRules* state = &segmenter->rules.word;
    if (value == muni_segmentEnd)
    {
        return muni_decideBreak;
    }
    if (In(value, Ignored))
    {
        return muni_decideContinue; // WB4
    }
    uint32_t need = state->before == muni_wbNumeric         ? Numeric
                    : state->previous == muni_wbDoubleQuote ? Hebrew
                                                            : AHLetter;
    return In(value, need) ? muni_decideJoin : muni_decideBreak;
}

// The kind of word a code point makes of its segment, which takes the
// highest kind of its code points, as a rule status would. A connector
// (ExtendNumLet) or a mark joins a word but makes none. OTHER_KIND marks
// Word_Break=Other, whose kind depends on more than the class.
#define OTHER_KIND 0xFF

static const uint8_t s_kinds[muni_wbWSegSpace + 1] = {
    [muni_wbOther] = OTHER_KIND,
    [muni_wbALetter] = muni_wordLetter,
    [muni_wbHebrewLetter] = muni_wordLetter,
    [muni_wbKatakana] = muni_wordKana,
    [muni_wbNumeric] = muni_wordNumber,
};

static uint8_t KindOf(uint8_t value, uint32_t codePoint)
{
    uint8_t kind = value <= muni_wbWSegSpace ? s_kinds[value] : muni_wordNone;
    if (kind != OTHER_KIND)
    {
        return kind;
    }
    // Punctuation and symbols, most Other text, take no lookup.
    return codePoint < MUNI_FIRST_WORD_OTHER ? muni_wordNone : muniWordOtherKind(codePoint);
}

// A boundary closes the segment's kind. The text after a held boundary is
// only the middle code point of WB6, WB7b or WB12 and marks, which make no
// word, so it needs no kind of its own when the hold fails.
static void Boundary(muniSegmenter* segmenter)
{
    muniWordRules* state = &segmenter->rules.word;
    state->reportedKind = state->kind;
    state->kind = muni_wordNone;
}

static void Absorb(muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    muniWordRules* state = &segmenter->rules.word;
    muniComplexTrack(segmenter, codePoint);
    uint8_t kind = KindOf(value, codePoint);
    state->kind = kind > state->kind ? kind : state->kind;
    // WB4 skips Extend, Format and ZWJ, except at the start and after a
    // newline, where they count as themselves.
    bool skipped = In(value, Ignored) && segmenter->started && !In(state->actual, Newlines);
    if (!skipped)
    {
        state->oddRegional = value == muni_wbRegionalIndicator && !state->oddRegional;
        state->before = state->previous;
        state->previous = value;
    }
    state->actual = value;
}

static uint8_t Lookup(const muniSegmenter* segmenter, uint32_t codePoint)
{
    uint8_t value = muniLookupWordBreak(codePoint);
    uint32_t count = segmenter->rules.word.overrideCount;
    return count == 0
               ? value
               : muniOverrideClass(segmenter->overrides, count, codePoint, value, muni_wbWSegSpace);
}

muniResult muniNextWordSegment(muniSegmenter* segmenter, size_t* offsetOut)
{
    return muniSegmenterNext(segmenter, offsetOut, Lookup, Decide, Resolve, Absorb, Boundary);
}

// When neither code point is skipped by WB4, they are the actual,
// previous and before code points, and the count of regional indicators
// is even unless last is one. A hold can be open only at last (WB6, WB7b,
// WB12), and whether it is depends on before and last alone: the rules
// that read what precedes before (WB7, WB7c, WB11) never hold, and decide
// about a class no holding rule takes. The kind of the segment so far
// stays open, but no decision reads it.
size_t muniWordWindow(const muniSegmenter* segmenter, uint32_t before, uint32_t last, uint32_t next)
{
    uint8_t first = Lookup(segmenter, before);
    uint8_t second = Lookup(segmenter, last);
    if (In(first, Ignored) || In(second, Ignored) || second == muni_wbRegionalIndicator ||
        muniComplexInside(segmenter, last, next))
    {
        return 0;
    }
    return 2;
}
