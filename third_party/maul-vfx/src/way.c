// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The births a distance curve owes along an instance's way.

#include "way.h"

#include "curve_integral.h"

#include <math.h>

// The first birth comes at half of one, so a curve that owes a whole number
// a stretch has none due exactly where the curve falls to 0: which side of
// it such a birth takes would hang on how its rate and period round.
#define FIRST_CARRY 0.5

// Bases lie on this grid, so that ways to one place that differ by their
// sums' rounding alone go on from it with one base.
#define BASE_GRID 0x1p-30

// The births given from which a cursor starts anew at its stretch, long
// before a binary64 holds none of their fractions.
#define MOST_GIVEN 0x1p40

mvfxWayCursor mvfxStartWay(void)
{
    // No step has a scale below 0: the first starts the cursor.
    return (mvfxWayCursor){.scale = -1.0, .carry = FIRST_CARRY};
}

// The births owed by the share u of the curve's integral over the stretch
// n past the cursor's; never less for a larger u or n, and by a stretch's
// end the same as by the next one's start.
static double OwedBy(const mvfxCompiledEmitter* emitter, const mvfxWayCursor* cursor, double n,
                     double u)
{
    return cursor->scale * emitter->periodIntegral * (n + u) + cursor->base;
}

// The share of a stretch's integral the curve owes by a normalized age.
static double IntegralShare(const mvfxRateCurve* curve, double age)
{
    double whole = curve->integral.cumulative[MVFX_CURVE_SAMPLES - 1];
    double share = mvfxCurveIntegralAt(&curve->table, &curve->integral, age) / whole;
    return share < 1.0 ? share : 1.0;
}

void mvfxCountWay(const mvfxCompiledEmitter* emitter, mvfxWayCursor* cursor, double travel,
                  double distance, double scale)
{
    cursor->owed = 0.0;
    cursor->nextTravel = travel + distance;
    cursor->nextCarry = cursor->carry;
    if (!(emitter->periodIntegral > 0.0))
    {
        return;
    }
    const mvfxRateCurve* curve = emitter->distanceCurve;
    if (scale != cursor->scale || travel != cursor->travel || cursor->given >= MOST_GIVEN)
    {
        double from = travel / emitter->distancePeriod;
        cursor->stretch = floor(from);
        cursor->scale = scale;
        cursor->travel = travel;
        cursor->given = 0.0;
        cursor->base = 0.0;
        double before = OwedBy(emitter, cursor, 0.0, IntegralShare(curve, from - cursor->stretch));
        cursor->base = floor((cursor->carry - before) / BASE_GRID + 0.5) * BASE_GRID;
    }
    double to = cursor->nextTravel / emitter->distancePeriod;
    double n = floor(to);
    double owed = OwedBy(emitter, cursor, n - cursor->stretch, IntegralShare(curve, to - n));
    double births = floor(owed) - cursor->given;
    cursor->owed = births > 0.0 ? births : 0.0;
    double carry = owed - cursor->given - cursor->owed;
    cursor->nextCarry = carry > 0.0 ? carry : 0.0;
}

double mvfxWayShare(const mvfxCompiledEmitter* emitter, const mvfxWayCursor* cursor, double birth)
{
    const mvfxRateCurve* curve = emitter->distanceCurve;
    double count = cursor->given + birth;
    // The stretch it falls in: due at one's very end, that one.
    double reach = (count - cursor->base) / (cursor->scale * emitter->periodIntegral);
    double n = ceil(reach) - 1.0;
    n = n > 0.0 ? n : 0.0;
    // The first of the curve's samples by which it is owed, by the count
    // itself: a birth due where the curve falls to 0 comes there, and not
    // where it rises again because the quotient rounds up.
    double whole = curve->integral.cumulative[MVFX_CURVE_SAMPLES - 1];
    int32_t low = 0;
    int32_t high = MVFX_CURVE_SAMPLES - 1;
    while (high - low > 1)
    {
        int32_t middle = low + (high - low) / 2;
        bool owed = OwedBy(emitter, cursor, n, curve->integral.cumulative[middle] / whole) >= count;
        low = owed ? low : middle;
        high = owed ? middle : high;
    }
    double age = mvfxCurveIntegralWithin(&curve->table, &curve->integral, low, (reach - n) * whole);
    double place = (cursor->stretch + n + age) * emitter->distancePeriod;
    return (place - cursor->travel) / (cursor->nextTravel - cursor->travel);
}

void mvfxEndWay(mvfxWayCursor* cursor)
{
    cursor->given += cursor->owed;
    cursor->travel = cursor->nextTravel;
    cursor->carry = cursor->nextCarry;
    cursor->owed = 0.0;
}
