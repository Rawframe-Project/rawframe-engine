// SPDX-License-Identifier: MIT AND Unicode-3.0 AND ICU
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2016 and later: Unicode, Inc. and others (ICU)
// Copyright (c) 1999-2016 International Business Machines Corporation and
// others. All Rights Reserved. (ICU)
//
// Script runs. A run keeps the set of scripts every code point in it can
// belong to, as a 256-bit mask over Script indexes: a code point with a
// real Script narrows it to its Script or its Script_Extensions, and a
// run ends where that would leave no script. Common and Inherited code
// points leave the set alone. Opening brackets remember the run's script
// on a stack of 32 (the oldest entry drops when it is full, as in ICU);
// a closing bracket that matches one counts as a code point of that
// script, so "(" and ")" around foreign text land in the same script.
//
// Theirs (ICU4C, usc_impl.cpp): the bracket stack's depth of 32, dropping
// its oldest entry, and giving the brackets opened before a run has a
// script the run's script. Ours: the code, and the sets of scripts. Their
// licenses are in LICENSES/Unicode-3.0.txt and LICENSES/ICU.txt.

#include "invariant.h"
#include "script_state.h"
#include "tables.h"

#include "maul-unicode/script.h"

#include <string.h>

// The public iterator's size follows the state: it holds the state on
// every target, and on 64-bit targets, where the state is largest, it
// has no whole uint64_t to spare. A change to the state that breaks
// either resizes the public iterator.
static_assert(sizeof(ScriptState) <= sizeof(muniScriptIterator),
              "the public iterator must hold the state");
static_assert(alignof(ScriptState) <= alignof(muniScriptIterator),
              "the public iterator must be aligned for the state");
static_assert(sizeof(void*) < 8 ||
                  sizeof(muniScriptIterator) - sizeof(ScriptState) < sizeof(uint64_t),
              "the public iterator must be no larger than the state needs");

MUNI_NODISCARD static bool IsNeutral(uint8_t script)
{
    uint32_t tag = muniScriptTags[script];
    return tag == MUNI_SCRIPT_COMMON || tag == MUNI_SCRIPT_INHERITED;
}

static void Add(Scripts* scripts, uint8_t script)
{
    scripts->bits[script >> 6] |= (uint64_t)1 << (script & 63);
}

MUNI_NODISCARD static bool Has(const Scripts* scripts, uint8_t script)
{
    return (scripts->bits[script >> 6] >> (script & 63) & 1) != 0;
}

// The scripts of a Script_Extensions set.
static void SetOf(uint8_t set, Scripts* scriptsOut)
{
    memset(scriptsOut, 0, sizeof(*scriptsOut));
    for (size_t k = muniScriptSetStarts[set - 1]; k < muniScriptSetStarts[set]; k++)
    {
        Add(scriptsOut, muniScriptSetMembers[k]);
    }
}

// The run's script: its first code point's Script when the set still
// holds it, else the lowest Script index in the set.
static uint8_t Best(const ScriptState* state)
{
    if (state->firstScript != NO_SCRIPT && Has(&state->candidates, state->firstScript))
    {
        return state->firstScript;
    }
    for (uint8_t word = 0; word < 4; word++)
    {
        uint64_t bits = state->candidates.bits[word];
        if (bits != 0)
        {
            uint8_t bit = 0;
            while ((bits & 1) == 0)
            {
                bits >>= 1;
                bit += 1;
            }
            return (uint8_t)(word * 64 + bit);
        }
    }
    MUNI_ASSERT(false);
    return NO_SCRIPT;
}

// Folds the canonical equivalents U+2329 and U+232A onto U+3008 and U+3009.
static uint32_t Fold(uint32_t codePoint)
{
    return codePoint == 0x2329 ? 0x3008 : codePoint == 0x232A ? 0x3009 : codePoint;
}

static void Push(ScriptState* state, uint32_t closer, uint8_t script)
{
    if (state->bracketCount == BRACKET_DEPTH)
    {
        memmove(state->brackets, state->brackets + 1, (BRACKET_DEPTH - 1) * sizeof(uint32_t));
        state->bracketCount -= 1;
    }
    state->brackets[state->bracketCount++] = closer << 8 | script;
}

// The script of the opening bracket closer closes, popping the stack down
// to it, or NO_SCRIPT when none matches.
static uint8_t Match(ScriptState* state, uint32_t closer)
{
    for (uint8_t k = state->bracketCount; k > 0; k--)
    {
        if (state->brackets[k - 1] >> 8 == closer)
        {
            state->bracketCount = (uint8_t)(k - 1);
            return (uint8_t)(state->brackets[k - 1] & 0xFF);
        }
    }
    return NO_SCRIPT;
}

// Gives the brackets opened before the run had a script the run's script.
static void SettlePending(ScriptState* state)
{
    uint8_t script = Best(state);
    for (uint8_t k = state->bracketCount; k > 0 && (state->brackets[k - 1] & 0xFF) == NO_SCRIPT;
         k--)
    {
        state->brackets[k - 1] = (state->brackets[k - 1] & ~0xFFu) | script;
    }
}

// Brackets among neutral code points: an opening one is pushed, and a
// closing one that matches takes its script. Returns whether the code
// point now has a script.
MUNI_NODISCARD static bool Bracket(ScriptState* state, uint32_t codePoint, uint8_t* scriptOut,
                                   Scripts* scriptsOut)
{
    uint8_t type = muniLookupBidiBracket(codePoint);
    if (type == muni_bracketOpen)
    {
        Push(state, Fold(muniGetMirroringGlyph(codePoint)),
             state->determined ? Best(state) : NO_SCRIPT);
    }
    else if (type == muni_bracketClose)
    {
        uint8_t script = Match(state, Fold(codePoint));
        if (script != NO_SCRIPT)
        {
            *scriptOut = script;
            memset(scriptsOut, 0, sizeof(*scriptsOut));
            Add(scriptsOut, script);
            return true;
        }
    }
    return false;
}

// A determined run's candidates are never empty: they start as the
// scripts of one code point, of which there is at least one (its Script,
// or a Script_Extensions set, which munigen refuses to make empty), and
// Step replaces them only by a nonempty intersection. Best relies on it.
static void StartRun(ScriptState* state, uint8_t script, const Scripts* scripts)
{
    state->candidates = *scripts;
    state->firstScript = IsNeutral(script) ? NO_SCRIPT : script;
    state->determined = true;
    SettlePending(state);
}

// Ends the run when its candidates do not hold script and scripts are the
// next run's; otherwise narrows them to what both share. Returns whether
// the run ended, with it.
MUNI_NODISCARD static bool Narrow(ScriptState* state, uint8_t script, const Scripts* scripts,
                                  muniScriptRun* runOut)
{
    Scripts shared;
    bool any = false;
    for (int word = 0; word < 4; word++)
    {
        shared.bits[word] = state->candidates.bits[word] & scripts->bits[word];
        any = any || shared.bits[word] != 0;
    }
    if (any)
    {
        state->candidates = shared;
        if (state->firstScript == NO_SCRIPT && !IsNeutral(script) && Has(&shared, script))
        {
            state->firstScript = script;
        }
        return false;
    }
    *runOut = (muniScriptRun){state->cursor.offset, muniScriptTags[Best(state)]};
    StartRun(state, script, scripts);
    return true;
}

// Reads code points until a run ends; true with the run when one does.
// ASCII other than the letters is Common with no extensions, and the
// letters have no extensions either, so ASCII needs one lookup at most.
// A code point without extensions has one script, which the run's
// candidates hold or not, so it needs no set but when a run starts.
MUNI_NODISCARD static bool Step(ScriptState* state, uint32_t codePoint, muniScriptRun* runOut)
{
    bool letter = (unsigned)((codePoint | 0x20) - 'a') < 26;
    uint8_t script = 0;
    uint8_t set = 0;
    bool neutral = true;
    uint8_t block = codePoint - 0x800u < 0xF800u ? muniScriptBlocks[codePoint >> 6] : 0;
    if (block != 0)
    {
        // A whole block of one script, without extensions, as ideographs
        // and Hangul syllables are: no table lookup.
        script = (uint8_t)(block - 1);
        neutral = false;
        MUNI_ASSERT(script == muniLookupScript(codePoint) &&
                    muniLookupScriptExtensions(codePoint) == 0 && !IsNeutral(script));
    }
    else if (codePoint >= 0x80 || letter)
    {
        script = muniLookupScript(codePoint);
        set = codePoint < 0x80 ? 0 : muniLookupScriptExtensions(codePoint);
        neutral = set == 0 && IsNeutral(script);
    }
    MUNI_ASSERT(codePoint >= 0x80 || (muniLookupScriptExtensions(codePoint) == 0 &&
                                      IsNeutral(muniLookupScript(codePoint)) == !letter));
    Scripts scripts;
    if (neutral)
    {
        if (!Bracket(state, codePoint, &script, &scripts))
        {
            return false;
        }
    }
    else if (set == 0)
    {
        if (state->determined && Has(&state->candidates, script))
        {
            memset(&state->candidates, 0, sizeof(state->candidates));
            Add(&state->candidates, script);
            state->firstScript = state->firstScript == NO_SCRIPT ? script : state->firstScript;
            return false;
        }
        memset(&scripts, 0, sizeof(scripts));
        Add(&scripts, script);
    }
    else
    {
        SetOf(set, &scripts);
    }
    if (!state->determined)
    {
        StartRun(state, script, &scripts);
        return false;
    }
    return Narrow(state, script, &scripts, runOut);
}

static muniResult Next(ScriptState* state, muniScriptRun* runOut)
{
    for (;;)
    {
        uint32_t codePoint;
        size_t size;
        muniResult status = muniCursorPeek(&state->cursor, &codePoint, &size);
        if (status == muni_needMoreText)
        {
            return status;
        }
        if (status == muni_done)
        {
            if (!state->started || state->finished)
            {
                return muni_done;
            }
            state->finished = true;
            muniScript script =
                state->determined ? muniScriptTags[Best(state)] : MUNI_SCRIPT_COMMON;
            *runOut = (muniScriptRun){state->cursor.offset, script};
            return muni_success;
        }
        bool ended = Step(state, codePoint, runOut);
        state->started = true;
        muniCursorAdvance(&state->cursor, size);
        if (ended)
        {
            return muni_success;
        }
    }
}

// What an init call writes in the cursor's cookie, in bytes that were its
// padding, so that an iterator no init call set up is refused instead of
// read. Its top bit is set, so a small count or an ASCII byte pattern is
// no cookie; the checks after it keep any other bit pattern safe too.
#define COOKIE 0xB3D0u

// Whether a script index names one of muniScriptTags, or is NO_SCRIPT
// where that is allowed.
MUNI_NODISCARD static bool IsScript(uint8_t script, bool none)
{
    return script < muniScriptTagCount || (none && script == NO_SCRIPT);
}

// Copies the iterator's state out of caller memory when it is one an
// init call set up and every flag, count and script in it is in range,
// so that no bit pattern makes a call read outside the state, the text
// it names or the script tables; false otherwise. An iterator with the
// cookie whose fields were changed by hand is outside the contract, and
// how its fields agree with each other is not checked again.
MUNI_NODISCARD static bool Load(const muniScriptIterator* iterator, ScriptState* stateOut)
{
    memcpy(stateOut, iterator, sizeof(*stateOut));
    const ScriptState* state = stateOut;
    if (state->cursor.cookie != COOKIE ||
        !muniIsFlagByte(iterator, offsetof(ScriptState, determined)) ||
        !muniIsFlagByte(iterator, offsetof(ScriptState, started)) ||
        !muniIsFlagByte(iterator, offsetof(ScriptState, waiting)) ||
        !muniIsFlagByte(iterator, offsetof(ScriptState, finished)) ||
        !muniCursorValid(&state->cursor, iterator, offsetof(ScriptState, cursor), state->waiting) ||
        state->bracketCount > BRACKET_DEPTH || !IsScript(state->firstScript, true))
    {
        return false;
    }
    for (uint8_t k = 0; k < state->bracketCount; k++)
    {
        if (!IsScript((uint8_t)(state->brackets[k] & 0xFF), true))
        {
            return false;
        }
    }
    // No candidate past the last script, and at least one in a determined
    // run, which Best relies on.
    bool any = false;
    for (unsigned word = 0; word < 4; word++)
    {
        uint64_t bits = state->candidates.bits[word];
        unsigned first = word * 64;
        if (first >= muniScriptTagCount)
        {
            if (bits != 0)
            {
                return false;
            }
        }
        else if (muniScriptTagCount - first < 64 && bits >> (muniScriptTagCount - first) != 0)
        {
            return false;
        }
        any = any || bits != 0;
    }
    return any || !state->determined;
}

static void Store(muniScriptIterator* iterator, const ScriptState* state)
{
    memcpy(iterator, state, sizeof(*state));
}

static void Start(ScriptState* state, const char* text, size_t length, bool moreFollows)
{
    memset(state, 0, sizeof(*state));
    state->firstScript = NO_SCRIPT;
    muniCursorInit(&state->cursor, text, length, moreFollows);
    state->cursor.cookie = COOKIE;
}

muniResult muniInitScriptIterator(muniScriptIterator* iterator, const char* text, size_t length,
                                  bool moreFollows)
{
    if (iterator == nullptr || (text == nullptr && length != 0))
    {
        return muni_errorInvalid;
    }
    ScriptState state;
    Start(&state, text, length, moreFollows);
    memset(iterator, 0, sizeof(*iterator));
    Store(iterator, &state);
    return muni_success;
}

muniResult muniScriptIterator_Feed(muniScriptIterator* iterator, const char* text, size_t length,
                                   bool moreFollows)
{
    if (iterator == nullptr || (text == nullptr && length != 0))
    {
        return muni_errorInvalid;
    }
    ScriptState state;
    if (!Load(iterator, &state))
    {
        return muni_errorInvalid;
    }
    if (!state.waiting)
    {
        return muni_errorState;
    }
    muniCursorFeed(&state.cursor, text, length, moreFollows);
    state.waiting = false;
    Store(iterator, &state);
    return muni_success;
}

muniResult muniScriptIterator_NextRun(muniScriptIterator* iterator, muniScriptRun* runOut)
{
    if (iterator == nullptr || runOut == nullptr)
    {
        return muni_errorInvalid;
    }
    ScriptState state;
    if (!Load(iterator, &state))
    {
        return muni_errorInvalid;
    }
    muniResult status = Next(&state, runOut);
    state.waiting = status == muni_needMoreText;
    Store(iterator, &state);
    return status;
}

muniResult muniFindScriptRuns(const char* text, size_t length, muniScriptRun* runsOut,
                              size_t capacity, size_t* countOut)
{
    if ((text == nullptr && length != 0) || (runsOut == nullptr && capacity != 0) ||
        countOut == nullptr)
    {
        return muni_errorInvalid;
    }
    ScriptState state;
    Start(&state, text, length, false);
    size_t count = 0;
    muniScriptRun run;
    while (Next(&state, &run) == muni_success)
    {
        if (count < capacity)
        {
            runsOut[count] = run;
        }
        count += 1;
    }
    *countOut = count;
    return count > capacity ? muni_errorCapacity : muni_success;
}
