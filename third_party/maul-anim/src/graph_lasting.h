// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The events of a clip of which some last (graph_lasting.c): which of them
// a playhead stands in, and what a node lists as its playhead walks and
// jumps. A clip whose events are all of a moment takes graph_emit.h's way.

#ifndef MAUL_ANIM_SRC_GRAPH_LASTING_H
#define MAUL_ANIM_SRC_GRAPH_LASTING_H

#include "graph_emit.h"

#include "maul-anim/clip.h"

#include <stdbool.h>
#include <stdint.h>

// A node's playhead in the clip of a slot, the clip's loop as the node
// plays it; mirrored for a motion matching entry's reflection, over the
// node's own.
typedef struct maniGraphSpot
{
    const maniClip* clip;
    uint32_t slot;
    bool mirrored;
    double at;
} maniGraphSpot;

// Whether a clip has an event that lasts.
MANI_NODISCARD bool maniGraphLasting(const maniClip* clip);

// A jump from one spot to another, NULL for a node that lists no events:
// an end for each event left and a begin for each entered, with direction
// 0. One that lasts at both spots of one clip goes on.
void maniGraphLastingJump(maniGraphUpdate* u, uint32_t node, const maniGraphSpot* from,
                          const maniGraphSpot* to);

// A walk of the playhead from the spot, either way, without a wrap: the
// begins, moments and ends it passes in their order, and the spot moved.
void maniGraphLastingWalk(maniGraphUpdate* u, uint32_t node, maniGraphSpot* spot, double to);

// A walk from the spot to one end of a span, then turns - 1 whole times
// from the other end (back) to it, then from there to a time; just the
// walk to the time for 0 turns. Listed while the buffer lasts, counted
// beyond it (at most 2^32 turns).
void maniGraphLastingTurns(maniGraphUpdate* u, uint32_t node, maniGraphSpot* spot, double end,
                           double back, double turns, double to);

// Each event that lasts at the spot, as a begin with direction 0.
void maniGraphLastingNow(maniGraphUpdate* u, uint32_t node, const maniGraphSpot* spot);

#endif // MAUL_ANIM_SRC_GRAPH_LASTING_H
