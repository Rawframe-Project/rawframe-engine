// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// An emitter's births in tick order: its rate's and its bursts', loop by
// loop from its start delay, until its loops end or the instance stops.
//
// The rate's j-th birth (from 0) is at the first tick where the integral
// of the rate since the emitter began reaches j + 1, so a rate of 0
// spawns nothing. The integral runs on across loops (a loop adds its
// whole integral), so a fraction a loop owes carries into the next and a
// birth rounding across a loop's end keeps its tick. A burst's c-th firing
// of a loop is at its time plus c intervals, in ticks, before the loop's
// end. A distance birth is where the distance the instance travelled
// times the emitter's distance rate reaches the count of distance births
// so far plus 1, at the tick along the step's line where it does, while
// the emitter spawns at all. An instance's quality level and a parameter
// (mvfxEmitterDef.rateParameter) scale both rates: the parameter as a step
// starts holds over it, and where it changes what is owed by then is kept
// and the integral runs on from there, so the steps between two changes
// split no result.
// On one tick, bursts come first, by their index, then the rate, then
// distance; serials follow this order.

#ifndef MAUL_VFX_SRC_SPAWN_H
#define MAUL_VFX_SRC_SPAWN_H

#include "instance.h"

#include <stdbool.h>

// No tick: a source with no birth by the limit asked.
#define MVFX_NO_TICK INT64_MAX

// A working copy of an emitter's cursors, read in order and saved back.
typedef struct mvfxBirths
{
    const mvfxInstance* instance;
    int32_t emitter;
    mvfxRateCursor rate;
    mvfxBurstCursor bursts[MVFX_MAX_BURSTS];
    // The next of the step's distance births to be born.
    uint64_t distanceNext;
} mvfxBirths;

// Opens an emitter's births at its cursors.
void mvfxOpenBirths(const mvfxInstance* instance, int32_t emitter, mvfxBirths* births);

// The next births at one tick not past limit: their count (at least 1),
// with the tick in tickOut; 0 when there are none by limit.
int64_t mvfxNextBirths(mvfxBirths* births, int64_t limit, int64_t* tickOut);

// Writes the cursors back to the emitter.
void mvfxSaveBirths(mvfxInstance* instance, const mvfxBirths* births);

// Takes the scale of the emitter's rates for the step about to run, from
// its instance's quality level and the parameter it reads.
void mvfxScaleRate(mvfxInstance* instance, int32_t emitter);

// Plans the step's distance births from the step's travel alone and the
// carry below 1, so no count grows with the distance travelled: those
// past the emitter's capacity (a jump) are dropped at once, counted owed
// and dropped (saturating), and at most the capacity are left to be born.
void mvfxPlanDistance(mvfxInstance* instance, int32_t emitter);

// Ends the step's distance births: the carry moves on.
void mvfxEndDistance(mvfxInstance* instance, int32_t emitter);

// Whether the emitter may still spawn: it has not been stopped, its loops
// have not ended, and some source of it has births ahead.
MVFX_NODISCARD bool mvfxHasBirthsAhead(const mvfxInstance* instance, int32_t emitter);

// Where an emitter's current ribbon's pinned head is, in the world: its
// shape's origin at the step's end. False when it pins none, or may no
// longer spawn.
MVFX_NODISCARD bool mvfxRibbonHeadPlace(const mvfxInstance* instance, int32_t emitter,
                                        double out[3]);

// The ticks from from to to (a plan's or one of its steps') whose
// events give an emitter births, as its step takes them (from its delay,
// within its loops, up to the instance's stop): from *first to *last, none
// when *first is past *last.
void mvfxEventSpawnWindow(const mvfxInstance* instance, int32_t emitter, int64_t from, int64_t to,
                          int64_t* first, int64_t* last);

// The tick in the cursor's loop of the rate's next birth, at least 0, when
// the loops before it owed their whole integrals; MVFX_NO_TICK when the
// rate never reaches it; before the running maximum is taken.
int64_t mvfxRateBirthTick(const mvfxCompiledEmitter* emitter, const mvfxRateCursor* cursor);

#endif
