// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The rules of line breaking, UAX #14 rules LB1 to LB31, shared by the
// default rules in line.c and the tailored ones in line_tailored.c.
// Classes are resolved by LB1 in the lookup. Rule LB9 folds combining
// marks and ZWJ into the class before them, so most rules look at the previous class after LB9 and,
// for a few, the one before it; rules of the form "X SP* ×" look at the
// last class other than SP. Other properties (General_Category, East
// Asian width, Extended_Pictographic) are read from the code points
// behind those classes only when a rule needs them.
//
// Five rules look ahead, and hold the boundary until they can decide:
// LB15b and LB19a one code point past a quotation mark, LB15c one past an
// infix separator, LB25 one or two past an opening punctuation after a
// prefix or postfix, and LB28a one past an aksara.
//
// The strictness levels of CSS Text 3 tailor the rules. Loose resolves
// CJ as ID in LB1; the other breaks a level allows are added after the
// glue of LB11 to LB12a and yield only to it, to the hard breaks and
// spaces of LB4 to LB10, and to LB14 and LB15a, which keep an opening
// punctuation or quotation mark with what follows. Anywhere replaces the
// rules by grapheme cluster boundaries, in line_anywhere.c.
//
// Each of line.c and line_tailored.c calls the rule loop once, so the
// compiler inlines the rules into it; a second call in one file gets the
// loop outlined, with the rules called through pointers. The lookup and
// muniLineDecide take a constant tailored, false in line.c, so the
// default loop reads no setting.

#ifndef MAUL_UNICODE_SRC_LINE_RULES_H
#define MAUL_UNICODE_SRC_LINE_RULES_H

#include "complex.h"
#include "segmenter.h"
#include "tables.h"

#include "maul-unicode/properties.h"

#define BIT(value)    ((uint64_t)1 << (value))
#define DOTTED_CIRCLE 0x25CCu
#define LATIN_A       0x41u

// The start of the text as a class. LB1 resolves XX, so it never occurs.
enum
{
    Sot = muni_lbXx,
};

// The kinds of hold.
enum
{
    HoldFinalQuote = 0, // LB15b: SP × final quotation mark, if a closer follows
    HoldInfix = 1,      // LB15c: SP ÷ IS, if a digit follows
    HoldEastAsian = 2,  // LB19a: East Asian × initial quotation mark
    HoldPrefix = 3,     // LB25: (PR | PO) × OP, if (IS)? NU follows
    HoldAksara = 4,     // LB28a: aksara × aksara, if VF follows
};
static_assert((int)HoldAksara == (int)muni_lineHoldLast, "segment.c checks the hold kind up to it");

// Where an LB25 number stands.
enum
{
    NumberNone = 0,
    NumberDigits = 1, // NU (SY | IS)*
    NumberClosed = 2, // NU (SY | IS)* (CL | CP)
};
static_assert((int)NumberClosed == (int)muni_lineNumberLast,
              "segment.c checks the number state up to it");

enum : uint64_t
{
    Hard = BIT(muni_lbBk) | BIT(muni_lbCr) | BIT(muni_lbLf) | BIT(muni_lbNl),
    Marks = BIT(muni_lbCm) | BIT(muni_lbZwj),
    // The classes rule LB9 does not fold marks into.
    NoBase = Hard | BIT(muni_lbSp) | BIT(muni_lbZw),
    Letters = BIT(muni_lbAl) | BIT(muni_lbHl),
    Hyphens = BIT(muni_lbHy) | BIT(muni_lbHh),
    Affixes = BIT(muni_lbPr) | BIT(muni_lbPo),
    Jamo = BIT(muni_lbJl) | BIT(muni_lbJv) | BIT(muni_lbJt) | BIT(muni_lbH2) | BIT(muni_lbH3),
    Ideographs = BIT(muni_lbId) | BIT(muni_lbEb) | BIT(muni_lbEm),
    // What may precede an LB15a initial quotation mark.
    QuoteOpeners = BIT(Sot) | Hard | BIT(muni_lbOp) | BIT(muni_lbQu) | BIT(muni_lbGl) |
                   BIT(muni_lbSp) | BIT(muni_lbZw),
    // What may follow an LB15b final quotation mark.
    QuoteClosers = Hard | BIT(muni_lbSp) | BIT(muni_lbGl) | BIT(muni_lbWj) | BIT(muni_lbCl) |
                   BIT(muni_lbQu) | BIT(muni_lbCp) | BIT(muni_lbEx) | BIT(muni_lbIs) |
                   BIT(muni_lbSy) | BIT(muni_lbZw),
    // Classes no rule folds or counts across: after two of them, or one
    // and a space, the state is theirs (muniLineWindowOf).
    Plain = Letters | Ideographs | BIT(muni_lbNu),
    // What may precede an LB20a word-initial hyphen.
    WordStarts =
        BIT(Sot) | Hard | BIT(muni_lbSp) | BIT(muni_lbZw) | BIT(muni_lbCb) | BIT(muni_lbGl),
};

MUNI_NODISCARD static inline bool In(uint8_t value, uint64_t set)
{
    return ((set >> (value & 63u)) & 1u) != 0;
}

MUNI_NODISCARD static inline bool IsEastAsian(uint32_t codePoint)
{
    uint8_t width = muniLookupEastAsianWidth(codePoint);
    return width == muni_eawFullwidth || width == muni_eawWide || width == muni_eawHalfwidth;
}

// East_Asian_Width Ambiguous, Fullwidth or Wide, the affixes CSS's loose
// level lets a line break around in Chinese and Japanese.
MUNI_NODISCARD static inline bool IsWide(uint32_t codePoint)
{
    uint8_t width = muniLookupEastAsianWidth(codePoint);
    return width == muni_eawAmbiguous || width == muni_eawFullwidth || width == muni_eawWide;
}

MUNI_NODISCARD static inline bool IsIterationMark(uint32_t codePoint)
{
    return codePoint == 0x3005 || codePoint == 0x303B || codePoint == 0x309D ||
           codePoint == 0x309E || codePoint == 0x30FD || codePoint == 0x30FE;
}

MUNI_NODISCARD static inline bool IsCenteredPunctuation(uint32_t codePoint)
{
    switch (codePoint)
    {
    case 0x203C:
    case 0x2047:
    case 0x2048:
    case 0x2049:
    case 0x30FB:
    case 0xFF01:
    case 0xFF1A:
    case 0xFF1B:
    case 0xFF1F:
    case 0xFF65:
        return true;
    default:
        return false;
    }
}

static inline uint8_t Category(uint32_t codePoint)
{
    return muniLookupGeneralCategory(codePoint);
}

// AK, AS or U+25CC DOTTED CIRCLE, the bases of LB28a.
MUNI_NODISCARD static inline bool IsAksara(uint8_t value, uint32_t codePoint)
{
    return value == muni_lbAk || value == muni_lbAs || codePoint == DOTTED_CIRCLE;
}

// LB1: AI, SG and XX are AL; SA is CM for marks and AL otherwise; CJ is
// NS, or ID at the loose level, which only a tailored loop asks about.
static inline uint8_t muniLineLookup(const muniSegmenter* segmenter, uint32_t codePoint,
                                     bool tailored)
{
    uint8_t value = muniLookupLineBreak(codePoint);
    switch (value)
    {
    case muni_lbAi:
    case muni_lbSg:
    case muni_lbXx:
        return muni_lbAl;
    case muni_lbSa:
    {
        uint8_t category = Category(codePoint);
        return category == muni_gcMn || category == muni_gcMc ? muni_lbCm : muni_lbAl;
    }
    case muni_lbCj:
        return tailored && muniLineStrictness(segmenter) == muni_lineBreakLoose ? muni_lbId
                                                                                : muni_lbNs;
    default:
        return value;
    }
}

// LB4 to LB8a: hard breaks, spaces and ZWJ, on the actual classes.
static inline muniDecision DecideHard(const muniLineRules* state, uint8_t value)
{
    if (state->actual == muni_lbBk)
    {
        return muni_decideMandatory; // LB4
    }
    if (state->actual == muni_lbCr && value == muni_lbLf)
    {
        return muni_decideJoin; // LB5
    }
    if (In(state->actual, BIT(muni_lbCr) | BIT(muni_lbLf) | BIT(muni_lbNl)))
    {
        return muni_decideMandatory; // LB5
    }
    if (In(value, Hard | BIT(muni_lbSp) | BIT(muni_lbZw)))
    {
        return muni_decideJoin; // LB6, LB7
    }
    if (state->lead == muni_lbZw)
    {
        return muni_decideBreak; // LB8
    }
    if (state->actual == muni_lbZwj)
    {
        return muni_decideJoin; // LB8a
    }
    return muni_decideContinue;
}

// LB19 and LB19a: quotation marks.
static inline muniDecision DecideQuotes(const muniLineRules* state, uint8_t value,
                                        uint32_t codePoint)
{
    if (value == muni_lbQu)
    {
        if (Category(codePoint) != muni_gcPi)
        {
            return muni_decideJoin; // LB19
        }
        if (!IsEastAsian(state->previousCodePoint) || state->previous == muni_lbBb)
        {
            return muni_decideJoin; // LB19a, or LB21 whatever follows
        }
        return (muniDecision)(muni_decideHold + HoldEastAsian); // LB19a
    }
    if (state->previous == muni_lbQu)
    {
        if (Category(state->previousCodePoint) != muni_gcPf)
        {
            return muni_decideJoin; // LB19
        }
        if (!IsEastAsian(codePoint) || state->before == Sot || !IsEastAsian(state->beforeCodePoint))
        {
            return muni_decideJoin; // LB19a
        }
    }
    return muni_decideContinue;
}

// LB11 to LB12a: glue.
static inline muniDecision DecideGlue(const muniLineRules* state, uint8_t value)
{
    uint8_t previous = state->previous;
    if (value == muni_lbWj || previous == muni_lbWj || previous == muni_lbGl)
    {
        return muni_decideJoin; // LB11, LB12
    }
    if (value == muni_lbGl && !In(previous, BIT(muni_lbSp) | Hyphens))
    {
        return muni_decideJoin; // LB12a
    }
    return muni_decideContinue;
}

// The breaks the CSS strictness level allows before the code point that
// the rules from LB13 on would forbid, but not after an opening
// punctuation or quotation mark (LB14, LB15a). Loose resolves CJ as ID in
// the lookup instead.
MUNI_NODISCARD static inline bool AllowedByLevel(const muniSegmenter* segmenter,
                                                 const muniLineRules* state, uint8_t value,
                                                 uint32_t codePoint)
{
    uint8_t level = muniLineStrictness(segmenter);
    bool chineseJapanese = muniLineWritingSystem(segmenter) == muni_writingChineseJapanese;
    if (level != muni_lineBreakLoose && !chineseJapanese)
    {
        return false; // normal and strict add nothing outside Chinese and Japanese
    }
    if (state->lead == muni_lbOp || (state->lead == muni_lbQu && state->leadInitialQuote))
    {
        return false;
    }
    if (chineseJapanese && level != muni_lineBreakStrict &&
        (codePoint == 0x301C || codePoint == 0x30A0))
    {
        return true; // normal and loose: CJK hyphen-like characters
    }
    if (level != muni_lineBreakLoose)
    {
        return false;
    }
    if ((codePoint == 0x2010 || codePoint == 0x2013) && state->previous == muni_lbId)
    {
        return true; // hyphens after an ideograph
    }
    if (IsIterationMark(codePoint) || (value == muni_lbIn && state->previous == muni_lbIn))
    {
        return true; // iteration marks, inseparable characters
    }
    if (!chineseJapanese)
    {
        return false;
    }
    if (IsCenteredPunctuation(codePoint) || (value == muni_lbPo && IsWide(codePoint)))
    {
        return true; // centered punctuation, postfixes
    }
    // After a prefix, but not before a closing punctuation (LB13).
    return state->previous == muni_lbPr && IsWide(state->previousCodePoint) &&
           !In(value, BIT(muni_lbCl) | BIT(muni_lbCp) | BIT(muni_lbEx) | BIT(muni_lbSy));
}

// LB13 to LB19a: punctuation and spaces.
static inline muniDecision DecidePunctuation(const muniLineRules* state, uint8_t value,
                                             uint32_t codePoint)
{
    uint8_t previous = state->previous;
    if (In(value, BIT(muni_lbCl) | BIT(muni_lbCp) | BIT(muni_lbEx) | BIT(muni_lbSy)))
    {
        return muni_decideJoin; // LB13
    }
    if (state->lead == muni_lbOp || (state->lead == muni_lbQu && state->leadInitialQuote))
    {
        return muni_decideJoin; // LB14, LB15a
    }
    if (value == muni_lbQu && Category(codePoint) == muni_gcPf)
    {
        // LB15b when a space precedes; otherwise LB19 joins.
        return previous == muni_lbSp ? (muniDecision)(muni_decideHold + HoldFinalQuote)
                                     : muni_decideJoin;
    }
    if (value == muni_lbIs)
    {
        // LB15c when a space precedes; otherwise LB15d joins.
        return previous == muni_lbSp ? (muniDecision)(muni_decideHold + HoldInfix)
                                     : muni_decideJoin;
    }
    if ((In(state->lead, BIT(muni_lbCl) | BIT(muni_lbCp)) && value == muni_lbNs) ||
        (state->lead == muni_lbB2 && value == muni_lbB2))
    {
        return muni_decideJoin; // LB16, LB17
    }
    if (previous == muni_lbSp)
    {
        return muni_decideBreak; // LB18
    }
    return DecideQuotes(state, value, codePoint);
}

// LB25: numbers.
static inline muniDecision DecideNumber(const muniLineRules* state, uint8_t value)
{
    if (state->number == NumberClosed && In(value, Affixes))
    {
        return muni_decideJoin;
    }
    if (state->number == NumberDigits && In(value, Affixes | BIT(muni_lbNu)))
    {
        return muni_decideJoin;
    }
    if (In(state->previous, Affixes) && value == muni_lbOp)
    {
        return (muniDecision)(muni_decideHold + HoldPrefix);
    }
    if (In(state->previous, Affixes | BIT(muni_lbHy) | BIT(muni_lbIs)) && value == muni_lbNu)
    {
        return muni_decideJoin;
    }
    return muni_decideContinue;
}

// LB20 to LB25: contingent breaks, hyphens, affixes and numbers.
static inline muniDecision DecideWords(const muniLineRules* state, uint8_t value)
{
    uint8_t previous = state->previous;
    if (value == muni_lbCb || previous == muni_lbCb)
    {
        return muni_decideBreak; // LB20
    }
    if (In(previous, Hyphens) && In(state->before, WordStarts) && In(value, Letters))
    {
        return muni_decideJoin; // LB20a
    }
    if (In(value, BIT(muni_lbBa) | Hyphens | BIT(muni_lbNs)) || previous == muni_lbBb)
    {
        return muni_decideJoin; // LB21
    }
    if ((state->before == muni_lbHl && In(previous, Hyphens) && value != muni_lbHl) ||
        (previous == muni_lbSy && value == muni_lbHl) || value == muni_lbIn)
    {
        return muni_decideJoin; // LB21a, LB21b, LB22
    }
    if ((In(previous, Letters) && value == muni_lbNu) ||
        (previous == muni_lbNu && In(value, Letters)))
    {
        return muni_decideJoin; // LB23
    }
    if ((previous == muni_lbPr && In(value, Ideographs)) ||
        (In(previous, Ideographs) && value == muni_lbPo))
    {
        return muni_decideJoin; // LB23a
    }
    if ((In(previous, Affixes) && In(value, Letters)) ||
        (In(previous, Letters) && In(value, Affixes)))
    {
        return muni_decideJoin; // LB24
    }
    return DecideNumber(state, value);
}

// LB26 to LB28a: Korean syllables, letters and Brahmic syllables.
static inline muniDecision DecideSyllables(const muniLineRules* state, uint8_t value,
                                           uint32_t codePoint)
{
    uint8_t previous = state->previous;
    if ((previous == muni_lbJl &&
         In(value, BIT(muni_lbJl) | BIT(muni_lbJv) | BIT(muni_lbH2) | BIT(muni_lbH3))) ||
        (In(previous, BIT(muni_lbJv) | BIT(muni_lbH2)) &&
         In(value, BIT(muni_lbJv) | BIT(muni_lbJt))) ||
        (In(previous, BIT(muni_lbJt) | BIT(muni_lbH3)) && value == muni_lbJt))
    {
        return muni_decideJoin; // LB26
    }
    if ((In(previous, Jamo) && value == muni_lbPo) || (previous == muni_lbPr && In(value, Jamo)) ||
        (In(previous, Letters) && In(value, Letters)))
    {
        return muni_decideJoin; // LB27, LB28
    }
    bool aksara = IsAksara(previous, state->previousCodePoint);
    if ((previous == muni_lbAp && IsAksara(value, codePoint)) ||
        (aksara && In(value, BIT(muni_lbVf) | BIT(muni_lbVi))) ||
        (IsAksara(state->before, state->beforeCodePoint) && previous == muni_lbVi &&
         (value == muni_lbAk || codePoint == DOTTED_CIRCLE)))
    {
        return muni_decideJoin; // LB28a
    }
    if (aksara && IsAksara(value, codePoint))
    {
        return (muniDecision)(muni_decideHold + HoldAksara); // LB28a
    }
    return muni_decideContinue;
}

// LB29 to LB31.
static inline muniDecision DecideRest(const muniLineRules* state, uint8_t value, uint32_t codePoint)
{
    uint8_t previous = state->previous;
    if (previous == muni_lbIs && In(value, Letters))
    {
        return muni_decideJoin; // LB29
    }
    if ((In(previous, Letters | BIT(muni_lbNu)) && value == muni_lbOp && !IsEastAsian(codePoint)) ||
        (previous == muni_lbCp && !IsEastAsian(state->previousCodePoint) &&
         In(value, Letters | BIT(muni_lbNu))))
    {
        return muni_decideJoin; // LB30
    }
    if (previous == muni_lbRi && value == muni_lbRi && state->oddRegional)
    {
        return muni_decideJoin; // LB30a
    }
    if (value == muni_lbEm &&
        (previous == muni_lbEb ||
         (Category(state->previousCodePoint) == muni_gcCn &&
          (muniLookupEmoji(state->previousCodePoint) & muni_emojiExtendedPictographic) != 0)))
    {
        return muni_decideJoin; // LB30b
    }
    return muni_decideBreak; // LB31
}

// The rules of UAX #14 in order, with the breaks of the strictness level
// when tailored.
static inline muniDecision DecideAll(const muniSegmenter* segmenter, uint8_t value,
                                     uint32_t codePoint, bool tailored)
{
    const muniLineRules* state = &segmenter->rules.line;
    muniDecision decision = DecideHard(state, value);
    if (decision != muni_decideContinue)
    {
        return decision;
    }
    if (muniComplexBreakAt(segmenter) == muni_complexBreak && !In(value, Marks))
    {
        return muni_decideBreak; // a break the caller's SA segmenter found
    }
    if (In(value, Marks))
    {
        if (!In(state->previous, NoBase))
        {
            return muni_decideJoin; // LB9
        }
        value = muni_lbAl; // LB10
        codePoint = LATIN_A;
    }
    decision = DecideGlue(state, value);
    if (decision != muni_decideContinue)
    {
        return decision;
    }
    if (tailored && AllowedByLevel(segmenter, state, value, codePoint))
    {
        return muni_decideBreak;
    }
    decision = DecidePunctuation(state, value, codePoint);
    if (decision == muni_decideContinue)
    {
        decision = DecideWords(state, value);
    }
    if (decision == muni_decideContinue)
    {
        decision = DecideSyllables(state, value, codePoint);
    }
    return decision == muni_decideContinue ? DecideRest(state, value, codePoint) : decision;
}

// What the default rules decide between two code points from their
// classes alone, when the previous code point is the actual one (no mark
// folded into it, LB9) and the last one other than a space (no SP*
// between, LB14 to LB17), and no SA break applies. For each class of the
// previous code point: the classes after it that join, that start the
// LB25 hold (PR or PO before OP), and that need more than the two
// classes; the rest break. A row of ALL_CLASSES in more is a class the
// rules read more about (the hard breaks, ZW, QU, the hyphens of LB20a
// and LB21a, the aksaras of LB28a, RI), or one LB1 resolves away. Columns
// that need more: QU (LB15a to LB19a read General_Category and East
// Asian width), EM (LB30b reads the code point before), Affixes or NU
// after CL, CP, IS or SY (LB25's number state), OP after a letter or a
// number and a letter or a number after CP (LB30 reads East Asian width),
// and the aksaras after AL, which may be U+25CC (LB28a).
//
// The table reads nothing but the two classes, so it holds only for the
// state the rules read beside them: numbers lists the LB25 number states
// a row's answers hold for, and the previous code point must not be
// U+25CC (LB28a). Those follow from the previous class in any state the
// library left, but the caller holds the state, and Load checks each
// field, not how they agree; any other state takes the rules in order.
typedef struct LinePair
{
    uint64_t join;
    uint64_t hold;
    uint64_t more;
    uint8_t numbers;
} LinePair;

enum : uint64_t
{
    ALL_CLASSES = BIT(muni_lbHh + 1) - 1,
    // What every row joins: LB6 to LB15d before any class (the rows are
    // no SP, hyphen or space), LB21 and LB22.
    PAIR_JOINS = Hard | BIT(muni_lbSp) | BIT(muni_lbZw) | Marks | BIT(muni_lbWj) | BIT(muni_lbGl) |
                 BIT(muni_lbCl) | BIT(muni_lbCp) | BIT(muni_lbEx) | BIT(muni_lbSy) |
                 BIT(muni_lbIs) | BIT(muni_lbBa) | Hyphens | BIT(muni_lbNs) | BIT(muni_lbIn),
    PAIR_MORE = BIT(muni_lbQu) | BIT(muni_lbEm),
    AKSARAS = BIT(muni_lbAk) | BIT(muni_lbAs) | BIT(muni_lbVf) | BIT(muni_lbVi),
};

// The number states of LinePair.numbers.
enum
{
    NUMBER_NONE = 1 << NumberNone,
    NUMBER_DIGITS = 1 << NumberDigits,
    NUMBER_CLOSED = 1 << NumberClosed,
    // A row whose answers no number state changes: LB25 comes after
    // them, or reads only columns the row sends to the rules.
    NUMBER_ANY = NUMBER_NONE | NUMBER_DIGITS | NUMBER_CLOSED,
};

#define PAIR_SLOW {0, 0, ALL_CLASSES, 0}

static const LinePair s_linePairs[muni_lbHh + 1] = {
    [muni_lbXx] = PAIR_SLOW,
    [muni_lbBk] = PAIR_SLOW,
    [muni_lbCr] = PAIR_SLOW,
    [muni_lbLf] = PAIR_SLOW,
    [muni_lbCm] = PAIR_SLOW,
    [muni_lbNl] = PAIR_SLOW,
    [muni_lbSg] = PAIR_SLOW,
    // LB11, LB12: everything joins.
    [muni_lbWj] = {ALL_CLASSES, 0, 0, NUMBER_ANY},
    [muni_lbZw] = PAIR_SLOW,
    [muni_lbGl] = {ALL_CLASSES, 0, 0, NUMBER_ANY},
    [muni_lbSp] = PAIR_SLOW,
    [muni_lbZwj] = PAIR_SLOW,
    [muni_lbB2] = {PAIR_JOINS | BIT(muni_lbB2), 0, PAIR_MORE, NUMBER_NONE}, // LB17
    [muni_lbBa] = {PAIR_JOINS, 0, PAIR_MORE, NUMBER_NONE},
    // LB21: everything joins but CB (LB20).
    [muni_lbBb] = {ALL_CLASSES & ~BIT(muni_lbCb), 0, 0, NUMBER_ANY},
    [muni_lbHy] = PAIR_SLOW,
    // LB20: only what LB6 to LB15d join joins.
    [muni_lbCb] = {PAIR_JOINS & ~(BIT(muni_lbBa) | Hyphens | BIT(muni_lbNs) | BIT(muni_lbIn)), 0,
                   BIT(muni_lbQu), NUMBER_ANY},
    [muni_lbCl] = {PAIR_JOINS, 0, PAIR_MORE | Affixes, NUMBER_NONE | NUMBER_CLOSED},
    [muni_lbCp] = {PAIR_JOINS, 0, PAIR_MORE | Affixes | Letters | BIT(muni_lbNu), NUMBER_ANY},
    [muni_lbEx] = {PAIR_JOINS, 0, PAIR_MORE, NUMBER_NONE},
    [muni_lbIn] = {PAIR_JOINS, 0, PAIR_MORE, NUMBER_NONE},
    [muni_lbNs] = {PAIR_JOINS, 0, PAIR_MORE, NUMBER_NONE},
    // LB14: everything joins.
    [muni_lbOp] = {ALL_CLASSES, 0, 0, NUMBER_ANY},
    [muni_lbQu] = PAIR_SLOW,
    // LB29, LB25.
    [muni_lbIs] = {PAIR_JOINS | Letters | BIT(muni_lbNu), 0, PAIR_MORE | Affixes, NUMBER_ANY},
    // LB23, LB25.
    [muni_lbNu] = {PAIR_JOINS | Letters | Affixes | BIT(muni_lbNu), 0, PAIR_MORE | BIT(muni_lbOp),
                   NUMBER_DIGITS},
    // LB24, LB25.
    [muni_lbPo] = {PAIR_JOINS | Letters | BIT(muni_lbNu), BIT(muni_lbOp), PAIR_MORE, NUMBER_NONE},
    // LB23a, LB24, LB25, LB27.
    [muni_lbPr] = {PAIR_JOINS | Letters | BIT(muni_lbNu) | Ideographs | Jamo, BIT(muni_lbOp),
                   BIT(muni_lbQu), NUMBER_NONE},
    // LB21b, LB25.
    [muni_lbSy] = {PAIR_JOINS | BIT(muni_lbHl), 0, PAIR_MORE | Affixes | BIT(muni_lbNu),
                   NUMBER_ANY},
    [muni_lbAi] = PAIR_SLOW,
    // LB23, LB24, LB28.
    [muni_lbAl] = {PAIR_JOINS | Letters | Affixes | BIT(muni_lbNu), 0,
                   PAIR_MORE | BIT(muni_lbOp) | AKSARAS, NUMBER_ANY},
    [muni_lbCj] = PAIR_SLOW,
    // LB23a, LB30b.
    [muni_lbEb] = {PAIR_JOINS | BIT(muni_lbPo) | BIT(muni_lbEm), 0, BIT(muni_lbQu), NUMBER_NONE},
    [muni_lbEm] = {PAIR_JOINS | BIT(muni_lbPo), 0, PAIR_MORE, NUMBER_NONE},
    // LB26, LB27.
    [muni_lbH2] = {PAIR_JOINS | BIT(muni_lbPo) | BIT(muni_lbJv) | BIT(muni_lbJt), 0, PAIR_MORE,
                   NUMBER_NONE},
    [muni_lbH3] = {PAIR_JOINS | BIT(muni_lbPo) | BIT(muni_lbJt), 0, PAIR_MORE, NUMBER_NONE},
    // LB23, LB24, LB28.
    [muni_lbHl] = {PAIR_JOINS | Letters | Affixes | BIT(muni_lbNu), 0, PAIR_MORE | BIT(muni_lbOp),
                   NUMBER_ANY},
    // LB23a.
    [muni_lbId] = {PAIR_JOINS | BIT(muni_lbPo), 0, PAIR_MORE, NUMBER_NONE},
    // LB26, LB27.
    [muni_lbJl] = {PAIR_JOINS | BIT(muni_lbPo) | BIT(muni_lbJl) | BIT(muni_lbJv) | BIT(muni_lbH2) |
                       BIT(muni_lbH3),
                   0, PAIR_MORE, NUMBER_NONE},
    [muni_lbJv] = {PAIR_JOINS | BIT(muni_lbPo) | BIT(muni_lbJv) | BIT(muni_lbJt), 0, PAIR_MORE,
                   NUMBER_NONE},
    [muni_lbJt] = {PAIR_JOINS | BIT(muni_lbPo) | BIT(muni_lbJt), 0, PAIR_MORE, NUMBER_NONE},
    [muni_lbRi] = PAIR_SLOW,
    [muni_lbSa] = PAIR_SLOW,
    [muni_lbAk] = PAIR_SLOW,
    [muni_lbAp] = PAIR_SLOW,
    [muni_lbAs] = PAIR_SLOW,
    [muni_lbVf] = {PAIR_JOINS, 0, PAIR_MORE, NUMBER_NONE},
    [muni_lbVi] = PAIR_SLOW,
    [muni_lbHh] = PAIR_SLOW,
};

#undef PAIR_SLOW

// The rules of UAX #14, with the breaks of the strictness level when
// tailored. line.c passes false and line_tailored.c true, each a constant,
// so the default rules test no setting. The default rules answer from
// s_linePairs when they can.
static inline muniDecision muniLineDecide(const muniSegmenter* segmenter, uint8_t value,
                                          uint32_t codePoint, bool tailored)
{
    const muniLineRules* state = &segmenter->rules.line;
    if (!tailored && state->actual == state->previous && state->lead == state->previous &&
        muniComplexBreakAt(segmenter) != muni_complexBreak)
    {
        // Load keeps previous within the classes and number within its
        // states.
        const LinePair* pair = &s_linePairs[state->previous];
        if (!In(value, pair->more) && (pair->numbers >> state->number & 1) != 0 &&
            state->previousCodePoint != DOTTED_CIRCLE)
        {
            muniDecision decision = In(value, pair->join) ? muni_decideJoin
                                    : In(value, pair->hold)
                                        ? (muniDecision)(muni_decideHold + HoldPrefix)
                                        : muni_decideBreak;
            MUNI_ASSERT(decision == DecideAll(segmenter, value, codePoint, tailored));
            return decision;
        }
    }
    return DecideAll(segmenter, value, codePoint, tailored);
}

// While a hold is open: marks fold into the held code point (LB9), and
// the next code point settles the rule that held.
static inline muniDecision Resolve(const muniSegmenter* segmenter, uint8_t value,
                                   uint32_t codePoint)
{
    bool end = value == muni_segmentEnd;
    if (!end && In(value, Marks))
    {
        return muni_decideContinue;
    }
    switch (segmenter->holdKind)
    {
    case HoldFinalQuote:
        return end || In(value, QuoteClosers) ? muni_decideJoin : muni_decideBreak;
    case HoldInfix:
        return value == muni_lbNu ? muni_decideBreak : muni_decideJoin;
    case HoldEastAsian:
        return end || !IsEastAsian(codePoint) ? muni_decideJoin : muni_decideBreak;
    case HoldPrefix:
        if (value == muni_lbIs && !segmenter->rules.line.sawInfix)
        {
            return muni_decideContinue;
        }
        return value == muni_lbNu ? muni_decideJoin : muni_decideBreak;
    default:
        return value == muni_lbVf ? muni_decideJoin : muni_decideBreak;
    }
}

static inline uint8_t NextNumber(uint8_t number, uint8_t value)
{
    if (value == muni_lbNu)
    {
        return NumberDigits;
    }
    if (number == NumberDigits && In(value, BIT(muni_lbSy) | BIT(muni_lbIs)))
    {
        return NumberDigits;
    }
    if (number == NumberDigits && In(value, BIT(muni_lbCl) | BIT(muni_lbCp)))
    {
        return NumberClosed;
    }
    return NumberNone;
}

static inline void Absorb(muniSegmenter* segmenter, uint8_t value, uint32_t codePoint)
{
    muniLineRules* state = &segmenter->rules.line;
    muniComplexTrack(segmenter, codePoint);
    bool folded = In(value, Marks) && segmenter->started && !In(state->previous, NoBase);
    state->actual = value;
    if (folded)
    {
        return; // LB9
    }
    if (In(value, Marks))
    {
        value = muni_lbAl; // LB10
        codePoint = LATIN_A;
    }
    state->number = NextNumber(state->number, value);
    if (value != muni_lbSp)
    {
        state->leadInitialQuote = value == muni_lbQu && Category(codePoint) == muni_gcPi &&
                                  In(state->previous, QuoteOpeners);
        state->lead = value;
    }
    if (segmenter->holding && segmenter->holdKind == HoldPrefix)
    {
        state->sawInfix = value == muni_lbIs;
    }
    state->oddRegional = value == muni_lbRi && !state->oddRegional;
    state->before = state->previous;
    state->beforeCodePoint = state->previousCodePoint;
    state->previous = value;
    state->previousCodePoint = codePoint;
}

// The window of muniLineWindow. After a hard break the state is that of
// the start of the text, but for the class before the break, which a
// rule reads only after a quotation mark, hyphen or virama (LB19a, LB20a,
// LB21a, LB28a). Two classes of Plain, or one and a space, are previous
// and before, the last class other than SP, a number started or not and
// an even count of regional indicators. A hold open before them ends at
// them, and whether one opens at the second (LB28a holds between two
// aksaras, and U+25CC, an AL, is one) depends on the two alone. Inside an SA run the breaker
// answers about the whole run, so a position between two SA code points fixes nothing.
static inline size_t muniLineWindowOf(const muniSegmenter* segmenter, uint32_t before,
                                      uint32_t last, uint32_t next, bool tailored)
{
    if (muniComplexInside(segmenter, last, next))
    {
        return 0;
    }
    uint8_t second = muniLineLookup(segmenter, last, tailored);
    if (In(second, Hard))
    {
        return 1;
    }
    uint8_t first = muniLineLookup(segmenter, before, tailored);
    if (In(first, Plain) && In(second, Plain | BIT(muni_lbSp)))
    {
        return 2;
    }
    return 0;
}

#endif // MAUL_UNICODE_SRC_LINE_RULES_H
