// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A particle's flight over a span met with colliders, each bounce at the
// time of its touch: the velocity it has there turned by restitution and
// friction, then the rest of the span flown from the surface under the same
// acceleration and drag, up to MVFX_MAX_CONTACTS touches a span.

#ifndef MAUL_VFX_SRC_BOUNCE_H
#define MAUL_VFX_SRC_BOUNCE_H

#include "collide.h"
#include "drag.h"

// The most touches a particle's step is followed through.
#define MVFX_MAX_CONTACTS 4

// How a particle flew over a span before it met anything: its velocity at
// the start, the acceleration held over the span, its drag a second, the
// span's seconds, and how far the velocity modules moved it besides.
typedef struct mvfxFlight
{
    float velocity[3];
    float acceleration[3];
    double drag;
    double seconds;
    float moved[3];
} mvfxFlight;

// How an emitter's particles answer the surfaces they touch: the response
// of its def, the slide's drag of its friction (mvfxSlideDrag), and its rest
// speed in the particles' space.
typedef struct mvfxSurface
{
    const mvfxCollision* response;
    float slideDrag;
    float restSpeed;
    // The factors of one lying there over the whole of a span: those of
    // lyingDrag, its own and the slide's; below 0 for none worked out.
    double lyingDrag;
    mvfxDragFactors lying;
} mvfxSurface;

// The drag a second along a surface of a particle lying on it, whose
// friction it loses each 1/60 s; INFINITY for a friction of 1.
float mvfxSlideDrag(float friction);

// Works out a surface's factors for particles of a drag over a span, which
// they share while they lie there.
void mvfxShareLying(mvfxSurface* surface, double drag, double seconds);

// Meets a flight from start, which ends at place with velocity, with the
// colliders and the particle's own: place and velocity become what the
// contacts make them, and first the first contact's, its t a share of the
// span. One whose bounces would end within the span lies on the surface
// for the rest of it, and one slower than the rest speed after a contact stops
// there. Returns the contacts.
int32_t mvfxFollowFlight(const mvfxResolvedCollider* colliders, int32_t count,
                         const mvfxOwnColliders* own, const mvfxSurface* surface,
                         const mvfxFlight* flight, const float start[3], float place[3],
                         float velocity[3], mvfxContact* first);

// A run of particles over a span, an array for each axis: where each starts
// and how fast, where it would end meeting nothing, and where it does and
// how fast.
typedef struct mvfxRun
{
    int32_t count;
    const float* starts[3];
    const float* speeds[3];
    const float* ends[3];
    float* places[3];
    float* velocities[3];
} mvfxRun;

// Marks those of a run that lie on a plane over the whole span, and gives
// where they end, as mvfxFollowFlight does with the plane alone: particles
// under one acceleration and the drag the surface's lying was worked out
// for, moved by nothing else. The others' places are of no use.
void mvfxLieOnPlane(const mvfxResolvedCollider* plane, const mvfxSurface* surface,
                    const float acceleration[3], const mvfxRun* run, uint8_t* marks);

// Follows a way from start to place along the colliders and the particle's
// own: at each touch the rest of the way loses its part into the surface.
void mvfxSlideAlong(const mvfxResolvedCollider* colliders, int32_t count,
                    const mvfxOwnColliders* own, const float start[3], float place[3]);

#endif
