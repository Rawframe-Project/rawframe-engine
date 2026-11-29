// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Rules L1 and L2 of UAX #9: the levels of one line and its visual order.
// L2 reverses, from the highest level down to the lowest odd one, every
// maximal stretch at or above that level; over runs, a line of n runs
// and levels up to 126 costs at most 126 n steps and no memory.

#include "bidi_line.h"

#include "bidi_core.h"
#include "invariant.h"
#include "overlap.h"

#include "maul-unicode/bidi.h"

#include <string.h>

// The highest level rules I1 and I2 leave, and so rule L1: the depth
// limit 125 raised by one, or the even 124 raised by two.
#define MAX_LINE_LEVEL (MUNI_BIDI_MAX_DEPTH + 1)

MUNI_NODISCARD static bool LevelsInRange(const uint8_t* levels, size_t count)
{
    // No early return, so the compiler can read many levels at a time.
    uint8_t highest = 0;
    for (size_t k = 0; k < count; k++)
    {
        highest = levels[k] > highest ? levels[k] : highest;
    }
    return highest <= MAX_LINE_LEVEL;
}

// Whether every level is level.
MUNI_NODISCARD static bool Uniform(const uint8_t* levels, size_t count, uint8_t level)
{
    uint8_t differs = 0;
    for (size_t k = 0; k < count; k++)
    {
        differs |= (uint8_t)(levels[k] ^ level);
    }
    return differs == 0;
}

// The runs being collected; count goes on past capacity.
typedef struct Runs
{
    muniBidiRun* runs;
    size_t capacity;
    size_t count;
    size_t end;    // where the last run ends
    uint8_t level; // the last run's level
} Runs;

static void Add(Runs* runs, size_t start, size_t end, uint8_t level)
{
    MUNI_ASSERT(start < end);
    if (runs->count > 0 && runs->level == level && runs->end == start)
    {
        if (runs->count <= runs->capacity)
        {
            runs->runs[runs->count - 1].length += end - start;
        }
    }
    else
    {
        if (runs->count < runs->capacity)
        {
            runs->runs[runs->count] = (muniBidiRun){start, end - start, level};
        }
        runs->count += 1;
        runs->level = level;
    }
    runs->end = end;
}

// Bytes with their own levels, a stretch of one level at a time.
static void AddOwn(Runs* runs, const uint8_t* levels, size_t start, size_t end)
{
    size_t from = start;
    for (size_t index = start + 1; index <= end; index++)
    {
        if (index == end || levels[index] != levels[from])
        {
            Add(runs, from, index, levels[from]);
            from = index;
        }
    }
}

// What rule L1 resets before a separator or at the end of the line:
// whitespace and isolate formatting characters, and the characters rule
// X9 removed, which have no level of their own.
MUNI_NODISCARD static bool IsTrailing(uint8_t type)
{
    switch (type)
    {
    case muni_bcWs:
    case muni_bcFsi:
    case muni_bcLri:
    case muni_bcRli:
    case muni_bcPdi:
    case muni_bcBn:
    case muni_bcLre:
    case muni_bcRle:
    case muni_bcLro:
    case muni_bcRlo:
    case muni_bcPdf:
        return true;
    default:
        return false;
    }
}

// The class of the code point at index as far as rule L1 tells them
// apart, and its size: ASCII from '!' to '~' is never a separator,
// whitespace, an isolate or BN, so it reads as L without the table.
static uint8_t LineClass(const uint8_t* text, size_t length, size_t index, size_t* sizeOut)
{
    uint8_t byte = text[index];
    if ((unsigned)(byte - 0x21) < 0x5E)
    {
        MUNI_ASSERT(muniLookupBidiClass(byte) != muni_bcS &&
                    muniLookupBidiClass(byte) != muni_bcB &&
                    !IsTrailing(muniLookupBidiClass(byte)));
        *sizeOut = 1;
        return muni_bcL;
    }
    return muniLookupBidiClass(muniBidiCodePoint(text, length, index, sizeOut));
}

// L1: the runs of the line in logical order. Every stretch it adds holds
// at least one code point: each step reads one, and muniStepUtf8 reports
// at least one byte even for an ill-formed sequence.
static void CollectRuns(Runs* runs, const uint8_t* text, const uint8_t* levels, size_t length,
                        uint8_t paragraphLevel)
{
    size_t pending = 0;         // where the bytes that keep their levels, not yet added, start
    size_t trailing = SIZE_MAX; // where a stretch of IsTrailing code points starts
    size_t index = 0;
    while (index < length)
    {
        size_t size;
        uint8_t type = LineClass(text, length, index, &size);
        if (type == muni_bcS || type == muni_bcB)
        {
            size_t reset = trailing != SIZE_MAX ? trailing : index;
            if (reset > pending)
            {
                AddOwn(runs, levels, pending, reset);
            }
            Add(runs, reset, index + size, paragraphLevel);
            pending = index + size;
            trailing = SIZE_MAX;
        }
        else if (IsTrailing(type))
        {
            trailing = trailing != SIZE_MAX ? trailing : index;
        }
        else
        {
            trailing = SIZE_MAX; // the stretch before keeps its levels
        }
        index += size;
    }
    size_t reset = trailing != SIZE_MAX ? trailing : length;
    if (reset > pending)
    {
        AddOwn(runs, levels, pending, reset);
    }
    if (trailing != SIZE_MAX)
    {
        Add(runs, trailing, length, paragraphLevel);
    }
}

void muniBidiResetLineLevels(const uint8_t* line, uint8_t* levels, size_t length,
                             uint8_t paragraphLevel)
{
    size_t trailing = SIZE_MAX;
    size_t index = 0;
    while (index < length)
    {
        size_t size;
        uint8_t type = LineClass(line, length, index, &size);
        size_t start = trailing != SIZE_MAX ? trailing : index;
        if (type == muni_bcS || type == muni_bcB)
        {
            memset(levels + start, paragraphLevel, index + size - start);
            trailing = SIZE_MAX;
        }
        else
        {
            trailing = IsTrailing(type) ? start : SIZE_MAX;
        }
        index += size;
    }
    if (trailing != SIZE_MAX)
    {
        memset(levels + trailing, paragraphLevel, length - trailing);
    }
}

static void ReverseRuns(muniBidiRun* runs, size_t first, size_t end)
{
    while (first + 1 < end)
    {
        end -= 1;
        muniBidiRun swap = runs[first];
        runs[first] = runs[end];
        runs[end] = swap;
        first += 1;
    }
}

// L2 over runs.
static void OrderRuns(muniBidiRun* runs, size_t count)
{
    uint8_t highest = 0;
    uint8_t lowest = UINT8_MAX;
    for (size_t k = 0; k < count; k++)
    {
        highest = runs[k].level > highest ? runs[k].level : highest;
        lowest = runs[k].level < lowest ? runs[k].level : lowest;
    }
    for (unsigned level = highest; level >= (unsigned)(lowest | 1) && level > 0; level--)
    {
        size_t k = 0;
        while (k < count)
        {
            if (runs[k].level < level)
            {
                k += 1;
                continue;
            }
            size_t end = k;
            while (end < count && runs[end].level >= level)
            {
                end += 1;
            }
            ReverseRuns(runs, k, end);
            k = end;
        }
    }
}

muniResult muniReorderBidiLine(const char* line, const uint8_t* levels, size_t length,
                               uint8_t paragraphLevel, muniBidiRun* runsOut, size_t capacity,
                               size_t* countOut)
{
    if (((line == nullptr || levels == nullptr) && length != 0) ||
        (runsOut == nullptr && capacity != 0) || countOut == nullptr || paragraphLevel > 1 ||
        !LevelsInRange(levels, length))
    {
        return muni_errorInvalid;
    }
    // A line at the paragraph level throughout, as left-to-right text
    // with nothing that raises a level is, is one run: rule L1 only sets
    // levels to the paragraph's, so no code point needs reading.
    if (Uniform(levels, length, paragraphLevel))
    {
        *countOut = length != 0 ? 1 : 0;
        if (*countOut > capacity)
        {
            return muni_errorCapacity;
        }
        if (length != 0)
        {
            runsOut[0] = (muniBidiRun){0, length, paragraphLevel};
        }
        return muni_success;
    }
    // Every run holds at least one byte, so with a capacity of length
    // they fit; with less, they are counted first, so that runsOut which do
    // not fit leave the output as it was.
    if (capacity < length)
    {
        Runs counted = {nullptr, 0, 0, 0, 0};
        CollectRuns(&counted, (const uint8_t*)line, levels, length, paragraphLevel);
        if (counted.count > capacity)
        {
            *countOut = counted.count;
            return muni_errorCapacity;
        }
    }
    Runs collected = {runsOut, capacity, 0, 0, 0};
    CollectRuns(&collected, (const uint8_t*)line, levels, length, paragraphLevel);
    *countOut = collected.count;
    OrderRuns(runsOut, collected.count);
    return muni_success;
}

static void ReverseIndexes(size_t* map, size_t first, size_t end)
{
    while (first + 1 < end)
    {
        end -= 1;
        size_t swap = map[first];
        map[first] = map[end];
        map[end] = swap;
        first += 1;
    }
}

muniResult muniReorderBidiLevels(const uint8_t* levels, size_t count, size_t* visualToLogicalOut)
{
    if (((levels == nullptr || visualToLogicalOut == nullptr) && count != 0) ||
        !LevelsInRange(levels, count))
    {
        return muni_errorInvalid;
    }
    uint8_t highest = 0;
    uint8_t lowest = UINT8_MAX;
    for (size_t k = 0; k < count; k++)
    {
        visualToLogicalOut[k] = k;
        highest = levels[k] > highest ? levels[k] : highest;
        lowest = levels[k] < lowest ? levels[k] : lowest;
    }
    size_t* map = visualToLogicalOut;
    for (unsigned level = highest; level >= (unsigned)(lowest | 1) && level > 0; level--)
    {
        size_t k = 0;
        while (k < count)
        {
            if (levels[map[k]] < level)
            {
                k += 1;
                continue;
            }
            size_t end = k;
            while (end < count && levels[map[end]] >= level)
            {
                end += 1;
            }
            ReverseIndexes(map, k, end);
            k = end;
        }
    }
    return muni_success;
}

muniResult muniInvertBidiMap(const size_t* map, size_t count, size_t* inverseOut)
{
    if (((map == nullptr || inverseOut == nullptr) && count != 0) ||
        muniOverlaps(map, count, inverseOut, count, sizeof(size_t)))
    {
        return muni_errorInvalid;
    }
    // No index reaches SIZE_MAX, so it marks a slot no entry has set yet,
    // and an entry that finds its slot set repeats an earlier one.
    for (size_t k = 0; k < count; k++)
    {
        inverseOut[k] = SIZE_MAX;
    }
    for (size_t k = 0; k < count; k++)
    {
        if (map[k] >= count || inverseOut[map[k]] != SIZE_MAX)
        {
            // The marks are no answer: a refusal leaves a defined state.
            memset(inverseOut, 0, count * sizeof(size_t));
            return muni_errorInvalid;
        }
        inverseOut[map[k]] = k;
    }
    return muni_success;
}
