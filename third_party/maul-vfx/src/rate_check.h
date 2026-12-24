// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The curves that shape an emitter's rates, checked.

#ifndef MAUL_VFX_SRC_RATE_CHECK_H
#define MAUL_VFX_SRC_RATE_CHECK_H

#include "effect.h"
#include "field_path.h"

// Whether an emitter's rate curve and distance curve, and the distance the
// latter's stretch has, are valid for its rates; naming the field it
// refuses below the emitter's path at. The key counts are not below 0.
mvfxResult mvfxCheckRateCurves(const mvfxFieldPath* at, const mvfxEmitterDef* def);

#endif
