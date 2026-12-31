// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "rigid_colour.h"

#include "random.h"

// The salt of a run's priority (the letters "pair").
#define PAIR_SALT 0x70616972u

// Moves v[root] down the heap of v[0, end) to its place.
static void SiftKeys(uint64_t* v, int32_t root, int32_t end)
{
    for (int32_t child = 2 * root + 1; child < end; child = 2 * root + 1)
    {
        child += child + 1 < end && v[child + 1] > v[child] ? 1 : 0;
        if (v[root] >= v[child])
        {
            return;
        }
        uint64_t swap = v[root];
        v[root] = v[child];
        v[child] = swap;
        root = child;
    }
}

// Sorts n keys ascending by heapsort.
static void SortKeys(uint64_t* v, int32_t n)
{
    for (int32_t start = n / 2 - 1; start >= 0; --start)
    {
        SiftKeys(v, start, n);
    }
    for (int32_t end = n - 1; end > 0; --end)
    {
        uint64_t top = v[0];
        v[0] = v[end];
        v[end] = top;
        SiftKeys(v, 0, end);
    }
}

// The runs: each pair's contacts in a row of the pool; their count.
static int32_t FindRuns(mvfxEmitterState* state)
{
    const mvfxPairContact* pairs = state->rigidPairs;
    int32_t runs = 0;
    for (int32_t i = 0; i < state->rigidPairCount; ++i)
    {
        if (i == 0 || pairs[i].a != pairs[i - 1].a || pairs[i].b != pairs[i - 1].b)
        {
            state->rigidRunStart[runs++] = i;
        }
    }
    return runs;
}

// A run's round and colour, as if every run were looked at in each round: a
// run is decided once those before it at both its bodies are, in the round
// after the last of them, or without a colour in the round after a body of
// its has given all it has.
static void DecideRun(mvfxPairTurn* a, mvfxPairTurn* b, int32_t* colour)
{
    int32_t ready = (a->last > b->last ? a->last : b->last) + 1;
    int32_t full = (a->full < b->full ? a->full : b->full) + 1;
    uint32_t taken = a->taken | b->taken;
    int32_t round = full < ready ? full : ready;
    *colour = MVFX_PAIR_COLOURS;
    if (round <= MVFX_PAIR_ROUNDS && round == ready && taken != UINT32_MAX)
    {
        int32_t least = 0;
        while ((taken >> least & 1u) != 0u)
        {
            ++least;
        }
        *colour = least;
        a->taken |= 1u << least;
        b->taken |= 1u << least;
        a->full = a->taken == UINT32_MAX ? round : a->full;
        b->full = b->taken == UINT32_MAX ? round : b->full;
    }
    a->last = round > a->last ? round : a->last;
    b->last = round > b->last ? round : b->last;
}

void mvfxColourBodyPairs(mvfxEmitterState* state, int32_t count)
{
    int32_t runs = FindRuns(state);
    state->rigidRunCount = runs;
    state->rigidColouredCount = runs;
    if (runs == 0)
    {
        return;
    }
    state->rigidTurnCount = count;
    for (int32_t i = 0; i < count; ++i)
    {
        state->rigidPairTurns[i] = (mvfxPairTurn){.full = MVFX_PAIR_ROUNDS + 1};
    }
    // Priorities: the hash above, the lower index first on a tie.
    for (int32_t r = 0; r < runs; ++r)
    {
        const mvfxPairContact* c = &state->rigidPairs[state->rigidRunStart[r]];
        mvfxWords4 h = mvfxHashWords((mvfxWords4){(uint32_t)c->a, (uint32_t)c->b, PAIR_SALT, 0u});
        state->rigidRunKeys[r] = (uint64_t)h.x << 32u | (uint64_t)(0xFFFFFFFFu - (uint32_t)r);
    }
    SortKeys(state->rigidRunKeys, runs);
    // The colours' first places in the passes' order, by a counting sort.
    int32_t places[MVFX_PAIR_COLOURS + 2] = {0};
    for (int32_t k = runs - 1; k >= 0; --k)
    {
        int32_t r = (int32_t)(0xFFFFFFFFu - (uint32_t)state->rigidRunKeys[k]);
        const mvfxPairContact* c = &state->rigidPairs[state->rigidRunStart[r]];
        mvfxPairTurn* a = &state->rigidPairTurns[c->a];
        mvfxPairTurn* b = &state->rigidPairTurns[c->b];
        int32_t colour = 0;
        DecideRun(a, b, &colour);
        state->rigidRunColours[r] = colour;
        places[colour + 1] += 1;
        a->left += colour == MVFX_PAIR_COLOURS ? 1 : 0;
        b->left += colour == MVFX_PAIR_COLOURS ? 1 : 0;
    }
    for (int32_t k = 0; k <= MVFX_PAIR_COLOURS; ++k)
    {
        places[k + 1] += places[k];
    }
    state->rigidColouredCount = places[MVFX_PAIR_COLOURS];
    for (int32_t r = 0; r < runs; ++r)
    {
        state->rigidRunOrder[places[state->rigidRunColours[r]]++] = r;
    }
}
