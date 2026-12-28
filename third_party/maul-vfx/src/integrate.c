// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "integrate.h"

#include "bounce.h"
#include "collide.h"
#include "direction.h"
#include "effect.h"
#include "elementary.h"
#include "event.h"
#include "force.h"
#include "gas_api.h"
#include "kill.h"
#include "rigid_wake.h"
#include "space.h"
#include "water_couple.h"

#include <math.h>

// The emitter's gravity in the space its particles are stored in, with
// the instance's transform at the step's start.
void mvfxGravityOf(const mvfxInstance* instance, const mvfxCompiledEmitter* emitter, float out[3])
{
    const mvfxTransform* transform = &instance->from;
    if (emitter->gravitySpace == emitter->space)
    {
        out[0] = emitter->gravity[0];
        out[1] = emitter->gravity[1];
        out[2] = emitter->gravity[2];
        return;
    }
    const float* q = transform->rotation;
    if (emitter->gravitySpace == mvfx_spaceLocal)
    {
        // From the instance's space into the world: scaled, then turned.
        float scaled[3] = {emitter->gravity[0] * transform->scale,
                           emitter->gravity[1] * transform->scale,
                           emitter->gravity[2] * transform->scale};
        mvfxRotate(q, scaled, out);
        return;
    }
    // From the world into the instance's space: turned back, then unscaled.
    const float inverse[4] = {-q[0], -q[1], -q[2], q[3]};
    float turned[3];
    mvfxRotate(inverse, emitter->gravity, turned);
    for (int32_t k = 0; k < 3; ++k)
    {
        out[k] = turned[k] / transform->scale;
    }
}

// A particle's own drag: the emitter's times its multiplier, held to 0
// and MVFX_MAX_DRAG.
static double ParticleDrag(const mvfxCompiledEmitter* emitter, float scale)
{
    float drag = emitter->drag * scale;
    return !(drag > 0.0f) ? 0.0 : (double)fminf(drag, MVFX_MAX_DRAG);
}

// Moves particle i's position and velocity by the factors.
static void MoveLinear(float* const p[3], float* const v[3], int32_t i, const float a[3],
                       mvfxDragFactors f)
{
    for (int32_t k = 0; k < 3; ++k)
    {
        float v0 = v[k][i];
        p[k][i] += v0 * f.carry + a[k] * f.push;
        v[k][i] = v0 * f.decay + a[k] * f.carry;
    }
}

void mvfxTurnBy(float q[4], const float theta[3])
{
    float angle = sqrtf(theta[0] * theta[0] + theta[1] * theta[1] + theta[2] * theta[2]);
    if (!(angle > 0.0f))
    {
        return;
    }
    float sine = 0.0f;
    float cosine = 1.0f;
    mvfxSinCos(0.5f * angle, &sine, &cosine);
    float s = sine / angle;
    float r[4] = {theta[0] * s, theta[1] * s, theta[2] * s, cosine};
    float out[4] = {
        r[3] * q[0] + r[0] * q[3] + r[1] * q[2] - r[2] * q[1],
        r[3] * q[1] - r[0] * q[2] + r[1] * q[3] + r[2] * q[0],
        r[3] * q[2] + r[0] * q[1] - r[1] * q[0] + r[2] * q[3],
        r[3] * q[3] - r[0] * q[0] - r[1] * q[1] - r[2] * q[2],
    };
    float length = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
    for (int32_t k = 0; k < 4; ++k)
    {
        q[k] = out[k] / length;
    }
}

// Moves particle i's angle and spin, and its orientation and angular
// velocity, by the angular factors.
static void MoveAngular(mvfxInstance* instance, int32_t emitter, int32_t i, mvfxDragFactors f,
                        float speedScale)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    const mvfxAttributePlan* plan = &compiled->plan;
    if (mvfxHasAttribute(plan, mvfx_attributeAngle))
    {
        float* angle = mvfxAttributeArray(instance, emitter, mvfx_attributeAngle);
        float* spin = mvfxAttributeArray(instance, emitter, mvfx_attributeSpin);
        angle[i] += spin[i] * (f.carry * speedScale);
        spin[i] *= f.decay;
    }
    if (mvfxHasAttribute(plan, mvfx_attributeOrientationX))
    {
        float* q[4];
        float* w[3];
        for (int32_t k = 0; k < 4; ++k)
        {
            q[k] = mvfxAttributeArray(instance, emitter,
                                      (mvfxAttribute)(mvfx_attributeOrientationX + k));
        }
        for (int32_t k = 0; k < 3; ++k)
        {
            w[k] =
                mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributeAngularX + k));
        }
        // A rigid body turns by its free flow after its spin is slowed.
        float carry = f.carry * speedScale;
        float theta[3] = {w[0][i] * carry, w[1][i] * carry, w[2][i] * carry};
        float turned[4] = {q[0][i], q[1][i], q[2][i], q[3][i]};
        if (!compiled->rigid.enable)
        {
            mvfxTurnBy(turned, theta);
        }
        for (int32_t k = 0; k < 4; ++k)
        {
            q[k][i] = turned[k];
        }
        for (int32_t k = 0; k < 3; ++k)
        {
            w[k][i] *= f.decay;
        }
    }
}

// The drag the winds and velocity fields without a falloff give, summed
// in order as mvfxForcesAt sums it.
static float SharedWind(const mvfxResolvedForce* forces, int32_t count)
{
    float wind = 0.0f;
    for (int32_t f = 0; f < count; ++f)
    {
        if (forces[f].falloff == mvfx_falloffNone)
        {
            wind += 1.0f * mvfxForceDrag(&forces[f]);
        }
    }
    return wind;
}

// How a space maps to the space the emitter's particles are stored in,
// with the instance's transform at the step's start.
static mvfxSpaceMap SpaceMapOf(const mvfxInstance* instance, int32_t emitter,
                               mvfxSimulationSpace space)
{
    return mvfxSpaceMapAt(instance, emitter, space, &instance->from);
}

// Moves particles from first to end over seconds.
// What a range of particles moves by over a span.
typedef struct Range
{
    mvfxInstance* instance;
    int32_t emitter;
    const mvfxCompiledEmitter* compiled;
    float* p[3];
    float* v[3];
    float gravity[3];
    const float* dragScales;
    const mvfxResolvedForce* forces;
    float sharedDrag;
    mvfxDragFactors shared;
    // Likewise with the water's whole drag, of a particle fully under.
    float wetDrag;
    mvfxDragFactors wet;
    const mvfxResolvedVelocityModules* modules;
    float limitDecay;
    mvfxSurface surface;
    const uint32_t* birthLow;
    const uint32_t* birthHigh;
    const float* inverseLife;
    // The emitter's water surface, NULL for none.
    const mvfxResolvedWater* water;
    // The tick and time the span starts at, and its seconds.
    int64_t tick;
    double time;
    double seconds;
    // Whether each moved particle's speed is held within fastest
    // (MVFX_MAX_SPEED in the particles' space): not in a solver's substeps
    // (the rigid step holds its bodies' at its end).
    bool holds;
    float fastest;
} Range;

void mvfxHoldSpeed(float* const v[3], int32_t i, float fastest)
{
    // Over its largest component, so no square overflows; a NaN or an
    // infinity makes the length NaN, and the velocity is left.
    double u[3] = {(double)v[0][i], (double)v[1][i], (double)v[2][i]};
    double most = fmax(fabs(u[0]), fmax(fabs(u[1]), fabs(u[2])));
    if (!(most > 0.0))
    {
        return;
    }
    double length = sqrt((u[0] / most) * (u[0] / most) + (u[1] / most) * (u[1] / most) +
                         (u[2] / most) * (u[2] / most));
    if (!(most * length > (double)fastest))
    {
        return;
    }
    double scale = (double)fastest / (most * length);
    for (int32_t k = 0; k < 3; ++k)
    {
        v[k][i] = (float)(u[k] * scale);
    }
}

// Holds particle i's speed where the range holds it.
static void HoldSpeed(const Range* r, int32_t i)
{
    if (r->holds)
    {
        mvfxHoldSpeed(r->v, i, r->fastest);
    }
}

// Particle i's normalized age at the span's start, held to [0, 1].
static float AgeOf(const Range* r, int32_t i)
{
    int64_t birth = (int64_t)(((uint64_t)r->birthHigh[i] << 32u) | r->birthLow[i]);
    float age =
        (float)((double)(r->tick - birth) / (double)MVFX_TICKS_PER_SECOND) * r->inverseLife[i];
    return fminf(fmaxf(age, 0.0f), 1.0f);
}

float mvfxTurnScale(const mvfxInstance* instance, int32_t emitter, int32_t i, int64_t tick)
{
    const mvfxCompiledOverLife* over = &instance->effect->emitters[emitter].overLife;
    if (!over->rotation)
    {
        return 1.0f;
    }
    const uint32_t* high = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthHigh);
    const uint32_t* low = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthLow);
    const float* inverseLife = mvfxAttributeArray(instance, emitter, mvfx_attributeInverseLife);
    int64_t birth = (int64_t)(((uint64_t)high[i] << 32u) | low[i]);
    float age = (float)((double)(tick - birth) / (double)MVFX_TICKS_PER_SECOND) * inverseLife[i];
    return mvfxLifeAt(&over->rotationScale, fminf(fmaxf(age, 0.0f), 1.0f));
}

// Particle i's contact plane from the scene, grown by its radius times
// sigma, as a plane collider; false when it has none.
MVFX_NODISCARD static bool ScenePlaneOf(const mvfxInstance* instance, int32_t emitter, int32_t i,
                                        float sigma, mvfxResolvedCollider* out)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    if (!mvfxHasAttribute(&compiled->plan, mvfx_attributeScenePointX))
    {
        return false;
    }
    float radius = compiled->collision.radius * sigma;
    *out = (mvfxResolvedCollider){.kind = mvfx_colliderPlane};
    for (int32_t k = 0; k < 3; ++k)
    {
        const float* point =
            mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributeScenePointX + k));
        const float* normal =
            mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributeSceneNormalX + k));
        out->normal[k] = normal[i];
        out->center[k] = point[i] + radius * normal[i];
    }
    return out->normal[0] != 0.0f || out->normal[1] != 0.0f || out->normal[2] != 0.0f;
}

mvfxOwnColliders mvfxOwnCollidersOf(const mvfxInstance* instance, int32_t emitter, int32_t i,
                                    float sigma, mvfxResolvedCollider* plane)
{
    const mvfxEmitterState* state = &instance->emitters[emitter];
    return (mvfxOwnColliders){
        .plane = ScenePlaneOf(instance, emitter, i, sigma, plane) ? plane : nullptr,
        .depth = state->hasDepth ? &state->depth : nullptr,
    };
}

// The colliders a run of particles may meet, as mvfxReachable gives them.
typedef struct Reach
{
    mvfxResolvedCollider colliders[2 * MVFX_MAX_COLLIDERS];
    int32_t count;
} Reach;

// Collides particle i, gone from start to place: its place and velocity
// after its contacts, its count of them, and the life a contact takes;
// whether a contact kills it. Where its run's reach is given, the
// particle is tried against those colliders first: no contact there is no
// contact at all, and one with a contact is followed against them all, so
// the contacts are the same.
MVFX_NODISCARD static bool Collide(const Range* r, int32_t i, const mvfxFlight* flight,
                                   const float start[3], float place[3], const Reach* reach)
{
    const mvfxCollision* collision = &r->compiled->collision;
    const mvfxEmitterState* state = &r->instance->emitters[r->emitter];
    float velocity[3] = {r->v[0][i], r->v[1][i], r->v[2][i]};
    mvfxResolvedCollider plane;
    mvfxOwnColliders own =
        mvfxOwnCollidersOf(r->instance, r->emitter, i, r->modules->sigma, &plane);
    mvfxContact first = {0};
    int32_t contacts = 0;
    if (reach == nullptr || reach->count == state->colliderCount ||
        mvfxFirstContact(reach->colliders, reach->count, &own, start, place, &first))
    {
        contacts = mvfxFollowFlight(state->colliders, state->colliderCount, &own, &r->surface,
                                    flight, start, place, velocity, &first);
    }
    if (state->hasDepth && collision->killOutsideView && !mvfxDepthSees(&state->depth, place))
    {
        return true;
    }
    if (contacts == 0)
    {
        return false;
    }
    for (int32_t k = 0; k < 3; ++k)
    {
        r->v[k][i] = velocity[k];
    }
    uint32_t* count = mvfxAttributeArray(r->instance, r->emitter, mvfx_attributeCollisions);
    count[i] =
        count[i] > UINT32_MAX - (uint32_t)contacts ? UINT32_MAX : count[i] + (uint32_t)contacts;
    // At the first contact's tick within the span.
    int64_t tick =
        r->tick +
        (int64_t)floor((double)first.t * r->seconds * (double)MVFX_TICKS_PER_SECOND + 0.5);
    const mvfxEventFact fact = {.kind = mvfx_eventCollision,
                                .particle = i,
                                .tick = tick,
                                .placeTick = tick,
                                .point = first.point,
                                .normal = first.normal};
    // A unit's point over its substeps: its first contact held (event.h).
    if (state->holdingContacts)
    {
        mvfxHoldContact(r->instance, r->emitter, &fact);
    }
    else
    {
        mvfxRecordEvent(r->instance, r->emitter, &fact);
    }
    if (collision->killOnCollision || collision->lifeLoss >= 1.0f)
    {
        return true;
    }
    if (collision->lifeLoss > 0.0f)
    {
        // Each contact takes its share of the life left: the life shrinks by
        // (1 - loss) a contact, so its inverse grows; past its age, it ends.
        float* inverseLife = mvfxAttributeArray(r->instance, r->emitter, mvfx_attributeInverseLife);
        for (int32_t c = 0; c < contacts; ++c)
        {
            inverseLife[i] /= 1.0f - collision->lifeLoss;
        }
        int64_t birth = (int64_t)(((uint64_t)r->birthHigh[i] << 32u) | r->birthLow[i]);
        double age = (double)(r->tick - birth) / (double)MVFX_TICKS_PER_SECOND + r->seconds;
        return age * (double)inverseLife[i] >= 1.0;
    }
    return false;
}

// Whether a kill rule or an attractor's kill radius kills particle i,
// gone from start to end over the span.
MVFX_NODISCARD static bool IsKilled(const Range* r, int32_t i, const float start[3],
                                    const float end[3])
{
    const mvfxCompiledEmitter* compiled = r->compiled;
    const mvfxEmitterState* state = &r->instance->emitters[r->emitter];
    for (int32_t f = 0; f < compiled->forceCount; ++f)
    {
        const mvfxResolvedForce* force = &r->forces[f];
        if (force->kind == mvfx_forceAttractor && force->killRadius > 0.0f &&
            mvfxSegmentMeetsSphere(start, end, force->point, force->killRadius))
        {
            return true;
        }
    }
    if (compiled->killRuleCount == 0)
    {
        return false;
    }
    const uint32_t* low = r->birthLow;
    const uint32_t* high = r->birthHigh;
    int64_t birth = (int64_t)(((uint64_t)high[i] << 32u) | low[i]);
    double age = (double)(r->tick - birth) / (double)MVFX_TICKS_PER_SECOND + r->seconds;
    const float velocity[3] = {r->v[0][i], r->v[1][i], r->v[2][i]};
    uint32_t collisions = 0;
    if (compiled->collision.enable)
    {
        collisions = ((const uint32_t*)mvfxAttributeArray(r->instance, r->emitter,
                                                          mvfx_attributeCollisions))[i];
    }
    return mvfxIsKilled(state->killRules, compiled->killRuleCount, start, end, velocity, age,
                        collisions);
}

// Moves particle i: its speed held to the limit, its motion under gravity,
// drag and forces, then the velocity modules' moves.
static void MoveParticle(const Range* r, int32_t i)
{
    float start[3] = {r->p[0][i], r->p[1][i], r->p[2][i]};
    float age = AgeOf(r, i);
    float acceleration[3] = {r->gravity[0], r->gravity[1], r->gravity[2]};
    float wind = 0.0f;
    mvfxForcesAt(r->forces, r->compiled->forceCount, start, r->time, acceleration, &wind);
    mvfxWaterTouch touch = {0};
    if (r->water != nullptr)
    {
        touch = mvfxWaterDrag(r->water, start, acceleration, &wind);
    }
    float drag = r->compiled->drag + wind;
    double slowed = (double)drag;
    mvfxDragFactors f = r->shared;
    if (r->dragScales != nullptr)
    {
        slowed = ParticleDrag(r->compiled, r->dragScales[i]) + (double)wind;
        f = mvfxDragFactorsOf(slowed, r->seconds);
    }
    else if (drag == r->wetDrag)
    {
        f = r->wet;
    }
    else if (drag != r->sharedDrag)
    {
        f = mvfxDragFactorsOf((double)drag, r->seconds);
    }
    float velocity[3] = {r->v[0][i], r->v[1][i], r->v[2][i]};
    mvfxLimitSpeed(r->modules, age, r->limitDecay, velocity);
    for (int32_t k = 0; k < 3; ++k)
    {
        r->v[k][i] = velocity[k];
    }
    // The water's lift last: solved with the move it makes.
    if (r->water != nullptr)
    {
        mvfxWaterLift(r->water, &touch, velocity, f.carry, f.push, acceleration);
    }
    MoveLinear(r->p, r->v, i, acceleration, f);
    float place[3] = {r->p[0][i], r->p[1][i], r->p[2][i]};
    mvfxMoveByModules(r->modules, age, r->seconds, start, place);
    mvfxFlight flight = {.drag = slowed, .seconds = r->seconds};
    for (int32_t k = 0; k < 3; ++k)
    {
        flight.velocity[k] = velocity[k];
        flight.acceleration[k] = acceleration[k];
        flight.moved[k] = place[k] - r->p[k][i];
    }
    // Rigid particles meet the colliders at their shapes' surfaces, in their
    // own solve.
    bool collisionKills = r->compiled->collision.enable && !r->compiled->rigid.enable &&
                          Collide(r, i, &flight, start, place, nullptr);
    for (int32_t k = 0; k < 3; ++k)
    {
        r->p[k][i] = place[k];
    }
    HoldSpeed(r, i);
    if (r->water != nullptr)
    {
        mvfxMeetWater(r->instance, r->emitter, i, &touch, start, place, r->tick, r->seconds);
    }
    // Kept over a step's substeps: a kill in any of them holds.
    r->instance->killScratch[i] |= collisionKills || IsKilled(r, i, start, place) ? 1 : 0;
}

// Whether a range's particles move by gravity and the shared drag alone:
// no forces, water, drag scales, speed limit, motion modules or kill
// rules. MoveParticle then reduces to MoveLinear under gravity with the
// shared factors, then the contacts where the particles collide (and not
// as rigid particles, which meet the colliders in their own solve).
MVFX_NODISCARD static bool IsPlain(const Range* r)
{
    const mvfxCompiledEmitter* compiled = r->compiled;
    const mvfxCompiledVelocityModules* modules = r->modules->compiled;
    return compiled->forceCount == 0 && r->water == nullptr && r->dragScales == nullptr &&
           !modules->limitSpeed && !modules->moves && compiled->killRuleCount == 0;
}

// Whether a plain range's particles meet the colliders.
MVFX_NODISCARD static bool Collides(const Range* r)
{
    return r->compiled->collision.enable && !r->compiled->rigid.enable;
}

// MoveLinear over a plain range, an axis at a time, in the same operations
// so the same bits; then each speed held where the range holds it and
// holds is set (a colliding range holds after its contacts).
static void MovePlain(const Range* r, int32_t first, int32_t end, bool holds)
{
    const mvfxDragFactors f = r->shared;
    for (int32_t k = 0; k < 3; ++k)
    {
        float* restrict p = r->p[k];
        float* restrict v = r->v[k];
        float carry = r->gravity[k] * f.carry;
        float push = r->gravity[k] * f.push;
        for (int32_t i = first; i < end; ++i)
        {
            float v0 = v[i];
            p[i] += v0 * f.carry + push;
            v[i] = v0 * f.decay + carry;
        }
    }
    for (int32_t i = first; holds && i < end; ++i)
    {
        HoldSpeed(r, i);
    }
}

// The most particles a plain range moves before their contacts.
#define PLAIN_RUN 64

// The colliders a run's segments, from their starts to their places, may
// meet: those within reach of the box around them.
static void ReachOf(const Range* r, const float starts[3][PLAIN_RUN], int32_t at, int32_t stop,
                    Reach* reach)
{
    float lo[3];
    float hi[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        lo[k] = INFINITY;
        hi[k] = -INFINITY;
        for (int32_t i = at; i < stop; ++i)
        {
            // Comparisons, which vectorize; a NaN place is left out, its
            // segment meeting nothing.
            float a = starts[k][i - at];
            float b = r->p[k][i];
            lo[k] = a < lo[k] ? a : lo[k];
            lo[k] = b < lo[k] ? b : lo[k];
            hi[k] = a > hi[k] ? a : hi[k];
            hi[k] = b > hi[k] ? b : hi[k];
        }
    }
    const mvfxEmitterState* state = &r->instance->emitters[r->emitter];
    reach->count = mvfxReachable(state->colliders, state->colliderCount, lo, hi, reach->colliders);
}

// Whether a range's particles have no colliders of their own (a scene
// plane, the instance's depth image), so the run's colliders alone can
// give them a contact.
MVFX_NODISCARD static bool HasNoOwnColliders(const Range* r)
{
    return !mvfxHasAttribute(&r->compiled->plan, mvfx_attributeScenePointX) &&
           !r->instance->emitters[r->emitter].hasDepth;
}

// Whether a contact of a range's particles only counts: it takes no life,
// kills none and is written as no event.
MVFX_NODISCARD static bool ContactsOnlyCount(const Range* r)
{
    const mvfxCollision* collision = &r->compiled->collision;
    return collision->lifeLoss == 0.0f && !collision->killOnCollision &&
           (r->compiled->events & mvfx_eventMaskCollision) == 0u &&
           !r->instance->emitters[r->emitter].holdingContacts;
}

// Whether the lying particles of a run are worth a loop of their own: one
// plane alone in its reach, contacts that only count, and a quarter of the
// run or more meeting it, since fewer cost less one by one.
MVFX_NODISCARD static bool MayLieTogether(const Range* r, const Reach* reach, int32_t count,
                                          const uint8_t marks[PLAIN_RUN])
{
    int32_t met = 0;
    for (int32_t j = 0; j < count; ++j)
    {
        met += marks[j];
    }
    return count > 1 && 4 * met >= count && reach->count == 1 &&
           reach->colliders[0].kind == mvfx_colliderPlane && ContactsOnlyCount(r);
}

// Whether the ways of a run's marked particles, from its starts to its
// places, keep clear of every collider but one.
MVFX_NODISCARD static bool ReachOne(const Range* r, const mvfxRun* run,
                                    const uint8_t marks[PLAIN_RUN])
{
    const mvfxEmitterState* state = &r->instance->emitters[r->emitter];
    if (state->colliderCount == 1)
    {
        return true;
    }
    float lo[3] = {INFINITY, INFINITY, INFINITY};
    float hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    for (int32_t k = 0; k < 3; ++k)
    {
        for (int32_t j = 0; j < run->count; ++j)
        {
            float a = marks[j] != 0 ? fminf(run->starts[k][j], run->places[k][j]) : INFINITY;
            float b = marks[j] != 0 ? fmaxf(run->starts[k][j], run->places[k][j]) : -INFINITY;
            lo[k] = a < lo[k] ? a : lo[k];
            hi[k] = b > hi[k] ? b : hi[k];
        }
    }
    mvfxResolvedCollider near[2 * MVFX_MAX_COLLIDERS];
    return lo[0] <= hi[0] &&
           mvfxReachable(state->colliders, state->colliderCount, lo, hi, near) == 1;
}

// Moves those of a run, from its starts and speeds, that lie on the plane in
// its reach, as Collide moves them, and takes their marks: none where another
// collider is in reach of their ways on it.
static void MoveLying(const Range* r, const float starts[3][PLAIN_RUN],
                      const float speeds[3][PLAIN_RUN], int32_t at, int32_t count,
                      const Reach* reach, uint8_t marks[PLAIN_RUN])
{
    if (!MayLieTogether(r, reach, count, marks))
    {
        return;
    }
    float places[3][PLAIN_RUN];
    float velocities[3][PLAIN_RUN];
    uint8_t lying[PLAIN_RUN];
    const mvfxRun run = {.count = count,
                         .starts = {starts[0], starts[1], starts[2]},
                         .speeds = {speeds[0], speeds[1], speeds[2]},
                         .ends = {r->p[0] + at, r->p[1] + at, r->p[2] + at},
                         .places = {places[0], places[1], places[2]},
                         .velocities = {velocities[0], velocities[1], velocities[2]}};
    mvfxLieOnPlane(&reach->colliders[0], &r->surface, r->gravity, &run, lying);
    if (!ReachOne(r, &run, lying))
    {
        return;
    }
    uint32_t* collisions = mvfxAttributeArray(r->instance, r->emitter, mvfx_attributeCollisions);
    for (int32_t j = 0; j < count; ++j)
    {
        if (lying[j] == 0)
        {
            continue;
        }
        for (int32_t k = 0; k < 3; ++k)
        {
            r->p[k][at + j] = places[k][j];
            r->v[k][at + j] = velocities[k][j];
        }
        collisions[at + j] += collisions[at + j] < UINT32_MAX ? 1u : 0u;
        marks[j] = 0;
    }
}

// MovePlain a run at a time, then each particle's contacts from where it
// started, as MoveParticle makes them: its kill mark set where one kills.
// Each run's segments are tested against its colliders together first,
// where the particles have none of their own; only those that may meet
// one are collided.
static void MovePlainColliding(const Range* r, int32_t first, int32_t end)
{
    float starts[3][PLAIN_RUN];
    float speeds[3][PLAIN_RUN];
    for (int32_t at = first; at < end; at += PLAIN_RUN)
    {
        int32_t stop = end - at < PLAIN_RUN ? end : at + PLAIN_RUN;
        for (int32_t k = 0; k < 3; ++k)
        {
            for (int32_t i = at; i < stop; ++i)
            {
                starts[k][i - at] = r->p[k][i];
                speeds[k][i - at] = r->v[k][i];
            }
        }
        MovePlain(r, at, stop, false);
        Reach reach;
        ReachOf(r, starts, at, stop, &reach);
        uint8_t marks[PLAIN_RUN];
        bool lanes = HasNoOwnColliders(r);
        if (lanes)
        {
            const float* const from[3] = {starts[0], starts[1], starts[2]};
            const float* const to[3] = {r->p[0] + at, r->p[1] + at, r->p[2] + at};
            mvfxMayMeet(reach.colliders, reach.count, from, to, stop - at, marks);
            MoveLying(r, starts, speeds, at, stop - at, &reach, marks);
        }
        for (int32_t i = at; i < stop; ++i)
        {
            // A segment no collider may meet has no contact, and one that
            // lies is moved: its particle is as it was left.
            if (lanes && marks[i - at] == 0)
            {
                HoldSpeed(r, i);
                continue;
            }
            const float start[3] = {starts[0][i - at], starts[1][i - at], starts[2][i - at]};
            float place[3] = {r->p[0][i], r->p[1][i], r->p[2][i]};
            const mvfxFlight flight = {
                .velocity = {speeds[0][i - at], speeds[1][i - at], speeds[2][i - at]},
                .acceleration = {r->gravity[0], r->gravity[1], r->gravity[2]},
                .drag = (double)r->sharedDrag,
                .seconds = r->seconds};
            bool kills = Collide(r, i, &flight, start, place, &reach);
            for (int32_t k = 0; k < 3; ++k)
            {
                r->p[k][i] = place[k];
            }
            HoldSpeed(r, i);
            r->instance->killScratch[i] |= kills ? 1 : 0;
        }
    }
}

// Moves particles from first to end over seconds from tick, holding each
// one's speed where holds is set.
static void IntegrateSpan(mvfxInstance* instance, int32_t emitter, int32_t first, int32_t end,
                          int64_t tick, double seconds, bool holds)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    Range r = {
        .instance = instance,
        .emitter = emitter,
        .compiled = compiled,
        .forces = instance->emitters[emitter].forces,
        .modules = &instance->emitters[emitter].velocityModules,
        .birthLow = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthLow),
        .birthHigh = mvfxAttributeArray(instance, emitter, mvfx_attributeBirthHigh),
        .inverseLife = mvfxAttributeArray(instance, emitter, mvfx_attributeInverseLife),
        .water = compiled->water.enable ? &instance->emitters[emitter].water : nullptr,
        .tick = tick,
        .time = (double)tick / (double)MVFX_TICKS_PER_SECOND,
        .seconds = seconds,
        .holds = holds,
        .fastest = MVFX_MAX_SPEED * instance->emitters[emitter].velocityModules.sigma,
    };
    mvfxGravityOf(instance, compiled, r.gravity);
    for (int32_t k = 0; k < 3; ++k)
    {
        r.p[k] =
            mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributePositionX + k));
        r.v[k] =
            mvfxAttributeArray(instance, emitter, (mvfxAttribute)(mvfx_attributeVelocityX + k));
    }
    if (mvfxHasAttribute(&compiled->plan, mvfx_attributeDrag))
    {
        r.dragScales = mvfxAttributeArray(instance, emitter, mvfx_attributeDrag);
    }
    // The drag every particle has when its winds weigh as at no falloff:
    // its factors serve each particle whose drag comes to the same.
    r.sharedDrag = compiled->drag + SharedWind(r.forces, compiled->forceCount);
    r.shared = mvfxDragFactorsOf((double)r.sharedDrag, seconds);
    // Summed as a particle's is: its winds, then the water's, then its own.
    float winds = SharedWind(r.forces, compiled->forceCount);
    r.wetDrag = r.water != nullptr ? compiled->drag + (winds + compiled->water.drag) : -1.0f;
    r.wet = r.water != nullptr ? mvfxDragFactorsOf((double)r.wetDrag, seconds) : r.shared;
    r.surface = (mvfxSurface){.response = &compiled->collision,
                              .slideDrag = compiled->slideDrag,
                              .restSpeed = compiled->collision.restSpeed * r.modules->sigma,
                              .lyingDrag = -1.0};
    if (Collides(&r) && end - first > 1)
    {
        mvfxShareLying(&r.surface, (double)r.sharedDrag, seconds);
    }
    r.limitDecay = mvfxDragFactorsOf((double)compiled->velocityModules.limitDampen, seconds).decay;
    if (IsPlain(&r) && Collides(&r))
    {
        MovePlainColliding(&r, first, end);
    }
    else if (IsPlain(&r))
    {
        MovePlain(&r, first, end, true);
    }
    else
    {
        for (int32_t i = first; i < end; ++i)
        {
            MoveParticle(&r, i);
        }
    }
    if (mvfxHasAttribute(&compiled->plan, mvfx_attributeAngle) ||
        mvfxHasAttribute(&compiled->plan, mvfx_attributeOrientationX))
    {
        mvfxDragFactors angular = mvfxDragFactorsOf((double)compiled->angularDrag, seconds);
        // Rotation speed over life scales each particle's turn at its age.
        const mvfxCompiledOverLife* over = &compiled->overLife;
        for (int32_t i = first; i < end; ++i)
        {
            float speedScale =
                over->rotation ? mvfxLifeAt(&over->rotationScale, AgeOf(&r, i)) : 1.0f;
            MoveAngular(instance, emitter, i, angular, speedScale);
        }
    }
}

// Resolves the emitter's velocity modules for the step: their centers,
// axes and directions from the emitter's space to the particles'.
static void ResolveVelocityModules(mvfxInstance* instance, int32_t emitter)
{
    const mvfxCompiledVelocityModules* compiled =
        &instance->effect->emitters[emitter].velocityModules;
    mvfxResolvedVelocityModules* out = &instance->emitters[emitter].velocityModules;
    mvfxSpaceMap map = SpaceMapOf(instance, emitter, mvfx_spaceLocal);
    out->compiled = compiled;
    out->sigma = map.sigma;
    mvfxMapVector(&map, compiled->addedDirection, 1.0f, out->addedDirection);
    mvfxMapVector(&map, compiled->orbitAxis, 1.0f, out->orbitAxis);
    mvfxMapPoint(&map, compiled->orbitCenter, out->orbitCenter);
    mvfxMapPoint(&map, compiled->radialCenter, out->radialCenter);
}

// Whether two maps are the same, value by value.
MVFX_NODISCARD static bool SameMap(const mvfxSpaceMap* a, const mvfxSpaceMap* b)
{
    bool same = a->sigma == b->sigma;
    for (int32_t k = 0; k < 3; ++k)
    {
        same = same && a->before[k] == b->before[k] && a->after[k] == b->after[k];
    }
    for (int32_t k = 0; k < 4; ++k)
    {
        same = same && a->rotation[k] == b->rotation[k];
    }
    return same;
}

// Whether the depth image the emitter resolved changed since the step
// before: another image set, or its map from the world.
MVFX_NODISCARD static bool DepthMoved(const mvfxInstance* instance, const mvfxEmitterState* state,
                                      bool had, const mvfxSpaceMap* map)
{
    return state->hasDepth != had || (had && (state->depthSerial != instance->depthSerial ||
                                              !SameMap(map, &state->depth.map)));
}

// Resolves the emitter's colliders, then the instance's when it takes
// them, grown by the particles' radius; sleeping bodies near those that
// changed since the step before wake.
static void ResolveColliders(mvfxInstance* instance, int32_t emitter)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    mvfxEmitterState* state = &instance->emitters[emitter];
    int32_t before = state->colliderCount;
    bool had = state->hasDepth;
    const mvfxSpaceMap seen = state->depth.map;
    state->colliderCount = 0;
    if (!compiled->collision.enable)
    {
        return;
    }
    mvfxSpaceMap local = SpaceMapOf(instance, emitter, mvfx_spaceLocal);
    // Rigid particles meet colliders at their shapes, not grown.
    float radius = compiled->rigid.enable ? 0.0f : compiled->collision.radius * local.sigma;
    state->hasDepth = compiled->collision.enableDepthImage && instance->hasDepthView;
    if (state->hasDepth)
    {
        state->depth = (mvfxResolvedDepth){
            .view = &instance->depthView,
            .map = SpaceMapOf(instance, emitter, mvfx_spaceWorld),
            .radius = radius,
            .thickness = compiled->collision.depthThickness,
            .samples = compiled->collision.depthSamples,
        };
    }
    int32_t hosts = compiled->collision.hostColliders ? instance->hostColliderCount : 0;
    for (int32_t c = 0; c < compiled->colliderCount + hosts; ++c)
    {
        bool own = c < compiled->colliderCount;
        int32_t host = c - compiled->colliderCount;
        const mvfxCollider* collider =
            own ? &compiled->colliders[c] : &instance->hostColliders[host];
        const struct mvfxGrid* grid =
            own ? compiled->colliderGrids[c] : instance->hostColliderGrids[host];
        mvfxSpaceMap map = SpaceMapOf(instance, emitter, (mvfxSimulationSpace)collider->space);
        mvfxResolvedCollider resolved = mvfxResolveCollider(collider, grid, &map, radius);
        const mvfxResolvedCollider* was = c < before ? &state->colliders[c] : nullptr;
        if (was == nullptr || !mvfxSameCollider(was, &resolved))
        {
            mvfxWakeNear(instance, emitter, was, &resolved);
        }
        state->colliders[state->colliderCount++] = resolved;
    }
    // Those gone still lie past the count.
    for (int32_t c = state->colliderCount; c < before; ++c)
    {
        mvfxWakeNear(instance, emitter, &state->colliders[c], nullptr);
    }
    // What changed in a depth image is not known: all wake.
    if (DepthMoved(instance, state, had, &seen))
    {
        static const float anywhere[3] = {0.0f, 0.0f, 0.0f};
        mvfxWakeWithin(instance, emitter, anywhere, INFINITY);
    }
    state->depthSerial = instance->depthSerial;
}

void mvfxResolveForces(mvfxInstance* instance, int32_t emitter)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    mvfxEmitterState* state = &instance->emitters[emitter];
    // Held over the step: its strengths read the step's start.
    float age = mvfxSourceAge(compiled, instance->stepStart);
    for (int32_t f = 0; f < compiled->forceCount; ++f)
    {
        const mvfxForce* force = &compiled->forces[f];
        mvfxSpaceMap map = SpaceMapOf(instance, emitter, force->space);
        if (force->kind == mvfx_forceGas)
        {
            // Its space is the gas's box.
            mvfxSpaceMap world = SpaceMapOf(instance, emitter, mvfx_spaceWorld);
            map = mvfxGasToSpace(instance, force->gas, &world);
        }
        float strength = mvfxForceStrength(force, &compiled->forceStrengths[f], age,
                                           (const float (*)[4])instance->parameters,
                                           mvfxForceDraw(instance->seed, emitter, false, f));
        state->forces[f] =
            mvfxResolveForce(force, strength, &map, instance->seed, compiled->forceGrids[f]);
        if (force->kind == mvfx_forceGas)
        {
            mvfxGasFollow(instance, force->gas, &state->forces[f]);
        }
        if (force->kind == mvfx_forceHostWind)
        {
            mvfxSpaceMap world = SpaceMapOf(instance, emitter, mvfx_spaceWorld);
            mvfxFollowHostWind(&state->forces[f], &world, instance->wind);
        }
    }
}

void mvfxResolveEmitter(mvfxInstance* instance, int32_t emitter)
{
    const mvfxCompiledEmitter* compiled = &instance->effect->emitters[emitter];
    mvfxEmitterState* state = &instance->emitters[emitter];
    mvfxResolveForces(instance, emitter);
    for (int32_t r = 0; r < compiled->killRuleCount; ++r)
    {
        const mvfxKillRule* rule = &compiled->killRules[r];
        mvfxSpaceMap map = SpaceMapOf(instance, emitter, (mvfxSimulationSpace)rule->space);
        state->killRules[r] = mvfxResolveKillRule(rule, &map);
    }
    ResolveVelocityModules(instance, emitter);
    ResolveColliders(instance, emitter);
    mvfxSpaceMap world = SpaceMapOf(instance, emitter, mvfx_spaceWorld);
    float gravity[3];
    mvfxGravityOf(instance, compiled, gravity);
    mvfxResolveWaterCoupling(instance, emitter, &world, gravity);
}

void mvfxIntegrateRange(mvfxInstance* instance, int32_t emitter, int32_t first, int32_t end,
                        int64_t tick, double seconds)
{
    IntegrateSpan(instance, emitter, first, end, tick, seconds, false);
}

void mvfxIntegrateEmitter(mvfxInstance* instance, int32_t emitter)
{
    double seconds =
        (double)(instance->clock - instance->stepStart) / (double)MVFX_TICKS_PER_SECOND;
    IntegrateSpan(instance, emitter, 0, instance->emitters[emitter].count, instance->stepStart,
                  seconds, true);
}

void mvfxIntegrateNewborn(mvfxInstance* instance, int32_t emitter, int32_t at, int64_t birthTick,
                          bool holds)
{
    // Even one born at the step's end, so the kill rules test where it is.
    double seconds = (double)(instance->clock - birthTick) / (double)MVFX_TICKS_PER_SECOND;
    IntegrateSpan(instance, emitter, at, at + 1, birthTick, seconds, holds);
}
