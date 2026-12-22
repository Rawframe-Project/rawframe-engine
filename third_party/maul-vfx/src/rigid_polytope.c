// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen

#include "rigid_polytope.h"

#include "direction.h"
#include "rigid_box.h"

#include <math.h>

static float Dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void ToBody(const float q[4], const float v[3], float out[3])
{
    const float inverse[4] = {-q[0], -q[1], -q[2], q[3]};
    mvfxRotate(inverse, v, out);
}

// Adds a's points meeting b by the manifold of polytopes a (the body's)
// and b.
void mvfxPolytopeContacts(const mvfxBodyPose* body, const mvfxPolytope* a, const mvfxPolytope* b,
                          mvfxBodyContacts* list)
{
    mvfxConvexMeet meet;
    if (!mvfxConvexMeets(a, b, list->margin, &meet))
    {
        return;
    }
    list->searchesCapped += meet.capped ? 1 : 0;
    float n[3];
    mvfxConvexPoint points[MVFX_MAX_MANIFOLD_POINTS];
    int32_t count = mvfxConvexManifold(a, b, &meet, list->margin, n, points);
    for (int32_t i = 0; i < count; ++i)
    {
        const float offset[3] = {points[i].onA[0] - body->x[0], points[i].onA[1] - body->x[1],
                                 points[i].onA[2] - body->x[2]};
        float point[3];
        ToBody(body->q, offset, point);
        mvfxAddBodyContact(list, point, points[i].onA, n, points[i].depth);
    }
}

// A point's signed distance from a sphere (below 0 inside) and the way
// out from its center, in binary64: a sphere far larger than the body
// holds the gap from its center only to a rounding of its radius in
// binary32.
static float SphereGap(const mvfxResolvedCollider* c, const float p[3], float n[3])
{
    double d[3];
    double square = 0.0;
    for (int32_t k = 0; k < 3; ++k)
    {
        d[k] = (double)p[k] - (double)c->center[k];
        square += d[k] * d[k];
    }
    double length = sqrt(square);
    for (int32_t k = 0; k < 3; ++k)
    {
        n[k] = length > 0.0 ? (float)(d[k] / length) : (k == 1 ? 1.0f : 0.0f);
    }
    return (float)(length - (double)c->radius);
}

// Adds a hull's contact at its point p (in the particles' space).
static void HullPointContact(const mvfxBodyPose* b, const float p[3], const float n[3], float depth,
                             mvfxBodyContacts* list)
{
    const float offset[3] = {p[0] - b->x[0], p[1] - b->x[1], p[2] - b->x[2]};
    float point[3];
    ToBody(b->q, offset, point);
    mvfxAddBodyContact(list, point, p, n, depth);
}

// A hull outside a sphere of radius R. Below MVFX_NEAREST_RADIUS reaches,
// at its point nearest the center (GJK), or for a center inside it at its
// face nearest the center; from there on, by each of its vertices within
// the margin, at its signed distance along its way out, as on a plane.
// There a single nearest point is ill-conditioned, the center's foot on a
// face lying on the sphere, which a turn of the face by t moves by R t,
// and the face sags under it by at most 2 r^2 / R, 2e-3 of the reach r
// at the switch. Gaps are signed distances in binary64.
void mvfxHullSphereContacts(const mvfxBodyPose* b, const mvfxBodyShape* s,
                            const mvfxResolvedCollider* c, mvfxBodyContacts* list)
{
    mvfxPolytope hull;
    mvfxHullPolytope(s->hull, s->scale, b->x, b->q, &hull);
    if (!(c->radius < MVFX_NEAREST_RADIUS * mvfxBodyReach(s)))
    {
        for (int32_t i = 0; i < hull.vertexCount; ++i)
        {
            float n[3];
            float gap = SphereGap(c, hull.vertices[i], n);
            if (gap < list->margin)
            {
                HullPointContact(b, hull.vertices[i], n, gap, list);
            }
        }
        return;
    }
    float near[3];
    if (mvfxPolytopeNearest(&hull, c->center, near) > 0.0f)
    {
        float n[3];
        float gap = SphereGap(c, near, n);
        HullPointContact(b, near, n, gap, list);
        return;
    }
    // Pushed out through the face the center is nearest, against its
    // normal.
    int32_t face = 0;
    float above = -INFINITY;
    for (int32_t f = 0; f < hull.faceCount; ++f)
    {
        float off = Dot(hull.planes[f], c->center) - hull.planes[f][3];
        face = off > above ? f : face;
        above = fmaxf(above, off);
    }
    float n[3];
    for (int32_t k = 0; k < 3; ++k)
    {
        n[k] = -hull.planes[face][k];
        near[k] = c->center[k] - above * hull.planes[face][k];
    }
    HullPointContact(b, near, n, above - c->radius, list);
}

// A hull outside a box, as two polytopes: the box clipped to the hull's
// neighbourhood, in the particles' space where it does not turn the box
// (mvfxClipBox), in the box's frame where it does (mvfxClipTurnedBox).
void mvfxHullBoxContacts(const mvfxBodyPose* b, const mvfxBodyShape* s,
                         const mvfxResolvedCollider* c, mvfxBodyContacts* list)
{
    mvfxPolytope hull;
    mvfxPolytope box;
    mvfxHullPolytope(s->hull, s->scale, b->x, b->q, &hull);
    if (c->rotation[0] != 0.0f || c->rotation[1] != 0.0f || c->rotation[2] != 0.0f)
    {
        if (!mvfxClipTurnedBox(c, b->x, mvfxBodyReach(s), &box))
        {
            return;
        }
    }
    else
    {
        static const float origin[3] = {0.0f, 0.0f, 0.0f};
        static const float still[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        float low[3];
        float high[3];
        if (!mvfxClipBox(c, b->x, mvfxBodyReach(s), low, high))
        {
            return;
        }
        mvfxBoxPolytope(origin, still, low, high, &box);
    }
    mvfxPolytopeContacts(b, &hull, &box, list);
}
