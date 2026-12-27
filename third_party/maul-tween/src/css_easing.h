// SPDX-License-Identifier: MIT AND BSD-2-Clause
// Copyright (c) 2026 Sirac Ozmen
// Copyright (C) 2008 Apple Inc. All rights reserved. (WebKit)
//
// Altered from WebKit's UnitBezier.h.
// Theirs: a cubic's coefficients from its two controls, its value and its
// slope (mtwnMakeCubic, mtwnEvaluateCubic, mtwnCubicSlope).
// Ours: everything else; the solver, in src/css_easing.c, is our own too.
// Their license is in LICENSES/BSD-2-Clause-webkit-unitbezier.txt.
//
// CSS Easing Level 2's curves, for
// src/easing.c and src/timeline_easing.c: cubic-bezier with its end tangents, steps with the
// before flag, and linear() with its canonicalization.

#ifndef MAUL_TWEEN_SRC_CSS_EASING_H
#define MAUL_TWEEN_SRC_CSS_EASING_H

#include "maul-tween/easing.h"

// The largest control y of a cubic bezier: its polynomial's coefficients,
// at most 21 times it, stay finite.
#define MTWN_LARGEST_BEZIER_Y 0x1.0p1000

// Whether control points are those mtwnMakeCubicBezierEasing takes: both x
// from 0 to 1, both y at most MTWN_LARGEST_BEZIER_Y in magnitude.
MTWN_NODISCARD bool mtwnValidCubicBezier(double x1, double y1, double x2, double y2);

// The polynomial a t^3 + b t^2 + c t of one coordinate, from its control
// values p1 and p2 between 0 and 1: the solver's arithmetic, which
// src/timeline_easing.c bounds the error of.
typedef struct mtwnCubic
{
    double a;
    double b;
    double c;
} mtwnCubic;

static inline mtwnCubic mtwnMakeCubic(double p1, double p2)
{
    mtwnCubic cubic;
    cubic.c = 3.0 * p1;
    cubic.b = 3.0 * (p2 - p1) - cubic.c;
    cubic.a = 1.0 - cubic.c - cubic.b;
    return cubic;
}

static inline double mtwnEvaluateCubic(const mtwnCubic* cubic, double t)
{
    return ((cubic->a * t + cubic->b) * t + cubic->c) * t;
}

static inline double mtwnCubicSlope(const mtwnCubic* cubic, double t)
{
    return (3.0 * cubic->a * t + 2.0 * cubic->b) * t + cubic->c;
}

// The CSS curves take any progress x but NaN: an infinite one is where a
// mode's 2p overflowed. Each is finite, a value past the doubles given as
// the largest double of its sign.

// cubic-bezier(control[0], control[1], control[2], control[3]) for control
// points it takes, a flat end tangent still its end at an infinite x.
double mtwnSampleCubicBezier(const double control[4], double x);

// Whether steps(count, position) is one mtwnMakeStepsEasing makes.
MTWN_NODISCARD bool mtwnValidSteps(uint32_t count, mtwnStepPosition position);

// steps(count, position).
double mtwnSampleSteps(uint32_t count, mtwnStepPosition position, double x, bool before);

// linear() through at least 2 points: CSS's value through canonical
// points, and for any finite points, sorted or not, a finite value.
double mtwnSampleLinearPoints(const mtwnLinearPoint* points, uint32_t count, double x);

// Whether count points are canonical, as mtwnMakeLinearPointsEasing leaves
// them: inputs and outputs finite, inputs in order.
MTWN_NODISCARD bool mtwnCanonicalLinearPoints(const mtwnLinearPoint* points, uint32_t count);

// Copies a linear() easing's points to `to`, which holds them, and points
// the easing at the copy.
void mtwnCopyLinearPoints(mtwnEasing* easing, mtwnLinearPoint* to);

// Validates count points (at least 2, finite outputs, inputs finite or
// NaN) and canonicalizes them in place as CSS does: true, or false with
// the points untouched.
MTWN_NODISCARD bool mtwnCanonicalizeLinearPoints(mtwnLinearPoint* points, uint32_t count);

#endif // MAUL_TWEEN_SRC_CSS_EASING_H
