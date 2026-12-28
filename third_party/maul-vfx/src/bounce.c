// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "bounce.h"

#include "elementary.h"

#include <math.h>
#include <string.h>

// A particle lying on a surface loses its friction's share of its speed
// along it each so many seconds.
#define SLIDE_SECONDS (1.0f / 60.0f)

// What is left of a flight: where it goes on from and how fast, the seconds
// left, and the modules' share of the way over them.
typedef struct Leg
{
    float from[3];
    float velocity[3];
    float left;
    float moved[3];
} Leg;

static float Dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

float mvfxSlideDrag(float friction)
{
    return friction < 1.0f ? (float)(-60.0 * mvfxLogDouble(1.0 - (double)friction)) : INFINITY;
}

// How far off a surface at a point a particle goes on from, so that the next
// test does not meet it again.
static float HairAt(const float p[3])
{
    return 1e-6f * (1.0f + fabsf(p[0]) + fabsf(p[1]) + fabsf(p[2]));
}

// The seconds of a leg to its touch: where its way, bent by its mean
// acceleration, crosses the plane of the contact its chord has, d above it
// at a speed w away; the chord's own share where the way does not cross it
// within the leg.
static float TouchTime(float d, float w, float a, float left, float chord)
{
    float inside = w * w - 2.0f * a * d;
    float root = sqrtf(inside);
    float t = w > 0.0f ? (w + root) / -a : 2.0f * d / (root - w);
    t = w == 0.0f && d == 0.0f ? 0.0f : t;
    // A NaN fails too.
    return t >= 0.0f && t <= left ? t : chord;
}

// Whether a leg lies on the surface of its hit from the start: held there by
// its acceleration, and no higher above it, nor rising or sinking faster,
// than a few hairs' fall. One that starts behind it counts as on it.
MVFX_NODISCARD static bool LiesFrom(const Leg* leg, const mvfxContact* hit, const float a[3])
{
    const float* n = hit->normal;
    const float off[3] = {leg->from[0] - hit->point[0], leg->from[1] - hit->point[1],
                          leg->from[2] - hit->point[2]};
    float share = leg->left > 0.0f ? 1.0f / leg->left : 0.0f;
    float into = Dot(leg->velocity, n) + Dot(leg->moved, n) * share;
    float pull = -Dot(a, n);
    float fallen = into * into + 2.0f * pull * fmaxf(Dot(off, n), 0.0f);
    return pull > 0.0f && fallen <= 8.0f * pull * HairAt(leg->from);
}

// Takes a leg, whose velocity at the span's end is ending, to its touch of
// hit: its place on the surface, its velocity and the seconds left there.
static void GoToTouch(Leg* leg, const float ending[3], const mvfxContact* hit)
{
    const float* n = hit->normal;
    float share = leg->left > 0.0f ? 1.0f / leg->left : 0.0f;
    float a[3];
    float v[3];
    float off[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        a[k] = (ending[k] - leg->velocity[k]) * share;
        v[k] = leg->velocity[k] + leg->moved[k] * share;
        off[k] = leg->from[k] - hit->point[k];
    }
    float d = Dot(off, n);
    float chord = hit->t * leg->left;
    // A start behind the surface touches at once, where the test put it.
    bool bends = hit->t > 0.0f && d >= 0.0f;
    float t = bends ? TouchTime(d, Dot(v, n), Dot(a, n), leg->left, chord) : chord;
    float rest = leg->left - t;
    for (int32_t k = 0; k < 3; ++k)
    {
        off[k] += v[k] * t + 0.5f * a[k] * t * t;
    }
    float above = Dot(off, n);
    for (int32_t k = 0; k < 3; ++k)
    {
        leg->from[k] = hit->point[k] + (t != chord ? off[k] - above * n[k] : 0.0f);
        leg->velocity[k] += a[k] * t;
        leg->moved[k] *= rest * share;
    }
    leg->left = rest;
}

// A vector bounced off a surface: its part into it reversed by
// restitution, its part along it kept by a share.
static void Bounce(float restitution, float keep, const float n[3], float v[3])
{
    float into = Dot(v, n);
    float normal = into < 0.0f ? -restitution * into : into;
    for (int32_t k = 0; k < 3; ++k)
    {
        float along = v[k] - into * n[k];
        v[k] = normal * n[k] + keep * along;
    }
}

// Takes a vector's part along a normal out.
static void Flatten(const float n[3], float v[3])
{
    float part = Dot(v, n);
    for (int32_t k = 0; k < 3; ++k)
    {
        v[k] -= part * n[k];
    }
}

// The drag of a particle that lies on a surface, whose own is drag: with the
// slide's, which holds it at INFINITY.
static double LyingDrag(const mvfxSurface* surface, double drag)
{
    return drag + (isinf(surface->slideDrag) ? 0.0 : (double)surface->slideDrag);
}

void mvfxShareLying(mvfxSurface* surface, double drag, double seconds)
{
    surface->lyingDrag = LyingDrag(surface, drag);
    // As a flight's seconds are held.
    surface->lying = mvfxDragFactorsOf(surface->lyingDrag, (double)(float)seconds);
}

// Flies a leg to the span's end by its drag's factors: its place and
// velocity there.
static void FlyOn(const Leg* leg, const float a[3], mvfxDragFactors f, float place[3],
                  float velocity[3])
{
    for (int32_t k = 0; k < 3; ++k)
    {
        place[k] = leg->from[k] + (leg->velocity[k] * f.carry + a[k] * f.push + leg->moved[k]);
        velocity[k] = leg->velocity[k] * f.decay + a[k] * f.carry;
    }
}

// Lets a leg lie on a surface: nothing of it goes into or off it, and
// along it the slide's drag slows it, all of it at INFINITY.
static void LieOn(Leg* leg, const float n[3], float slideDrag, float a[3])
{
    Flatten(n, leg->velocity);
    Flatten(n, leg->moved);
    Flatten(n, a);
    bool held = isinf(slideDrag);
    for (int32_t k = 0; k < 3; ++k)
    {
        leg->velocity[k] = held ? 0.0f : leg->velocity[k];
        leg->moved[k] = held ? 0.0f : leg->moved[k];
        a[k] = held ? 0.0f : a[k];
    }
}

// What a touch keeps of the speed along a surface: 1 - friction, but no
// more lost than a particle lying there loses over the flight from its last
// touch: so the ever shorter bounces before it lies lose together what
// lying as long would.
static float KeptAlong(const mvfxSurface* surface, float flight)
{
    return flight >= SLIDE_SECONDS || surface->response->friction == 1.0f
               ? 1.0f - surface->response->friction
               : (float)mvfxExpDouble(-(double)surface->slideDrag * (double)flight);
}

// Whether a leg that has touched a surface comes to lie on it within the
// span: its bounces off a pull, each a restitution of the last one's time,
// end after the first's over 1 - restitution.
MVFX_NODISCARD static bool Settles(float restitution, float away, float pull, float left)
{
    return pull > 0.0f && restitution < 1.0f && 2.0f * away <= (1.0f - restitution) * pull * left;
}

// Puts a leg a hair off the plane of a contact.
static void PutOn(Leg* leg, const mvfxContact* hit)
{
    const float* n = hit->normal;
    const float off[3] = {leg->from[0] - hit->point[0], leg->from[1] - hit->point[1],
                          leg->from[2] - hit->point[2]};
    float up = HairAt(hit->point) - Dot(off, n);
    for (int32_t k = 0; k < 3; ++k)
    {
        leg->from[k] += up * n[k];
    }
}

// Bounces a leg off a surface it touches; whether its bounces end, so that
// it lies there, within what is left of it.
MVFX_NODISCARD static bool BounceOff(const mvfxSurface* surface, const float n[3], const float a[3],
                                     Leg* leg)
{
    float restitution = surface->response->restitution;
    float share = leg->left > 0.0f ? 1.0f / leg->left : 0.0f;
    float into = Dot(leg->velocity, n) + Dot(leg->moved, n) * share;
    float pull = -Dot(a, n);
    float keep = KeptAlong(surface, pull > 0.0f ? 2.0f * fmaxf(-into, 0.0f) / pull : INFINITY);
    Bounce(restitution, keep, n, leg->velocity);
    Bounce(restitution, keep, n, leg->moved);
    float away = Dot(leg->velocity, n) + Dot(leg->moved, n) * share;
    return into < 0.0f && Settles(restitution, away, pull, leg->left);
}

// Whether a velocity on a surface is below the rest speed, with what the pull
// along the surface adds to it in SLIDE_SECONDS: so what has stopped goes
// again when it is pushed.
MVFX_NODISCARD static bool Rests(const mvfxSurface* surface, const float n[3], const float v[3],
                                 const float a[3])
{
    float along[3] = {a[0], a[1], a[2]};
    Flatten(n, along);
    const float w[3] = {v[0] + along[0] * SLIDE_SECONDS, v[1] + along[1] * SLIDE_SECONDS,
                        v[2] + along[2] * SLIDE_SECONDS};
    return Dot(w, w) < surface->restSpeed * surface->restSpeed;
}

// Takes a leg, whose velocity at the span's end is velocity, through its
// touch of hit and on to the span's end: its place and velocity there. False
// when it stops at the surface.
MVFX_NODISCARD static bool PassTouch(const mvfxSurface* surface, const mvfxFlight* flight,
                                     const mvfxContact* hit, Leg* leg, float place[3],
                                     float velocity[3], mvfxContact* touch)
{
    float whole = (float)flight->seconds;
    float a[3] = {flight->acceleration[0], flight->acceleration[1], flight->acceleration[2]};
    bool lies = LiesFrom(leg, hit, a);
    if (!lies)
    {
        GoToTouch(leg, velocity, hit);
    }
    *touch = (mvfxContact){.t = whole > 0.0f ? (whole - leg->left) / whole : 0.0f,
                           .point = {leg->from[0], leg->from[1], leg->from[2]},
                           .normal = {hit->normal[0], hit->normal[1], hit->normal[2]}};
    PutOn(leg, hit);
    lies = lies || BounceOff(surface, hit->normal, a, leg);
    if (Rests(surface, hit->normal, leg->velocity, a))
    {
        for (int32_t k = 0; k < 3; ++k)
        {
            place[k] = leg->from[k];
            velocity[k] = 0.0f;
        }
        return false;
    }
    double drag = flight->drag;
    if (lies)
    {
        LieOn(leg, hit->normal, surface->slideDrag, a);
        drag = LyingDrag(surface, drag);
    }
    bool shared = lies && leg->left == whole && drag == surface->lyingDrag;
    FlyOn(leg, a, shared ? surface->lying : mvfxDragFactorsOf(drag, (double)leg->left), place,
          velocity);
    return true;
}

int32_t mvfxFollowFlight(const mvfxResolvedCollider* colliders, int32_t count,
                         const mvfxOwnColliders* own, const mvfxSurface* surface,
                         const mvfxFlight* flight, const float start[3], float place[3],
                         float velocity[3], mvfxContact* first)
{
    Leg leg = {.left = (float)flight->seconds};
    for (int32_t k = 0; k < 3; ++k)
    {
        leg.from[k] = start[k];
        leg.velocity[k] = flight->velocity[k];
        leg.moved[k] = flight->moved[k];
    }
    mvfxContact hit;
    for (int32_t contacts = 0; contacts < MVFX_MAX_CONTACTS; ++contacts)
    {
        if (!mvfxFirstContact(colliders, count, own, leg.from, place, &hit))
        {
            return contacts;
        }
        mvfxContact touch;
        bool goes = PassTouch(surface, flight, &hit, &leg, place, velocity, &touch);
        *first = contacts == 0 ? touch : *first;
        if (!goes)
        {
            return contacts + 1;
        }
    }
    if (mvfxFirstContact(colliders, count, own, leg.from, place, &hit))
    {
        // Out of touches with a way still into a surface: held on it.
        float into = Dot(velocity, hit.normal);
        for (int32_t k = 0; k < 3; ++k)
        {
            place[k] = hit.point[k];
            velocity[k] -= into < 0.0f ? into * hit.normal[k] : 0.0f;
        }
    }
    return MVFX_MAX_CONTACTS;
}

// Both of two tests, and one of two numbers by a test, without a branch.
static inline int32_t Both(bool a, bool b)
{
    return (a ? 1 : 0) & (b ? 1 : 0);
}

static inline float Either(bool first, float a, float b)
{
    return first ? a : b;
}

void mvfxLieOnPlane(const mvfxResolvedCollider* plane, const mvfxSurface* surface,
                    const float acceleration[3], const mvfxRun* run, uint8_t* marks)
{
    const float n[3] = {plane->normal[0], plane->normal[1], plane->normal[2]};
    const float c[3] = {plane->center[0], plane->center[1], plane->center[2]};
    // One that a friction of 1 holds is moved by none of its speed or pull.
    bool held = isinf(surface->slideDrag);
    float pull = -Dot(acceleration, n);
    float along[3] = {acceleration[0], acceleration[1], acceleration[2]};
    Flatten(n, along);
    const float soon[3] = {along[0] * SLIDE_SECONDS, along[1] * SLIDE_SECONDS,
                           along[2] * SLIDE_SECONDS};
    const float a[3] = {held ? 0.0f : along[0], held ? 0.0f : along[1], held ? 0.0f : along[2]};
    float rest = surface->restSpeed * surface->restSpeed;
    const mvfxDragFactors f = held ? (mvfxDragFactors){0} : surface->lying;
    const float push[3] = {a[0] * f.push, a[1] * f.push, a[2] * f.push};
    const float carry[3] = {a[0] * f.carry, a[1] * f.carry, a[2] * f.carry};
    const float* restrict sx = run->starts[0];
    const float* restrict sy = run->starts[1];
    const float* restrict sz = run->starts[2];
    const float* restrict ex = run->ends[0];
    const float* restrict ey = run->ends[1];
    const float* restrict ez = run->ends[2];
    const float* restrict vx = run->speeds[0];
    const float* restrict vy = run->speeds[1];
    const float* restrict vz = run->speeds[2];
    float* restrict px = run->places[0];
    float* restrict py = run->places[1];
    float* restrict pz = run->places[2];
    float* restrict wx = run->velocities[0];
    float* restrict wy = run->velocities[1];
    float* restrict wz = run->velocities[2];
    uint8_t* restrict lying = marks;
    int32_t count = run->count;
    // In the operations of mvfxFirstContact and PassTouch, so the same bits.
    // Without a branch, so that a compiler takes several at once.
    for (int32_t j = 0; j < count; ++j)
    {
        const float s[3] = {sx[j], sy[j], sz[j]};
        const float e[3] = {ex[j], ey[j], ez[j]};
        const float v[3] = {vx[j], vy[j], vz[j]};
        const float from[3] = {s[0] - c[0], s[1] - c[1], s[2] - c[2]};
        const float to[3] = {e[0] - c[0], e[1] - c[1], e[2] - c[2]};
        float d0 = Dot(from, n);
        float d1 = Dot(to, n);
        float t = d0 / (d0 - d1);
        const float at[3] = {s[0] + t * (e[0] - s[0]), s[1] + t * (e[1] - s[1]),
                             s[2] + t * (e[2] - s[2])};
        const float off[3] = {s[0] - at[0], s[1] - at[1], s[2] - at[2]};
        float into = Dot(v, n);
        float above = Dot(off, n);
        float fallen = into * into + 2.0f * pull * Either(above > 0.0f, above, 0.0f);
        float up = HairAt(at) - above;
        const float on[3] = {s[0] + up * n[0], s[1] + up * n[1], s[2] + up * n[2]};
        const float w[3] = {v[0] - into * n[0], v[1] - into * n[1], v[2] - into * n[2]};
        const float next[3] = {v[0] + soon[0], v[1] + soon[1], v[2] + soon[2]};
        bool stops = Dot(next, next) < rest;
        const float gone[3] = {on[0] + (w[0] * f.carry + push[0]),
                               on[1] + (w[1] * f.carry + push[1]),
                               on[2] + (w[2] * f.carry + push[2])};
        const float fast[3] = {w[0] * f.decay + carry[0], w[1] * f.decay + carry[1],
                               w[2] * f.decay + carry[2]};
        const float p[3] = {Either(stops, on[0], gone[0]), Either(stops, on[1], gone[1]),
                            Either(stops, on[2], gone[2])};
        const float lifted[3] = {on[0] - c[0], on[1] - c[1], on[2] - c[2]};
        const float ended[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]};
        int32_t meets = Both(d0 >= 0.0f, d1 < 0.0f);
        int32_t pulled = Both(fallen <= 8.0f * pull * HairAt(s), pull > 0.0f);
        int32_t clear = Both(Dot(lifted, n) >= 0.0f, Dot(ended, n) >= 0.0f);
        lying[j] = (uint8_t)(meets & pulled & clear);
        px[j] = p[0];
        py[j] = p[1];
        pz[j] = p[2];
        wx[j] = Either(stops, 0.0f, fast[0]);
        wy[j] = Either(stops, 0.0f, fast[1]);
        wz[j] = Either(stops, 0.0f, fast[2]);
    }
}

void mvfxSlideAlong(const mvfxResolvedCollider* colliders, int32_t count,
                    const mvfxOwnColliders* own, const float start[3], float place[3])
{
    float from[3] = {start[0], start[1], start[2]};
    mvfxContact hit;
    for (int32_t touch = 0; touch < MVFX_MAX_CONTACTS; ++touch)
    {
        if (!mvfxFirstContact(colliders, count, own, from, place, &hit))
        {
            return;
        }
        float rest[3];
        for (int32_t k = 0; k < 3; ++k)
        {
            rest[k] = (place[k] - from[k]) * (1.0f - hit.t);
        }
        if (Dot(rest, hit.normal) < 0.0f)
        {
            Flatten(hit.normal, rest);
        }
        float hair = HairAt(hit.point);
        for (int32_t k = 0; k < 3; ++k)
        {
            from[k] = hit.point[k] + hair * hit.normal[k];
            place[k] = from[k] + rest[k];
        }
    }
    if (mvfxFirstContact(colliders, count, own, from, place, &hit))
    {
        // Out of touches with a way still into a surface: stopped at it.
        for (int32_t k = 0; k < 3; ++k)
        {
            place[k] = hit.point[k];
        }
    }
}
