// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The sum behind a reservation of blocks, without a driver.

#include "block_plan.h"

#include "invariant.h"

static uint32_t Lesser(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

uint32_t mrhiBlocksOf(uint64_t bytes, uint64_t blockBytes)
{
    MRHI_ASSERT(blockBytes != 0);
    uint64_t blocks = bytes / blockBytes + (bytes % blockBytes != 0 ? 1 : 0);
    return blocks < UINT32_MAX ? (uint32_t)blocks : UINT32_MAX;
}

int64_t mrhiBlockRoom(uint64_t budget, uint64_t used, uint64_t blockBytes)
{
    MRHI_ASSERT(blockBytes != 0);
    if (budget == 0)
    {
        return INT64_MAX / 2;
    }
    // Neither quotient of two sizes in bytes nears the bound.
    const uint64_t most = INT64_MAX / 2;
    if (used <= budget)
    {
        uint64_t fits = (budget - used) / blockBytes;
        return (int64_t)(fits < most ? fits : most);
    }
    uint64_t over = used - budget;
    uint64_t past = over / blockBytes + (over % blockBytes != 0 ? 1 : 0);
    return -(int64_t)(past < most ? past : most);
}

// The empty blocks a kind has past those it keeps.
static uint32_t Loose(const mrhiBlockCount* count, const mrhiBlockStep* step)
{
    uint32_t stay = count->used > step->keep ? count->used : step->keep;
    uint32_t held = count->held - step->give + step->make;
    return held > stay ? held - stay : 0;
}

bool mrhiBlocksPast(const mrhiBlockCount counts[MRHI_BLOCK_KINDS], uint32_t table)
{
    return (uint64_t)counts[0].asked + counts[1].asked > table;
}

void mrhiPlanBlocks(const mrhiBlockCount counts[MRHI_BLOCK_KINDS], uint32_t table,
                    const int64_t room[MRHI_BLOCK_KINDS], bool apart,
                    mrhiBlockStep stepsOut[MRHI_BLOCK_KINDS])
{
    int64_t left[MRHI_BLOCK_KINDS] = {room[0], room[1]};
    // What was promised before comes first, as it fits the table.
    for (uint32_t i = 0; i < MRHI_BLOCK_KINDS; ++i)
    {
        const mrhiBlockCount* count = &counts[i];
        MRHI_ASSERT(count->used <= count->held && count->kept <= count->held);
        stepsOut[i] = (mrhiBlockStep){.keep = Lesser(count->asked, count->kept)};
        MRHI_ASSERT(stepsOut[i].keep <= table);
        table -= stepsOut[i].keep;
        if (count->asked < count->kept)
        {
            stepsOut[i].give = Loose(count, &stepsOut[i]);
            left[apart ? i : 0] += stepsOut[i].give;
        }
    }
    // Then what is there already.
    for (uint32_t i = 0; i < MRHI_BLOCK_KINDS; ++i)
    {
        uint32_t there = Lesser(counts[i].asked, counts[i].held - stepsOut[i].give);
        uint32_t more = Lesser(there - stepsOut[i].keep, table);
        stepsOut[i].keep += more;
        table -= more;
    }
    // Then what is missing.
    for (uint32_t i = 0; i < MRHI_BLOCK_KINDS; ++i)
    {
        int64_t* space = &left[apart ? i : 0];
        uint32_t missing = Lesser(counts[i].asked - stepsOut[i].keep, table);
        uint32_t make = *space <= 0 ? 0 : *space < missing ? (uint32_t)*space : missing;
        mrhiBlockStep* other = &stepsOut[1 - i];
        if (make < missing && !apart && *space >= 0 && Loose(&counts[1 - i], other) > 0)
        {
            ++other->give;
            ++*space;
            ++make;
        }
        *space -= make;
        table -= make;
        stepsOut[i].make = make;
        stepsOut[i].keep += make;
    }
}
