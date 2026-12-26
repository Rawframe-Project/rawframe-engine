// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The path search: A* over portals, with named limits.

#include "allocator.h"
#include "fpenv.h"
#include "funnel.h"
#include "invariant.h"
#include "navmesh.h"
#include "offmesh.h"
#include "outputs.h"
#include "polymesh.h"
#include "query.h"
#include "query_filter.h"
#include "raster.h"

#include "maul-nav/base.h"
#include "maul-nav/navmesh.h"
#include "maul-nav/query.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

// Whether entry a leaves the open list before entry b: the lower total,
// then the node made first.
MNAV_NODISCARD static bool Sooner(mnavHeapEntry a, mnavHeapEntry b)
{
    return a.total != b.total ? a.total < b.total : a.node < b.node;
}

// The heap entry of node n: its total, cost and heuristic summed.
static mnavHeapEntry EntryOf(const mnavQuery* query, int32_t n)
{
    return (mnavHeapEntry){query->nodes[n].cost + query->nodes[n].remaining, n};
}

static void Place(mnavQuery* query, int32_t at, mnavHeapEntry e)
{
    query->heap[at] = e;
    query->nodes[e.node].heap = at;
}

static void SiftUp(mnavQuery* query, int32_t at)
{
    mnavHeapEntry e = query->heap[at];
    while (at > 0 && Sooner(e, query->heap[(at - 1) / 2]))
    {
        Place(query, at, query->heap[(at - 1) / 2]);
        at = (at - 1) / 2;
    }
    Place(query, at, e);
}

// Moves entry e down from slot at to where it belongs.
static void SiftDown(mnavQuery* query, int32_t at, mnavHeapEntry e)
{
    while (true)
    {
        int32_t child = 2 * at + 1;
        if (child >= query->heapCount)
        {
            break;
        }
        if (child + 1 < query->heapCount && Sooner(query->heap[child + 1], query->heap[child]))
        {
            child += 1;
        }
        if (!Sooner(query->heap[child], e))
        {
            break;
        }
        Place(query, at, query->heap[child]);
        at = child;
    }
    Place(query, at, e);
}

// Checks the heap's order around slot at: its parent leaves no later, and
// neither child sooner.
static void CheckHeapAt(const mnavQuery* query, int32_t at)
{
    MNAV_ASSERT(at == 0 || !Sooner(query->heap[at], query->heap[(at - 1) / 2]));
    for (int32_t child = 2 * at + 1; child <= 2 * at + 2 && child < query->heapCount; ++child)
    {
        MNAV_ASSERT(!Sooner(query->heap[child], query->heap[at]));
    }
    (void)query;
    (void)at;
}

// Puts open node n where its new total belongs. Its point may have moved,
// so the total may rise as well as fall.
static void Resift(mnavQuery* query, int32_t n)
{
    int32_t at = query->nodes[n].heap;
    mnavHeapEntry e = EntryOf(query, n);
    bool rose = Sooner(query->heap[at], e);
    query->heap[at] = e;
    if (rose)
    {
        SiftDown(query, at, e);
    }
    else
    {
        SiftUp(query, at);
    }
    if (MNAV_INVARIANTS)
    {
        CheckHeapAt(query, query->nodes[n].heap);
    }
}

static int32_t Pop(mnavQuery* query)
{
    MNAV_ASSERT(query->heapCount > 0);
    int32_t top = query->heap[0].node;
    MNAV_ASSERT(query->nodes[top].heap == 0);
    query->nodes[top].heap = MNAV_NO_NODE;
    mnavHeapEntry last = query->heap[--query->heapCount];
    if (query->heapCount > 0)
    {
        SiftDown(query, 0, last);
    }
    return top;
}

void mnavPushNode(mnavQuery* query, int32_t n)
{
    // Each node made enters the open list once, and the nodes made are at
    // most the limit, which is the open list's room.
    MNAV_ASSERT(n >= 0 && n < query->nodeCount && query->heapCount < query->limits.nodes);
    query->heap[query->heapCount] = EntryOf(query, n);
    SiftUp(query, query->heapCount++);
}

int32_t mnavPopNode(mnavQuery* query)
{
    return Pop(query);
}

// One search: the end it heads for and what stopped ways on.

static double Distance(mnavPos3 a, mnavPos3 b)
{
    double dx = a.x - b.x;
    double dy = a.y - b.y;
    double dz = a.z - b.z;
    return sqrt(dx * dx + dy * dy + dz * dz);
}

static mnavPos3 Midpoint(mnavPos3 a, mnavPos3 b)
{
    return (mnavPos3){(a.x + b.x) * 0.5, (a.y + b.y) * 0.5, (a.z + b.z) * 0.5};
}

// Where a node stands on portal ab, seen from its parent's point p: the
// point of the portal on the shortest way on the ground from p through it
// to the end point e, a straight line, or folded at the portal when both
// lie on one side, held to the portal's ends; its height is the portal's
// there.
static mnavPos3 Toward(mnavPos3 p, mnavPos3 a, mnavPos3 b, mnavPos3 e)
{
    double dx = b.x - a.x;
    double dz = b.z - a.z;
    double span = dx * dx + dz * dz;
    if (span == 0.0)
    {
        return a;
    }
    // Sides of p and e against the portal's line, and e folded over it to
    // p's other side when they share one.
    double sp = dx * (p.z - a.z) - dz * (p.x - a.x);
    double se = dx * (e.z - a.z) - dz * (e.x - a.x);
    double ex = e.x;
    double ez = e.z;
    if ((sp > 0.0 && se > 0.0) || (sp < 0.0 && se < 0.0))
    {
        ex += 2.0 * se / span * dz;
        ez -= 2.0 * se / span * dx;
    }
    double wx = ex - p.x;
    double wz = ez - p.z;
    double across = wx * dz - wz * dx;
    double t = 0.5;
    if (across != 0.0)
    {
        t = (wx * (p.z - a.z) - wz * (p.x - a.x)) / across;
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    }
    return (mnavPos3){a.x + t * dx, a.y + t * (b.y - a.y), a.z + t * dz};
}

// The distance from a to b in L1, which is never less than in L2.
static double Taxicab(mnavPos3 a, mnavPos3 b)
{
    return fabs(a.x - b.x) + fabs(a.y - b.y) + fabs(a.z - b.z);
}

// What names a node: the polygon entered, its slot, the portal's tag and
// the link's start along the side. Only these four, so that a key costs
// no more to make than they do.
typedef struct Key
{
    int32_t slot;
    int32_t polygon;
    int32_t tag;
    int32_t low;
} Key;

// Whether a way from parent through portal ab to node n, of key, can
// change nothing: a closed node is final, so a way to it matters only when
// the limit cuts it. Across an edge the node stands on the portal, and the
// longest way leads through one of its ends, since the sum of two distances
// is convex: none is cut when its L1 length, with room to round, is within.
MNAV_NODISCARD static bool Settled(const mnavSearch* s, const mnavSearchNode* parent,
                                   const Key* key, int32_t n, mnavPos3 a, mnavPos3 b)
{
    if (n == MNAV_NO_NODE || s->query->nodes[n].heap != MNAV_NO_NODE ||
        key->tag >= MNAV_TAG_OFFMESH)
    {
        return false;
    }
    double throughA = Taxicab(parent->at, a) + Taxicab(a, s->end);
    double throughB = Taxicab(parent->at, b) + Taxicab(b, s->end);
    double most = parent->length + (throughA > throughB ? throughA : throughB);
    return s->tooLong || most * (1.0 + 1e-6) + 1e-3 <= s->limit;
}

// Opens the node behind a portal from node from, or, when this way is
// cheaper, lowers its cost and moves it to this way's point; closed nodes
// are final. crossed is node from's polygon and entered key's, which the
// callers hold.
static void Open(mnavSearch* s, int32_t from, const mnavPolygon* crossed, const Key* key,
                 const mnavPolygon* entered, mnavPos3 a, mnavPos3 b, double linkCost)
{
    mnavQuery* query = s->query;
    bool outside = mnavOutsideCluster(s, key->slot);
    if (outside && !s->beyond)
    {
        return;
    }
    const mnavSearchNode* parent = &query->nodes[from];
    uint32_t cell = mnavFindNode(query, key->slot, key->polygon, key->tag, key->low);
    int32_t n = query->table[cell];
    if (Settled(s, parent, key, n, a, b))
    {
        return;
    }
    bool offMesh = key->tag == MNAV_TAG_OFFMESH;
    // Where the walk in the parent's polygon goes, and where the node
    // stands: a portal's point toward the end, or its midpoint in a search
    // with no end; the end point; or an off-mesh link's takeoff and landing
    // points.
    mnavPos3 via = key->tag == MNAV_TAG_END ? s->end
                   : offMesh                ? a
                   : s->toward              ? Toward(parent->at, a, b, s->end)
                                            : Midpoint(a, b);
    mnavPos3 at = offMesh ? b : via;
    // The walk lies in the parent's polygon, crossed, which is convex.
    double step = Distance(parent->at, via);
    double span = offMesh ? Distance(a, b) : 0.0;
    // A backward search walks the way from its end: the agent steps from
    // the polygon opened into the parent's, and pays to enter that. A node
    // opened beyond its cluster stands for a transition into the cluster,
    // whose edge pays to enter the crossing polygon: the join leaves it.
    double enter = !s->backward ? mnavEnterCost(s->filter, crossed->area, entered->area)
                   : outside    ? 0.0
                                : mnavEnterCost(s->filter, entered->area, crossed->area);
    double cost = parent->cost + step * (double)s->filter->costs[crossed->area] + linkCost + enter;
    // Area, link and entering costs are positive or 0, so no step lowers
    // it.
    MNAV_ASSERT(cost >= parent->cost);
    double length = parent->length + step + span;
    double toEnd = key->tag == MNAV_TAG_END ? 0.0 : Distance(at, s->end);
    if (length + toEnd > s->limit)
    {
        s->tooLong = true;
        return;
    }
    if (n != MNAV_NO_NODE)
    {
        mnavSearchNode* node = &query->nodes[n];
        MNAV_ASSERT(node->heap == MNAV_NO_NODE || query->heap[node->heap].node == n);
        if (node->heap != MNAV_NO_NODE && cost < node->cost)
        {
            node->at = at;
            node->remaining = toEnd * s->cheapest;
            node->cost = cost;
            node->length = length;
            node->parent = from;
            Resift(query, n);
        }
        return;
    }
    if (query->nodeCount == s->nodeLimit)
    {
        s->outOfNodes = true;
        return;
    }
    n = query->nodeCount++;
    query->nodes[n] = (mnavSearchNode){
        a,        b,        at,   cost,        length, toEnd * s->cheapest, key->slot, key->polygon,
        key->tag, key->low, from, MNAV_NO_NODE};
    query->table[cell] = n;
    query->nodeCells[n] = cell;
    mnavPushNode(query, n);
}

// Opens the polygon across an inner edge j of node n's polygon.
static void ExpandInner(mnavSearch* s, int32_t n, const mnavTile* tile, const mnavFrame* f,
                        int32_t j)
{
    const mnavSearchNode* node = &s->query->nodes[n];
    const mnavPolygon* polygon = &tile->mesh.polygons[node->polygon];
    int32_t next = polygon->neighbors[j];
    uint16_t from = polygon->vertices[j];
    uint16_t to = polygon->vertices[(j + 1) % polygon->count];
    const mnavPolygon* other = &tile->mesh.polygons[next];
    if (!mnavIncludes(s->filter, other->area))
    {
        return;
    }
    // A neighbor runs the edge back, which the tile's loader checks and
    // notes.
    int32_t back = tile->mesh.backs[node->polygon * MNAV_POLYGON_VERTICES + j];
    MNAV_ASSERT(back < other->count && other->vertices[back] == to &&
                other->vertices[(back + 1) % other->count] == from);
    Key key = {.slot = node->slot, .polygon = next, .tag = back, .low = 0};
    Open(s, n, polygon, &key, other, mnavVertexWorld(f, &tile->mesh.vertices[from]),
         mnavVertexWorld(f, &tile->mesh.vertices[to]), 0.0);
}

// The point of edge ab whose coordinate along a tile side is u.
static mnavPos3 AlongSide(mnavPos3 a, mnavPos3 b, double au, double bu, double u)
{
    double t = (u - au) / (bu - au);
    return (mnavPos3){a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z)};
}

// Opens the polygons the tile links of edge j of node n's polygon reach,
// or notes that no tile is loaded across it.
static void ExpandSide(mnavSearch* s, int32_t n, const mnavTile* tile, const mnavFrame* f,
                       int32_t j)
{
    const mnavSearchNode* node = &s->query->nodes[n];
    const mnavSlot* slot = &s->navmesh->slots[node->slot];
    const mnavPolygon* polygon = &tile->mesh.polygons[node->polygon];
    int32_t side = polygon->sides[j];
    int32_t x = slot->x;
    int32_t z = slot->z;
    int32_t facing = 0;
    int32_t across = -1;
    mnavAcross(side, &x, &z, &facing);
    // A link reaches only a loaded tile, so the tile across is looked up
    // only for an edge without one.
    int32_t linked = tile->firstLink[node->polygon];
    int32_t endLink = tile->firstLink[node->polygon + 1];
    while (linked < endLink && tile->links[linked].edge != j)
    {
        ++linked;
    }
    if (linked == endLink && mnavTileAt(s->navmesh, x, z, &across) == nullptr)
    {
        s->notLoaded = true;
        return;
    }
    const mnavMeshVertex* va = &tile->mesh.vertices[polygon->vertices[j]];
    const mnavMeshVertex* vb = &tile->mesh.vertices[polygon->vertices[(j + 1) % polygon->count]];
    bool alongZ = side == 1 || side == 3;
    double au = alongZ ? va->z : va->x;
    double bu = alongZ ? vb->z : vb->x;
    mnavPos3 a = mnavVertexWorld(f, va);
    mnavPos3 b = mnavVertexWorld(f, vb);
    for (int32_t l = linked; l < endLink; ++l)
    {
        const mnavLink* link = &tile->links[l];
        bool back = node->tag == MNAV_TAG_LINK + side && node->low == link->low;
        const mnavTile* beyond = s->navmesh->slots[link->target.slot - 1].tile;
        const mnavPolygon* entered = &beyond->mesh.polygons[link->target.polygon];
        if (link->edge != j || back || !mnavIncludes(s->filter, entered->area))
        {
            continue;
        }
        // The overlap's ends in the edge's own direction.
        bool rising = bu > au;
        mnavPos3 first = AlongSide(a, b, au, bu, rising ? link->low : link->high);
        mnavPos3 second = AlongSide(a, b, au, bu, rising ? link->high : link->low);
        Key key = {.slot = (int32_t)link->target.slot - 1,
                   .polygon = (int32_t)link->target.polygon,
                   .tag = MNAV_TAG_LINK + facing,
                   .low = link->low};
        Open(s, n, polygon, &key, entered, first, second, 0.0);
    }
}

// Opens the polygons the off-mesh links landing on node n's polygon take
// off from, as if crossed backward: from the landing point to the takeoff
// point, at the link's cost.
static void ExpandArrivals(mnavSearch* s, int32_t n, const mnavPolygon* polygon)
{
    const mnavNavmesh* navmesh = s->navmesh;
    if (navmesh->arrivalCount == 0)
    {
        return;
    }
    const mnavSearchNode* node = &s->query->nodes[n];
    int32_t first = 0;
    int32_t count = mnavAttachmentsTo(navmesh, node->slot, node->polygon, &first);
    for (int32_t i = first; i < first + count; ++i)
    {
        mnavAttachment arrival = mnavAttachmentOf(navmesh->arrivals[i]);
        const mnavOffLink* link = &navmesh->links[arrival.link];
        const mnavLinkState* state = &link->state;
        mnavPolygonId takeoff = arrival.reverse ? state->endPolygon : state->startPolygon;
        const mnavPolygon* entered =
            &navmesh->slots[takeoff.slot - 1].tile->mesh.polygons[takeoff.polygon];
        if (!mnavCrosses(s->filter, link->def.kind) || !mnavIncludes(s->filter, entered->area))
        {
            continue;
        }
        Key key = {.slot = (int32_t)takeoff.slot - 1,
                   .polygon = (int32_t)takeoff.polygon,
                   .tag = MNAV_TAG_OFFMESH,
                   .low = arrival.link * 2 + (arrival.reverse ? 1 : 0)};
        mnavPos3 landing = arrival.reverse ? state->start : state->end;
        mnavPos3 from = arrival.reverse ? state->end : state->start;
        Open(s, n, polygon, &key, entered, landing, from,
             mnavLinkCost(s->filter, link->def.kind, link->def.cost));
    }
}

// Opens the polygons the off-mesh links leaving node n's polygon land on,
// for the kinds and areas the filter includes; a backward search takes
// those landing on it instead.
static void ExpandOffMesh(mnavSearch* s, int32_t n, const mnavPolygon* polygon)
{
    if (s->backward)
    {
        ExpandArrivals(s, n, polygon);
        return;
    }
    const mnavNavmesh* navmesh = s->navmesh;
    if (navmesh->attachmentCount == 0)
    {
        return;
    }
    const mnavSearchNode* node = &s->query->nodes[n];
    int32_t first = 0;
    int32_t count = mnavAttachmentsFrom(navmesh, node->slot, node->polygon, &first);
    for (int32_t i = first; i < first + count; ++i)
    {
        mnavAttachment attachment = mnavAttachmentOf(navmesh->attachments[i]);
        const mnavOffLink* link = &navmesh->links[attachment.link];
        const mnavLinkState* state = &link->state;
        mnavPolygonId landing = attachment.reverse ? state->startPolygon : state->endPolygon;
        const mnavPolygon* entered =
            &navmesh->slots[landing.slot - 1].tile->mesh.polygons[landing.polygon];
        if (!mnavCrosses(s->filter, link->def.kind) || !mnavIncludes(s->filter, entered->area))
        {
            continue;
        }
        Key key = {.slot = (int32_t)landing.slot - 1,
                   .polygon = (int32_t)landing.polygon,
                   .tag = MNAV_TAG_OFFMESH,
                   .low = attachment.link * 2 + (attachment.reverse ? 1 : 0)};
        Open(s, n, polygon, &key, entered, attachment.reverse ? state->end : state->start,
             attachment.reverse ? state->start : state->end,
             mnavLinkCost(s->filter, link->def.kind, link->def.cost));
    }
}

static void Expand(mnavSearch* s, int32_t n)
{
    const mnavSearchNode* node = &s->query->nodes[n];
    const mnavTile* tile = s->navmesh->slots[node->slot].tile;
    const mnavPolygon* polygon = &tile->mesh.polygons[node->polygon];
    if (node->slot == s->endSlot && node->polygon == s->endPolygon)
    {
        Key key = {.slot = node->slot, .polygon = node->polygon, .tag = MNAV_TAG_END, .low = 0};
        Open(s, n, polygon, &key, polygon, s->end, s->end, 0.0);
    }
    // mnavSearchNode pointers stay valid as nodes are added: the array never moves.
    // The edge the node came in through leads only back.
    const mnavFrame* f = &tile->frame;
    for (int32_t j = 0; j < polygon->count; ++j)
    {
        bool inner = polygon->neighbors[j] != MNAV_NO_INDEX;
        if (inner && j != node->tag)
        {
            ExpandInner(s, n, tile, f, j);
        }
        if (!inner && polygon->sides[j] != 0)
        {
            ExpandSide(s, n, tile, f, j);
        }
    }
    ExpandOffMesh(s, n, polygon);
}

MNAV_NODISCARD static bool FinitePoint(mnavPos3 p)
{
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}

// Whether node a lies nearer the end than node b: less still to go, then
// the lower cost, then made first.
MNAV_NODISCARD static bool Nearer(const mnavQuery* query, int32_t a, int32_t b)
{
    const mnavSearchNode* na = &query->nodes[a];
    const mnavSearchNode* nb = &query->nodes[b];
    if (na->remaining != nb->remaining)
    {
        return na->remaining < nb->remaining;
    }
    return na->cost != nb->cost ? na->cost < nb->cost : a < b;
}

// The heuristic's scale: the cheapest included area's cost, or less for
// a kind of link the filter crosses that costs less per meter, its
// cheapest link's cost per meter times the kind's factor.
double mnavHeuristicScale(const mnavNavmesh* navmesh, const mnavQueryFilter* filter)
{
    double scale = mnavCheapest(filter);
    // Only the kinds the navmesh has links of and the filter crosses.
    uint64_t kinds = navmesh->linkKinds & filter->kinds;
    for (int32_t k = 0; kinds != 0 && k < MNAV_LINK_KINDS; ++k)
    {
        double perMeter = navmesh->costPerMeter[k] * (double)filter->kindCosts[k];
        scale = ((kinds >> k) & 1u) != 0 && perMeter < scale ? perMeter : scale;
    }
    return scale;
}

static mnavPathEnd EndOf(const mnavSearch* s)
{
    if (s->outOfNodes)
    {
        return mnav_pathOutOfNodes;
    }
    if (s->tooLong)
    {
        return mnav_pathTooLong;
    }
    return s->notLoaded ? mnav_pathNotLoaded : mnav_pathNone;
}

mnavResult mnavBeginPathWork(mnavQuery* query, const mnavNavmesh* navmesh,
                             const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                             mnavPos3 start, mnavPolygonId endPolygon, mnavPos3 end, bool bounded)
{
    if (query != nullptr && mnavHostCalledBack(&query->host))
    {
        return mnav_errorBusy;
    }
    if (query == nullptr || navmesh == nullptr || !FinitePoint(start) || !FinitePoint(end))
    {
        return mnav_errorInvalid;
    }
    if (!mnavInQueryReach(navmesh, start) || !mnavInQueryReach(navmesh, end))
    {
        return mnav_errorLimit;
    }
    mnavResult result = mnavCheckPolygon(navmesh, startPolygon);
    result = result == mnav_success ? mnavCheckPolygon(navmesh, endPolygon) : result;
    const mnavQueryFilter* usable = nullptr;
    result = result == mnav_success ? mnavCheckFilter(filter, &usable) : result;
    if (result != mnav_success)
    {
        return result;
    }
    // The search keeps its own copy: the caller's filter may change.
    query->filter = *usable;
    query->flight.active = false;
    mnavClearTable(query);
    mnavSearch* s = &query->search;
    *s = (mnavSearch){query,
                      navmesh,
                      navmesh->commits,
                      &query->filter,
                      mnavHeuristicScale(navmesh, &query->filter),
                      end,
                      (int32_t)endPolygon.slot - 1,
                      (int32_t)endPolygon.polygon,
                      (double)(bounded ? query->bounds.pathLength : query->limits.pathLength),
                      bounded ? query->bounds.nodes : query->limits.nodes,
                      false,
                      false,
                      false,
                      true,
                      0,
                      MNAV_NO_NODE,
                      nullptr,
                      -1,
                      false,
                      false,
                      {-1, -1, -1, -1},
                      true,
                      filter != nullptr && !filter->pullByLength};
    query->nodes[0] = (mnavSearchNode){start,
                                       start,
                                       start,
                                       0.0,
                                       0.0,
                                       Distance(start, end) * s->cheapest,
                                       (int32_t)startPolygon.slot - 1,
                                       (int32_t)startPolygon.polygon,
                                       MNAV_TAG_START,
                                       0,
                                       MNAV_NO_NODE,
                                       0};
    query->nodeCells[0] =
        mnavFindNode(query, query->nodes[0].slot, query->nodes[0].polygon, MNAV_TAG_START, 0);
    query->table[query->nodeCells[0]] = 0;
    query->heap[0] = EntryOf(query, 0);
    query->nodeCount = 1;
    query->heapCount = 1;
    return mnav_success;
}

static MNAV_NOINLINE mnavResult BeginPathCounted(mnavQuery* query, const mnavNavmesh* navmesh,
                                                 const mnavQueryFilter* filter,
                                                 mnavPolygonId startPolygon, mnavPos3 start,
                                                 mnavPolygonId endPolygon, mnavPos3 end)
{
    return mnavHostCountInvalid(
        mnavHostFirst(MNAV_HOST(query), MNAV_HOST(navmesh)),
        mnavBeginPathWork(query, navmesh, filter, startPolygon, start, endPolygon, end, true));
}

mnavResult mnavQuery_BeginPath(mnavQuery* query, const mnavNavmesh* navmesh,
                               mnavPolygonId startPolygon, mnavPos3 start, mnavPolygonId endPolygon,
                               mnavPos3 end, const mnavQueryFilter* filter)
{
    uint64_t env = mnavFloatEnvEnter();
    mnavResult result =
        BeginPathCounted(query, navmesh, filter, startPolygon, start, endPolygon, end);
    mnavFloatEnvLeave(env);
    return result;
}

void mnavConfineSearch(mnavQuery* query, const int32_t* clusterOf, int32_t cluster, bool beyond,
                       bool noEnd)
{
    mnavSearch* s = &query->search;
    s->clusterOf = clusterOf;
    s->cluster = cluster;
    s->beyond = beyond;
    if (noEnd)
    {
        s->toward = false;
        s->endSlot = -1;
        s->cheapest = 0.0;
        query->nodes[0].remaining = 0.0;
        query->heap[0] = EntryOf(query, 0);
    }
}

void mnavTurnSearchBackward(mnavQuery* query)
{
    query->search.backward = true;
}

void mnavAimSearch(mnavQuery* query, mnavPos3 end, int32_t endSlot, int32_t endPolygon,
                   const int32_t goal[4])
{
    mnavSearch* s = &query->search;
    for (int32_t i = 0; i < 4; ++i)
    {
        s->goal[i] = goal[i];
    }
    // Aimed just after it began or started over, the search holds one open
    // node, whose order does not matter.
    s->end = end;
    s->endSlot = endSlot;
    s->endPolygon = endPolygon;
    s->toward = true;
}

// The rank of node index v among the sorted indices.
static int32_t RankOf(const int32_t* sorted, int32_t count, int32_t v)
{
    int32_t low = 0;
    int32_t high = count - 1;
    while (low < high)
    {
        int32_t middle = low + (high - low) / 2;
        low = sorted[middle] < v ? middle + 1 : low;
        high = sorted[middle] < v ? high : middle;
    }
    return low;
}

void mnavRestartSearch(mnavQuery* query, int32_t n)
{
    // The way to n, its node indices sorted, in the heap's memory: a
    // lowered cost may give a node a parent made after it.
    int32_t* sorted = query->indexHeap;
    int32_t count = 0;
    for (int32_t at = n; at != MNAV_NO_NODE; at = query->nodes[at].parent)
    {
        int32_t i = count++;
        while (i > 0 && sorted[i - 1] > at)
        {
            sorted[i] = sorted[i - 1];
            i -= 1;
        }
        sorted[i] = at;
    }
    // The k-th smallest index is at least k, so moving the nodes up in
    // that order never writes over one still to move.
    mnavClearTable(query);
    for (int32_t k = 0; k < count; ++k)
    {
        MNAV_ASSERT(sorted[k] >= k && (k == 0 || sorted[k] > sorted[k - 1]));
        mnavSearchNode node = query->nodes[sorted[k]];
        node.parent =
            node.parent == MNAV_NO_NODE ? MNAV_NO_NODE : RankOf(sorted, count, node.parent);
        node.heap = MNAV_NO_NODE;
        query->nodes[k] = node;
        query->nodeCells[k] = mnavFindNode(query, node.slot, node.polygon, node.tag, node.low);
        query->table[query->nodeCells[k]] = k;
    }
    int32_t last = RankOf(sorted, count, n);
    mnavSearch* s = &query->search;
    query->nodeCount = count;
    query->heapCount = 1;
    query->nodes[last].heap = 0;
    query->nodes[last].remaining = Distance(query->nodes[last].at, s->end) * s->cheapest;
    query->heap[0] = EntryOf(query, last);
    s->found = MNAV_NO_NODE;
    s->best = last;
}

// Whether a search began and may go on on this navmesh: mnav_errorState
// for none begun or a commit to the navmesh since, mnav_errorInvalid for
// another navmesh.
static mnavResult CheckSearch(const mnavQuery* query, const mnavNavmesh* navmesh)
{
    if (query == nullptr || navmesh == nullptr)
    {
        return mnav_errorInvalid;
    }
    const mnavSearch* s = &query->search;
    if (!s->active)
    {
        return mnav_errorState;
    }
    if (s->navmesh != navmesh)
    {
        return mnav_errorInvalid;
    }
    return s->commits == navmesh->commits ? mnav_success : mnav_errorState;
}

MNAV_NODISCARD static bool Ended(const mnavQuery* query)
{
    return query->search.found != MNAV_NO_NODE || query->heapCount == 0;
}

mnavResult mnavContinuePathWork(mnavQuery* query, const mnavNavmesh* navmesh, int32_t nodes,
                                bool* endedOut)
{
    if (query != nullptr && mnavHostCalledBack(&query->host))
    {
        return mnav_errorBusy;
    }
    if (endedOut == nullptr || nodes < 1)
    {
        return mnav_errorInvalid;
    }
    mnavResult result = CheckSearch(query, navmesh);
    if (result != mnav_success)
    {
        return result;
    }
    mnavSearch* s = &query->search;
    for (int32_t closed = 0; closed < nodes && !Ended(query); ++closed)
    {
        int32_t n = Pop(query);
        if (query->nodes[n].tag == MNAV_TAG_END)
        {
            s->found = n;
            continue;
        }
        const mnavSearchNode* node = &query->nodes[n];
        if (node->tag == s->goal[1] && node->slot == s->goal[0] && node->low >= s->goal[2] &&
            node->low <= s->goal[3])
        {
            s->found = n;
            continue;
        }
        s->best = Nearer(query, n, s->best) ? n : s->best;
        if (!mnavOutsideCluster(s, node->slot))
        {
            Expand(s, n);
        }
    }
    *endedOut = Ended(query);
    return mnav_success;
}

static MNAV_NOINLINE mnavResult ContinuePathCounted(mnavQuery* query, const mnavNavmesh* navmesh,
                                                    int32_t nodes, bool* endedOut)
{
    bool endedMade = false;
    mnavResult result = mnavHostCountInvalid(
        mnavHostFirst(MNAV_HOST(query), MNAV_HOST(navmesh)),
        mnavContinuePathWork(query, navmesh, nodes, endedOut != nullptr ? &endedMade : nullptr));
    mnavGiveOutput(result, false, endedOut, &endedMade, sizeof(endedMade));
    return result;
}

mnavResult mnavQuery_ContinuePath(mnavQuery* query, const mnavNavmesh* navmesh, int32_t nodes,
                                  bool* endedOut)
{
    uint64_t env = mnavFloatEnvEnter();
    mnavResult result = ContinuePathCounted(query, navmesh, nodes, endedOut);
    mnavFloatEnvLeave(env);
    return result;
}

// Takes an ended search's nodes out of the table again, by the cells they
// went into, so that the next search has nothing to clear.
static void Forget(mnavQuery* query)
{
    for (int32_t k = 0; k < query->nodeCount; ++k)
    {
        MNAV_ASSERT(query->table[query->nodeCells[k]] == k);
        query->table[query->nodeCells[k]] = MNAV_NO_NODE;
    }
    query->tableClean = true;
}

mnavResult mnavFinishPathWork(mnavQuery* query, const mnavNavmesh* navmesh, mnavPath* pathOut)
{
    if (query != nullptr && mnavHostCalledBack(&query->host))
    {
        return mnav_errorBusy;
    }
    if (pathOut == nullptr)
    {
        return mnav_errorInvalid;
    }
    mnavResult result = CheckSearch(query, navmesh);
    if (result != mnav_success)
    {
        return result;
    }
    mnavSearch* s = &query->search;
    mnavPathEnd end = s->found != MNAV_NO_NODE ? mnav_pathFound
                      : Ended(query)           ? EndOf(s)
                                               : mnav_pathUnfinished;
    int32_t last = s->found != MNAV_NO_NODE ? s->found : s->best;
    int32_t linkCount = 0;
    int32_t pointCount =
        mnavStraighten(query, navmesh, last, s->weighs ? s->filter : nullptr, &linkCount);
    *pathOut = (mnavPath){end,
                          query->nodes[last].cost,
                          query->nodes[last].length,
                          query->corridor,
                          mnavPathPolygons(query, navmesh, last),
                          query->points,
                          pointCount,
                          query->links,
                          linkCount,
                          nullptr,
                          0};
    mnavKeepPath(query, pathOut);
    s->active = false;
    Forget(query);
    return mnav_success;
}

static MNAV_NOINLINE mnavResult FinishPathCounted(mnavQuery* query, const mnavNavmesh* navmesh,
                                                  mnavPath* pathOut)
{
    mnavPath pathMade = {0};
    mnavResult result = mnavHostCountInvalid(
        mnavHostFirst(MNAV_HOST(query), MNAV_HOST(navmesh)),
        mnavFinishPathWork(query, navmesh, pathOut != nullptr ? &pathMade : nullptr));
    mnavGiveOutput(result, false, pathOut, &pathMade, sizeof(pathMade));
    return result;
}

mnavResult mnavQuery_FinishPath(mnavQuery* query, const mnavNavmesh* navmesh, mnavPath* pathOut)
{
    uint64_t env = mnavFloatEnvEnter();
    mnavResult result = FinishPathCounted(query, navmesh, pathOut);
    mnavFloatEnvLeave(env);
    return result;
}

mnavResult mnavFindPathWork(mnavQuery* query, const mnavNavmesh* navmesh,
                            const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                            mnavPos3 start, mnavPolygonId endPolygon, mnavPos3 end, bool bounded,
                            mnavPath* pathOut)
{
    if (query != nullptr && mnavHostCalledBack(&query->host))
    {
        return mnav_errorBusy;
    }
    if (pathOut == nullptr)
    {
        return mnav_errorInvalid;
    }
    mnavResult result =
        mnavBeginPathWork(query, navmesh, filter, startPolygon, start, endPolygon, end, bounded);
    bool ended = false;
    while (result == mnav_success && !ended)
    {
        result = mnavContinuePathWork(query, navmesh, INT32_MAX, &ended);
    }
    return result == mnav_success ? mnavFinishPathWork(query, navmesh, pathOut) : result;
}

static MNAV_NOINLINE mnavResult FindPathCounted(mnavQuery* query, const mnavNavmesh* navmesh,
                                                const mnavQueryFilter* filter,
                                                mnavPolygonId startPolygon, mnavPos3 start,
                                                mnavPolygonId endPolygon, mnavPos3 end,
                                                mnavPath* pathOut)
{
    mnavPath pathMade = {0};
    mnavResult result = mnavHostCountInvalid(
        mnavHostFirst(MNAV_HOST(query), MNAV_HOST(navmesh)),
        mnavFindPathWork(query, navmesh, filter, startPolygon, start, endPolygon, end, true,
                         pathOut != nullptr ? &pathMade : nullptr));
    mnavGiveOutput(result, false, pathOut, &pathMade, sizeof(pathMade));
    return result;
}

mnavResult mnavQuery_FindPath(mnavQuery* query, const mnavNavmesh* navmesh,
                              mnavPolygonId startPolygon, mnavPos3 start, mnavPolygonId endPolygon,
                              mnavPos3 end, const mnavQueryFilter* filter, mnavPath* pathOut)
{
    uint64_t env = mnavFloatEnvEnter();
    mnavResult result =
        FindPathCounted(query, navmesh, filter, startPolygon, start, endPolygon, end, pathOut);
    mnavFloatEnvLeave(env);
    return result;
}

mnavResult mnavCheckReachableWork(mnavQuery* query, const mnavNavmesh* navmesh,
                                  const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                                  mnavPos3 start, mnavPolygonId endPolygon, mnavPos3 end,
                                  bool bounded, mnavPathEnd* endOut)
{
    if (query != nullptr && mnavHostCalledBack(&query->host))
    {
        return mnav_errorBusy;
    }
    if (endOut == nullptr)
    {
        return mnav_errorInvalid;
    }
    mnavResult result =
        mnavBeginPathWork(query, navmesh, filter, startPolygon, start, endPolygon, end, bounded);
    bool ended = false;
    while (result == mnav_success && !ended)
    {
        result = mnavContinuePathWork(query, navmesh, INT32_MAX, &ended);
    }
    if (result != mnav_success)
    {
        return result;
    }
    mnavSearch* s = &query->search;
    *endOut = s->found != MNAV_NO_NODE ? mnav_pathFound : EndOf(s);
    s->active = false;
    Forget(query);
    return mnav_success;
}

static MNAV_NOINLINE mnavResult CheckReachableCounted(mnavQuery* query, const mnavNavmesh* navmesh,
                                                      const mnavQueryFilter* filter,
                                                      mnavPolygonId startPolygon, mnavPos3 start,
                                                      mnavPolygonId endPolygon, mnavPos3 end,
                                                      mnavPathEnd* endOut)
{
    mnavPathEnd endMade = 0;
    mnavResult result = mnavHostCountInvalid(
        mnavHostFirst(MNAV_HOST(query), MNAV_HOST(navmesh)),
        mnavCheckReachableWork(query, navmesh, filter, startPolygon, start, endPolygon, end, true,
                               endOut != nullptr ? &endMade : nullptr));
    mnavGiveOutput(result, false, endOut, &endMade, sizeof(endMade));
    return result;
}

mnavResult mnavQuery_CheckReachable(mnavQuery* query, const mnavNavmesh* navmesh,
                                    mnavPolygonId startPolygon, mnavPos3 start,
                                    mnavPolygonId endPolygon, mnavPos3 end,
                                    const mnavQueryFilter* filter, mnavPathEnd* endOut)
{
    uint64_t env = mnavFloatEnvEnter();
    mnavResult result =
        CheckReachableCounted(query, navmesh, filter, startPolygon, start, endPolygon, end, endOut);
    mnavFloatEnvLeave(env);
    return result;
}
