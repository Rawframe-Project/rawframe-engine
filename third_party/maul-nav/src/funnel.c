// SPDX-License-Identifier: MIT AND Zlib
// Copyright (c) 2026 Sirac Ozmen
// Copyright (c) 2009-2010 Mikko Mononen (Detour)
//
// From a search's last node to its corridor and straight path: the funnel
// algorithm, stretch by stretch between off-mesh links, and within a
// stretch run by run where the cost per meter changes.
//
// Altered from Detour's DetourNavMeshQuery.cpp.
// Theirs: the pull: the funnel's two sides narrowed, and the scan started
// again from each corner.
// Ours: C, binary64, every portal the apex lies on passed over, the
// portals, off-mesh links, and the weighing of costs.
// Their license is in LICENSES/Zlib-recastnavigation.txt.

#include "funnel.h"

#include "invariant.h"
#include "navmesh.h"
#include "query.h"

#include "maul-nav/base.h"
#include "maul-nav/navmesh.h"
#include "maul-nav/query.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// The golden-section steps that place a point between two runs on its
// portal, and the most sweeps over those points: 40 steps narrow a portal
// to 0.618^40 of its length, under 1e-8; each sweep lowers the cost or
// keeps it, and the sweeps stop once none moves a point WEIGH_SETTLED
// meters or more on the ground.
#define WEIGH_STEPS   40
#define WEIGH_SWEEPS  16
#define WEIGH_SETTLED 1e-6

// Writes the polygons from the start to node last into the corridor.
int32_t mnavPathPolygons(mnavQuery* query, const mnavNavmesh* navmesh, int32_t last)
{
    int32_t count = 0;
    // Nodes in one polygon are one visit, except across an off-mesh link:
    // a link landing on the polygon it took off from leaves it and comes
    // back, two visits the corridor keeps apart.
    bool crossed = false;
    for (int32_t n = last; n != MNAV_NO_NODE; n = query->nodes[n].parent)
    {
        const mnavSearchNode* node = &query->nodes[n];
        mnavPolygonId id = {(uint32_t)node->slot + 1, navmesh->slots[node->slot].generation,
                            (uint32_t)node->polygon};
        const mnavPolygonId* previous = count > 0 ? &query->corridor[count - 1] : nullptr;
        if (previous == nullptr || crossed || previous->slot != id.slot ||
            previous->polygon != id.polygon)
        {
            // A node is a visit, so the corridor fits the node limit.
            MNAV_ASSERT(count < query->limits.nodes);
            query->corridor[count++] = id;
        }
        crossed = node->tag == MNAV_TAG_OFFMESH;
    }
    for (int32_t i = 0; i < count / 2; ++i)
    {
        mnavPolygonId swap = query->corridor[i];
        query->corridor[i] = query->corridor[count - 1 - i];
        query->corridor[count - 1 - i] = swap;
    }
    return count;
}

const mnavQueryFilter* mnavWeighing(const mnavQueryFilter* filter)
{
    return filter == nullptr || filter->pullByLength ? nullptr : filter;
}

float mnavPortalCost(const mnavNavmesh* navmesh, const mnavQueryFilter* filter, mnavPolygonId id)
{
    if (filter == nullptr)
    {
        return 0.0f;
    }
    const mnavTile* tile = nullptr;
    return filter->costs[mnavPolygonOf(navmesh, id, &tile)->area];
}

// Writes the portals from the start point to node last, and the end point
// or, short of it, the point the search stood at on the last portal as a
// portal of one point; each with the cost per meter of the polygon it
// leads into, under a filter that weighs costs. varied receives whether
// those costs differ.
static int32_t Portals(mnavQuery* query, const mnavNavmesh* navmesh, int32_t last,
                       const mnavQueryFilter* filter, bool* varied)
{
    int32_t count = 0;
    float seen = -1.0f;
    *varied = false;
    for (int32_t n = last; n != MNAV_NO_NODE; n = query->nodes[n].parent)
    {
        // A portal's ends are in the order of the polygon walked out of,
        // whose inside lies to the right of each edge: the first end is on
        // the walker's left. An off-mesh link gives its takeoff point, then
        // its landing point; written backward here.
        const mnavSearchNode* node = &query->nodes[n];
        float cost =
            filter != nullptr
                ? filter->costs[navmesh->slots[node->slot].tile->mesh.polygons[node->polygon].area]
                : 0.0f;
        *varied = *varied || (seen >= 0.0f && cost != seen);
        seen = cost;
        // Two portals a node at most, and room for the end's.
        MNAV_ASSERT(count + 2 < 2 * query->limits.nodes + 1);
        if (node->tag == MNAV_TAG_OFFMESH)
        {
            query->portals[count++] = (mnavPortal){node->b, node->b, -1, cost};
            query->portals[count++] = (mnavPortal){node->a, node->a, node->low, cost};
            continue;
        }
        query->portals[count++] = (mnavPortal){node->a, node->b, -1, cost};
    }
    for (int32_t i = 0; i < count / 2; ++i)
    {
        mnavPortal swap = query->portals[i];
        query->portals[i] = query->portals[count - 1 - i];
        query->portals[count - 1 - i] = swap;
    }
    const mnavSearchNode* node = &query->nodes[last];
    if (node->tag != MNAV_TAG_END)
    {
        MNAV_ASSERT(count < 2 * query->limits.nodes + 1);
        query->portals[count++] = (mnavPortal){node->at, node->at, -1, 0.0f};
    }
    return count;
}

// Twice the signed area of triangle abc on the ground: positive when c lies
// to the left of the way from a to b.
static double Area2(mnavPos3 a, mnavPos3 b, mnavPos3 c)
{
    return (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x);
}

MNAV_NODISCARD static bool Same(mnavPos3 a, mnavPos3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static double Distance(mnavPos3 a, mnavPos3 b)
{
    double dx = b.x - a.x;
    double dy = b.y - a.y;
    double dz = b.z - a.z;
    return sqrt(dx * dx + dy * dy + dz * dz);
}

static void Push(mnavQuery* query, int32_t* count, mnavPos3 p)
{
    if (*count == 0 || !Same(query->points[*count - 1], p))
    {
        // A point a portal at most, and the portals fit their buffer.
        MNAV_ASSERT(*count < 2 * query->limits.nodes + 1);
        query->points[(*count)++] = p;
    }
}

// The funnel: its apex and two sides, each with the portal it came from.
typedef struct Funnel
{
    mnavPos3 apex;
    mnavPos3 left;
    mnavPos3 right;
    int32_t apexAt;
    int32_t leftAt;
    int32_t rightAt;
} Funnel;

// Whether a point lies on a portal, within a millimeter on the ground.
MNAV_NODISCARD static bool OnPortal(mnavPos3 p, const mnavPortal* portal)
{
    double dx = portal->right.x - portal->left.x;
    double dz = portal->right.z - portal->left.z;
    double length2 = dx * dx + dz * dz;
    double t =
        length2 > 0.0 ? ((p.x - portal->left.x) * dx + (p.z - portal->left.z) * dz) / length2 : 0.0;
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    double ex = portal->left.x + dx * t - p.x;
    double ez = portal->left.z + dz * t - p.z;
    return ex * ex + ez * ez < 1e-6;
}

// Makes a side's point the funnel's new apex, a corner of the path.
static void Corner(mnavQuery* query, int32_t* count, Funnel* f, mnavPos3 p, int32_t at)
{
    // A corner lies past the apex, so the scan that restarts from it ends.
    MNAV_ASSERT(at > f->apexAt);
    Push(query, count, p);
    *f = (Funnel){p, p, p, at, at, at};
}

// Pulls portals first to last tight into the points from count on, the
// first and the last each a portal of one point: a portal end on or inside
// a side of the funnel narrows it; one on or past the other side makes
// that side's point a corner, and the scan goes on from there. The first
// point is always kept: the start or a landing point. A portal the apex
// lies on, as at a seam or a vertex, is crossed already and constrains
// nothing: it is passed over, as Detour passes over the first when the
// start lies on it. Returns the points written so far.
static int32_t Pull(mnavQuery* query, int32_t first, int32_t last, int32_t count)
{
    const mnavPortal* p = query->portals;
    MNAV_ASSERT(count < 2 * query->limits.nodes + 1);
    query->points[count++] = p[first].left;
    Funnel f = {p[first].left, p[first].left, p[first].right, first, first, first};
    for (int32_t i = first + 1; i <= last; ++i)
    {
        if (OnPortal(f.apex, &p[i]))
        {
            continue;
        }
        if (Area2(f.apex, f.right, p[i].right) >= 0.0)
        {
            if (!Same(f.apex, f.right) && Area2(f.apex, f.left, p[i].right) >= 0.0)
            {
                Corner(query, &count, &f, f.left, f.leftAt);
                i = f.apexAt;
                continue;
            }
            f.right = p[i].right;
            f.rightAt = i;
        }
        if (Area2(f.apex, f.left, p[i].left) <= 0.0)
        {
            if (!Same(f.apex, f.left) && Area2(f.apex, f.right, p[i].left) <= 0.0)
            {
                Corner(query, &count, &f, f.right, f.rightAt);
                i = f.apexAt;
                continue;
            }
            f.left = p[i].left;
            f.leftAt = i;
        }
    }
    Push(query, &count, p[last].left);
    return count;
}

// The point a fraction t of the way along a portal from its left end.
static mnavPos3 PinAt(const mnavPortal* portal, double t)
{
    return (mnavPos3){portal->left.x + t * (portal->right.x - portal->left.x),
                      portal->left.y + t * (portal->right.y - portal->left.y),
                      portal->left.z + t * (portal->right.z - portal->left.z)};
}

// The fraction of the way along a portal, on the ground, of the point on
// it nearest p.
static double FractionOf(const mnavPortal* portal, mnavPos3 p)
{
    double dx = portal->right.x - portal->left.x;
    double dz = portal->right.z - portal->left.z;
    double length2 = dx * dx + dz * dz;
    double t =
        length2 > 0.0 ? ((p.x - portal->left.x) * dx + (p.z - portal->left.z) * dz) / length2 : 0.0;
    return t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
}

mnavPos3 mnavCrossing(const mnavPos3* points, int32_t count, const mnavPortal* portal,
                      int32_t* corner)
{
    const double eps = 1e-9;
    double rx = portal->right.x - portal->left.x;
    double rz = portal->right.z - portal->left.z;
    for (int32_t c = *corner; c + 1 < count; ++c)
    {
        mnavPos3 a = points[c];
        mnavPos3 b = points[c + 1];
        double sx = b.x - a.x;
        double sz = b.z - a.z;
        double qx = portal->left.x - a.x;
        double qz = portal->left.z - a.z;
        double denominator = sx * rz - sz * rx;
        double reach = rx * rx + rz * rz;
        if (fabs(denominator) <= eps * (sx * sx + sz * sz + reach))
        {
            // Along the portal's line: crossed where the segment starts,
            // when that is on the portal, within its ends.
            double side = qx * rz - qz * rx;
            double w = reach > 0.0 ? -(qx * rx + qz * rz) / reach : 0.0;
            if (side * side <= 1e-6 * reach && w >= -eps && w <= 1.0 + eps)
            {
                *corner = c;
                return a;
            }
            continue;
        }
        double t = (qx * rz - qz * rx) / denominator;
        double u = (qx * sz - qz * sx) / denominator;
        if (t >= -eps && t <= 1.0 + eps && u >= -eps && u <= 1.0 + eps)
        {
            t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
            *corner = c;
            return (mnavPos3){a.x + t * sx, a.y + t * (b.y - a.y), a.z + t * sz};
        }
    }
    return points[*corner];
}

// The pins: for the k-th portal of a stretch where the cost per meter
// changes, the fraction of the way along it the straight path crosses.
// They are kept in the context's corridor memory, free while a straight
// path is pulled: a corridor changes cost fewer times than it has
// polygons, at most the node limit, and a polygon id's 12 bytes hold a
// pin's 8.
static double PinOf(const mnavQuery* query, int32_t k)
{
#if MNAV_INVARIANTS
    // Pin k fits the corridor memory.
    size_t room = (size_t)query->limits.nodes * sizeof(mnavPolygonId);
    MNAV_ASSERT(k >= 0 && (size_t)(k + 1) * sizeof(double) <= room);
#endif
    double t = 0.0;
    memcpy(&t, (const unsigned char*)query->corridor + (size_t)k * sizeof(double), sizeof(t));
    return t;
}

static void SetPin(mnavQuery* query, int32_t k, double t)
{
#if MNAV_INVARIANTS
    // Pin k fits the corridor memory.
    size_t room = (size_t)query->limits.nodes * sizeof(mnavPolygonId);
    MNAV_ASSERT(k >= 0 && (size_t)(k + 1) * sizeof(double) <= room);
#endif
    memcpy((unsigned char*)query->corridor + (size_t)k * sizeof(double), &t, sizeof(t));
}

// Where a run starts or ends at portal i, the k-th change of cost: the
// stretch's first or last point, or the pin on the portal.
static mnavPos3 RunEnd(const mnavQuery* query, int32_t first, int32_t last, int32_t i, int32_t k)
{
    const mnavPortal* p = query->portals;
    return i == first || i == last ? p[i].left : PinAt(&p[i], PinOf(query, k));
}

// What a run from portal from to portal to costs, pulled tight from start
// to end, at the cost per meter of portal from: pulled into the points from
// scratch on, which the stretch's own points overwrite later. The two
// points stand in for the run's end portals while it is pulled, as portals
// of one point.
static double RunCost(mnavQuery* query, int32_t from, int32_t to, mnavPos3 start, mnavPos3 end,
                      int32_t scratch)
{
    mnavPortal* p = query->portals;
    mnavPortal keptFrom = p[from];
    mnavPortal keptTo = p[to];
    p[from].left = start;
    p[from].right = start;
    p[to].left = end;
    p[to].right = end;
    int32_t count = Pull(query, from, to, scratch);
    p[from] = keptFrom;
    p[to] = keptTo;
    double length = 0.0;
    for (int32_t i = scratch; i + 1 < count; ++i)
    {
        length += Distance(query->points[i], query->points[i + 1]);
    }
    return (double)keptFrom.cost * length;
}

// The next portal after i up to last where the cost per meter changes, or
// last.
static int32_t NextChange(const mnavPortal* p, int32_t i, int32_t last)
{
    int32_t j = i + 1;
    while (j < last && p[j].cost == p[j - 1].cost)
    {
        ++j;
    }
    return j;
}

// What the two runs from portal a to portal c cost, crossing portal b a
// fraction t of the way along it.
static double Across(mnavQuery* query, int32_t a, int32_t b, int32_t c, mnavPos3 start,
                     mnavPos3 end, double t, int32_t scratch)
{
    mnavPos3 pin = PinAt(&query->portals[b], t);
    return RunCost(query, a, b, start, pin, scratch) + RunCost(query, b, c, pin, end, scratch);
}

// The point between two runs on portal b, the k-th change of cost, from
// portal a to portal c, that costs least with its neighbours kept: the
// cost of the two runs is convex along the portal, and a golden-section
// search narrows it. The pin moves only when the cost falls; returns how
// far it moved on the ground.
static double Place(mnavQuery* query, int32_t first, int32_t last, int32_t a, int32_t b, int32_t c,
                    int32_t k, int32_t scratch)
{
    const double r = 0.6180339887498949;
    mnavPos3 start = RunEnd(query, first, last, a, k - 1);
    mnavPos3 end = RunEnd(query, first, last, c, k + 1);
    double pin = PinOf(query, k);
    double kept = Across(query, a, b, c, start, end, pin, scratch);
    double lo = 0.0;
    double hi = 1.0;
    double x1 = hi - r * (hi - lo);
    double x2 = lo + r * (hi - lo);
    double f1 = Across(query, a, b, c, start, end, x1, scratch);
    double f2 = Across(query, a, b, c, start, end, x2, scratch);
    for (int32_t step = 0; step < WEIGH_STEPS; ++step)
    {
        if (f1 <= f2)
        {
            hi = x2;
            x2 = x1;
            f2 = f1;
            x1 = hi - r * (hi - lo);
            f1 = Across(query, a, b, c, start, end, x1, scratch);
        }
        else
        {
            lo = x1;
            x1 = x2;
            f1 = f2;
            x2 = lo + r * (hi - lo);
            f2 = Across(query, a, b, c, start, end, x2, scratch);
        }
    }
    double best = f1 <= f2 ? f1 : f2;
    if (!(best < kept))
    {
        return 0.0;
    }
    const mnavPortal* portal = &query->portals[b];
    double t = f1 <= f2 ? x1 : x2;
    SetPin(query, k, t);
    return fabs(t - pin) *
           sqrt((portal->right.x - portal->left.x) * (portal->right.x - portal->left.x) +
                (portal->right.z - portal->left.z) * (portal->right.z - portal->left.z));
}

// Pulls a stretch, portals first to last, tight: in one run when its cost
// per meter never changes; otherwise run by run, each pulled tight between
// points on the portals where the cost changes, those points placed where
// the way costs least. They start where the plain pull crosses those
// portals, so the way never costs more than the plain pull's.
static int32_t PullStretch(mnavQuery* query, int32_t first, int32_t last, int32_t count, bool weigh)
{
    mnavPortal* p = query->portals;
    int32_t plain = Pull(query, first, last, count);
    if (!weigh || NextChange(p, first, last) == last)
    {
        return plain;
    }
    int32_t corner = count;
    int32_t k = 0;
    for (int32_t b = NextChange(p, first, last); b < last; b = NextChange(p, b, last), ++k)
    {
        SetPin(query, k, FractionOf(&p[b], mnavCrossing(query->points, plain, &p[b], &corner)));
    }
    double moved = WEIGH_SETTLED;
    for (int32_t sweep = 0; sweep < WEIGH_SWEEPS && moved >= WEIGH_SETTLED; ++sweep)
    {
        moved = 0.0;
        int32_t a = first;
        k = 0;
        for (int32_t b = NextChange(p, first, last); b < last; ++k)
        {
            int32_t c = NextChange(p, b, last);
            double step = Place(query, first, last, a, b, c, k, count);
            moved = step > moved ? step : moved;
            a = b;
            b = c;
        }
    }
    // Each pin stands in for its portal, a portal of one point the path
    // passes through, pulled tight between them.
    k = 0;
    for (int32_t b = NextChange(p, first, last); b < last; b = NextChange(p, b, last), ++k)
    {
        p[b].left = PinAt(&p[b], PinOf(query, k));
        p[b].right = p[b].left;
    }
    return Pull(query, first, last, count);
}

// The straight path, stretch by stretch between off-mesh links: each
// stretch ends at a takeoff point, the next begins at its landing point.
int32_t mnavStraighten(mnavQuery* query, const mnavNavmesh* navmesh, int32_t last,
                       const mnavQueryFilter* filter, int32_t* linkCount)
{
    bool varied = false;
    int32_t portals = Portals(query, navmesh, last, filter, &varied);
    return mnavPullPortals(query, navmesh, portals, varied, linkCount);
}

int32_t mnavPullPortals(mnavQuery* query, const mnavNavmesh* navmesh, int32_t portals, bool weigh,
                        int32_t* linkCount)
{
    int32_t count = 0;
    int32_t first = 0;
    *linkCount = 0;
    for (int32_t i = 0; i < portals; ++i)
    {
        int32_t crossed = query->portals[i].link;
        if (crossed < 0 && i + 1 < portals)
        {
            continue;
        }
        count = PullStretch(query, first, i, count, weigh);
        first = i + 1;
        if (crossed >= 0)
        {
            // An edge link's crossing is reported as the link its id names.
            const mnavOffLink* link = &navmesh->links[navmesh->links[crossed / 2].parent];
            MNAV_ASSERT(*linkCount < query->limits.nodes);
            query->links[(*linkCount)++] =
                (mnavPathLink){{(uint32_t)navmesh->links[crossed / 2].parent + 1, link->generation},
                               link->def.kind,
                               count - 1};
        }
    }
    return count;
}
