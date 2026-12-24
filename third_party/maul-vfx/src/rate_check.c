// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The curves that shape an emitter's rates, checked.

#include "rate_check.h"

#include "refusal.h"

// Whether the curve in the emitter's field tag is valid: keys over [0, 1]
// that bake to values never below 0 and never past most once times rate.
static mvfxResult CheckRateCurve(const mvfxFieldPath* at, uint32_t tag, const mvfxCurve* shape,
                                 float rate, float most)
{
    mvfxFieldPath curveAt = mvfxFieldIn(at, tag, -1);
    mvfxResult curve = mvfxCheckCurve(&curveAt, shape, true);
    if (curve != mvfx_success)
    {
        return curve;
    }
    mvfxRateCurve baked;
    mvfxBakeRateCurve(shape, 1.0f, &baked);
    if (!mvfxIsCurveTableNonNegative(&baked.table))
    {
        return mvfxRefuseHere(&curveAt, mvfx_errorInvalid);
    }
    for (int32_t i = 0; i < MVFX_CURVE_SAMPLES; ++i)
    {
        if (!((double)baked.table.samples[i] * (double)rate <= (double)most))
        {
            return mvfxRefuseHere(&curveAt, mvfx_errorLimit);
        }
    }
    return mvfx_success;
}

mvfxResult mvfxCheckRateCurves(const mvfxFieldPath* at, const mvfxEmitterDef* def)
{
    if (def->rateCurve.keyCount > 0)
    {
        mvfxResult rate =
            def->duration > 0.0f
                ? CheckRateCurve(at, MVFX_TAG_EMITTER_DEF_RATE_CURVE, &def->rateCurve, def->rate,
                                 MVFX_MAX_SPAWN_RATE)
                : mvfxRefuseField(at, MVFX_TAG_EMITTER_DEF_RATE_CURVE, mvfx_errorInvalid);
        if (rate != mvfx_success)
        {
            return rate;
        }
    }
    // A stretch and its shape need each other.
    bool shaped = def->distanceCurve.keyCount > 0;
    if (shaped != (def->distancePeriod > 0.0f) || (!shaped && def->distancePeriod != 0.0f))
    {
        return mvfxRefuseField(at, MVFX_TAG_EMITTER_DEF_DISTANCE_PERIOD, mvfx_errorInvalid);
    }
    if (!shaped)
    {
        return mvfx_success;
    }
    mvfxResult period = mvfxRefuseField(
        at, MVFX_TAG_EMITTER_DEF_DISTANCE_PERIOD,
        mvfxBounded(def->distancePeriod, MVFX_MIN_DISTANCE_PERIOD, MVFX_MAX_EXTENT));
    return period != mvfx_success
               ? period
               : CheckRateCurve(at, MVFX_TAG_EMITTER_DEF_DISTANCE_CURVE, &def->distanceCurve,
                                def->ratePerDistance, MVFX_MAX_DISTANCE_RATE);
}
