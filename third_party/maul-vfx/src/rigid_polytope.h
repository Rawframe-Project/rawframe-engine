// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Rigid hulls' contacts as polytopes: with another polytope by their
// manifold, with a sphere collider by their vertices and nearest point,
// with a box collider clipped to the hull's neighbourhood.

#ifndef MAUL_VFX_SRC_RIGID_POLYTOPE_H
#define MAUL_VFX_SRC_RIGID_POLYTOPE_H

#include "collide.h"
#include "convex.h"
#include "rigid_shape.h"

// The share of a body's reach by which an inner point (a capsule's core's
// deepest point, a face's center, an edge's inner points) must lie deeper than the ends or corners
// it lies between to be met: on a flat surface they are as deep, and rounding would decide.
#define MVFX_DEEPEST_MARGIN 1e-4f

// The radius, in a hull's reaches, from which a sphere meets the hull by
// its vertices rather than its point nearest the center.
#define MVFX_NEAREST_RADIUS 1000.0f

// Adds a's points meeting b by the manifold of polytopes a (the body's at
// its pose) and b.
void mvfxPolytopeContacts(const mvfxBodyPose* body, const mvfxPolytope* a, const mvfxPolytope* b,
                          mvfxBodyContacts* list);

// Adds the contacts of a hull body kept out of a sphere collider: on a
// sphere of radius below MVFX_NEAREST_RADIUS reaches its point nearest the
// center, or for a center inside the hull its face nearest the center; on
// a larger one each of its vertices within the margin, at its signed
// distance along its way out from the center.
void mvfxHullSphereContacts(const mvfxBodyPose* b, const mvfxBodyShape* s,
                            const mvfxResolvedCollider* c, mvfxBodyContacts* list);

// Adds the contacts of a hull body kept out of a box collider, the box
// clipped to the hull's neighbourhood (mvfxClipBox, mvfxClipTurnedBox).
void mvfxHullBoxContacts(const mvfxBodyPose* b, const mvfxBodyShape* s,
                         const mvfxResolvedCollider* c, mvfxBodyContacts* list);

#endif
