// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Forces: their checks, their compiled form, the form a step resolves
// them to in the space its particles are stored in, and the acceleration
// and wind drag they give a place.

#ifndef MAUL_VFX_SRC_FORCE_H
#define MAUL_VFX_SRC_FORCE_H

#include "direction.h"
#include "field_path.h"
#include "gas_lattice.h"
#include "random.h"
#include "value.h"

#include "maul-vfx/effect.h"
#include "maul-vfx/plan.h"

// Whether a force is valid for an effect of parameterCount parameters, its
// strength's curve over [0, 1] when its emitter has a duration:
// mvfx_errorLimit for a field past its named bound, mvfx_errorInvalid for
// anything else wrong. Names the field it refuses below at.
mvfxResult mvfxCheckForce(const mvfxFieldPath* at, const mvfxForce* force, int32_t parameterCount,
                          bool hasDuration);

// A valid force as compiled: its axes normalized.
mvfxForce mvfxCompileForce(const mvfxForce* force);

// How a force's space maps to the particles' space: a point p goes to
// turn(q, sigma (p - before)) + after, a vector v to turn(q, sigma v), an
// axis to turn(q, v) and a length L to sigma L.
typedef struct mvfxSpaceMap
{
    double before[3];
    double after[3];
    float rotation[4];
    float sigma;
} mvfxSpaceMap;

// Maps a point, and a vector scaled by sigma, by a map.
void mvfxMapPoint(const mvfxSpaceMap* map, const float p[3], float out[3]);
void mvfxMapVector(const mvfxSpaceMap* map, const float v[3], float sigma, float out[3]);

// Maps a binary64 point by a map, in binary64 until the end.
void mvfxMapPointDouble(const mvfxSpaceMap* map, const double p[3], float out[3]);

// A vector mapped back by a map's turn back and 1 / sigma.
void mvfxUnmapVector(const mvfxSpaceMap* map, const float v[3], float out[3]);

// A point mapped back by a map, in binary64: the map's inverse; inline,
// as output maps every record's place back.
static inline void mvfxUnmapPoint(const mvfxSpaceMap* map, const float x[3], double out[3])
{
    double d[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        d[k] = (double)x[k] - map->after[k];
    }
    const float* q = map->rotation;
    const float inverse[4] = {-q[0], -q[1], -q[2], q[3]};
    double turned[3];
    mvfxRotateDouble(inverse, d, turned);
    // A division by 1 is exact; skipped, as it is slow.
    bool unscaled = map->sigma == 1.0f;
    for (int32_t k = 0; k < 3; ++k)
    {
        out[k] = (unscaled ? turned[k] : turned[k] / (double)map->sigma) + map->before[k];
    }
}

struct mvfxGrid;

// A force resolved for a step, in the particles' space, its strength
// resolved (mvfxForceStrength).
typedef struct mvfxResolvedForce
{
    mvfxForceKind kind;
    mvfxFalloffKind falloff;
    float vector[3];
    float point[3];
    float strength;
    float softening;
    float killRadius;
    float pull;
    float center[3];
    float axis[3];
    float radius;
    float cosine;
    float exponent;
    // A box falloff's turn into the particles' space and half extents there.
    float turn[4];
    float halfExtents[3];
    // A field's mode and tightness, the map back to its space for sampling,
    // and the turbulence's noise and seed.
    mvfxFieldMode fieldMode;
    float tightness;
    mvfxSpaceMap map;
    // The compiled force it was resolved from (its noise, its box) and a
    // vector field's grid.
    const mvfxForce* source;
    const struct mvfxGrid* grid;
    // Whether a vector field's box is unturned (its rotation's vector part
    // zero), so its sampling skips the two turns, and whether the map is,
    // so the place's turn back is skipped for it too.
    bool unturned;
    bool mapUnturned;
    uint32_t seed;
    // A gas force's gas: its velocity's faces and its lattice; map is then
    // from the gas's box to the particles' space.
    const float* gasVelocity[3];
    mvfxGasLattice gasLattice;
} mvfxResolvedForce;

// The words a force's strength draws from: once per instance and force,
// from the instance's seed, the force's owner (an emitter's index, or a
// gas's with gas) and its index among the owner's forces.
mvfxWords4 mvfxForceDraw(uint32_t instanceSeed, int32_t owner, bool gas, int32_t index);

// A force's strength for a step: its compiled source at age (its owner's
// source age at the step's start) with the instance's parameters and its
// draw, held to MVFX_MAX_EXTENT in size (wind's to 0 and MVFX_MAX_DRAG); 0
// for none.
float mvfxForceStrength(const mvfxForce* force, const mvfxCompiledScalar* strength, float age,
                        const float (*parameters)[4], mvfxWords4 draw);

// Resolves a compiled force with its strength for the step, the map, the
// instance's seed and a vector field's grid; the force and the grid must
// outlive the resolved one.
mvfxResolvedForce mvfxResolveForce(const mvfxForce* force, float strength, const mvfxSpaceMap* map,
                                   uint32_t instanceSeed, const struct mvfxGrid* grid);

// Whether a force's kind is a wind's: a wind or a host wind, whose
// strength is a rate.
MVFX_NODISCARD static inline bool mvfxIsWind(mvfxForceKind kind)
{
    return kind == mvfx_forceWind || kind == mvfx_forceHostWind;
}

// Makes a resolved host wind the wind it is for the step: a wind toward the
// host's wind, given in the world's space, which world maps into the
// force's simulation space. Every path that resolves forces calls it for a
// host wind, so nothing past the resolve sees that kind.
void mvfxFollowHostWind(mvfxResolvedForce* force, const mvfxSpaceMap* world, const float wind[3]);

// A resolved force as a plan starting at time seconds hands it over.
mvfxPlannedForce mvfxPlannedForceOf(const mvfxResolvedForce* force, double time);

// The drag a resolved force adds at full weight: a wind's strength, a
// velocity field's tightness, else 0.
float mvfxForceDrag(const mvfxResolvedForce* force);

// Adds what the forces give a particle at x at time seconds: their
// accelerations to a, and each wind's or velocity field's share of drag
// to drag (its pull toward its velocity to a).
void mvfxForcesAt(const mvfxResolvedForce* forces, int32_t count, const float x[3], double time,
                  float a[3], float* drag);

#endif
