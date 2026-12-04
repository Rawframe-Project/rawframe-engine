// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Grid paths over the 8 neighbours or the 4: A* over weighted grids, and
// on 8 neighbours jump point search (Harabor and Grastien, 2011) when
// every included area costs the same and none costs anything to enter,
// with no blocked corner cut: a
// diagonal step needs both cells beside it open. Nodes, the open list and
// the node table live in the query context's memory, which serves one
// query at a time.

#include "fpenv.h"
#include "invariant.h"
#include "outputs.h"
#include "query.h"
#include "query_filter.h"

#include "maul-nav/bake.h"
#include "maul-nav/base.h"
#include "maul-nav/query.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

// The diagonal's length in cells, rounded once to binary64.
#define DIAGONAL 1.4142135623730951

static_assert(sizeof(mnavGridNode) <= sizeof(mnavSearchNode), "grid nodes fit the nodes");
static_assert(sizeof(mnavCell) <= sizeof(mnavPos3), "cells fit the points");

typedef mnavGridNode GridNode;

// A step between neighbouring cells.
typedef struct Step
{
    int32_t dx;
    int32_t dy;
} Step;

typedef struct Grid
{
    mnavQuery* query;
    GridNode* nodes;
    const mnavGrid* grid;
    const mnavQueryFilter* filter;
    mnavCell end;
    // The neighbours tried, the first of s_steps: 8 or 4.
    int32_t directions;
    // The cost of every included area, when they all cost the same; 0
    // otherwise.
    double uniform;
    // The heuristic's scale per meter.
    double cheapest;
    double limit;
    bool outOfNodes;
    bool tooLong;
    int32_t found;
    int32_t best;
} Grid;

// A cell a jump passed over without making it a node: the node it was
// reached from, the cell the way turned at when it went diagonally and then
// straight, and its cost, length and heuristic as a node's.
typedef struct Passed
{
    int32_t from;
    bool turns;
    mnavCell turn;
    mnavCell cell;
    double cost;
    double length;
    double remaining;
} Passed;

MNAV_NODISCARD static bool Open(const Grid* g, int32_t x, int32_t y)
{
    if (x < 0 || y < 0 || x >= g->grid->width || y >= g->grid->height)
    {
        return false;
    }
    mnavAreaType area = g->grid->areas[(size_t)y * (size_t)g->grid->width + (size_t)x];
    return area != mnav_areaNone && mnavIncludes(g->filter, area);
}

static mnavAreaType AreaAt(const Grid* g, int32_t x, int32_t y)
{
    return g->grid->areas[(size_t)y * (size_t)g->grid->width + (size_t)x];
}

// The shortest way between two cells on an open grid, in meters: the
// octile distance on 8 neighbours, the Manhattan distance on 4.
static double Distance(const Grid* g, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    double dx = fabs((double)x1 - (double)x0);
    double dy = fabs((double)y1 - (double)y0);
    if (g->directions == 4)
    {
        return (dx + dy) * (double)g->grid->cellSize;
    }
    double low = dx < dy ? dx : dy;
    double high = dx < dy ? dy : dx;
    return ((high - low) + low * DIAGONAL) * (double)g->grid->cellSize;
}

// The open list, a binary heap by total cost, then by node index.
MNAV_NODISCARD static bool Sooner(const GridNode* nodes, int32_t a, int32_t b)
{
    double ta = nodes[a].cost + nodes[a].remaining;
    double tb = nodes[b].cost + nodes[b].remaining;
    return ta != tb ? ta < tb : a < b;
}

static void Place(Grid* g, int32_t at, int32_t node)
{
    g->query->indexHeap[at] = node;
    g->nodes[node].heap = at;
}

static void SiftUp(Grid* g, int32_t at)
{
    int32_t node = g->query->indexHeap[at];
    while (at > 0)
    {
        int32_t up = (at - 1) / 2;
        if (!Sooner(g->nodes, node, g->query->indexHeap[up]))
        {
            break;
        }
        Place(g, at, g->query->indexHeap[up]);
        at = up;
    }
    Place(g, at, node);
}

static int32_t Pop(Grid* g)
{
    mnavQuery* q = g->query;
    MNAV_ASSERT(q->heapCount > 0 && g->nodes[q->indexHeap[0]].heap == 0);
    int32_t top = q->indexHeap[0];
    int32_t last = q->indexHeap[--q->heapCount];
    int32_t at = 0;
    while (q->heapCount > 0)
    {
        int32_t child = 2 * at + 1;
        if (child >= q->heapCount)
        {
            break;
        }
        if (child + 1 < q->heapCount &&
            Sooner(g->nodes, q->indexHeap[child + 1], q->indexHeap[child]))
        {
            child += 1;
        }
        if (!Sooner(g->nodes, q->indexHeap[child], last))
        {
            break;
        }
        Place(g, at, q->indexHeap[child]);
        at = child;
    }
    if (q->heapCount > 0)
    {
        Place(g, at, last);
    }
    g->nodes[top].heap = MNAV_CLOSED;
    return top;
}

// The table cell for a grid cell's node, or the empty one where it goes.
static uint32_t Slot(const Grid* g, int32_t x, int32_t y)
{
    uint32_t key = (uint32_t)y * (uint32_t)g->grid->width + (uint32_t)x;
    uint32_t at = (key * 2654435761u) & g->query->tableMask;
    for (;;)
    {
        int32_t node = g->query->table[at];
        if (node == MNAV_NO_NODE || (g->nodes[node].x == x && g->nodes[node].y == y))
        {
            return at;
        }
        at = (at + 1) & g->query->tableMask;
    }
}

// Reaches cell (x, y) from node from by a step or a jump of the length and
// cost given; opens or improves its node.
static void Reach(Grid* g, int32_t from, int32_t x, int32_t y, double length, double cost)
{
    mnavQuery* q = g->query;
    // A step or a jump moves a cell or more and costs at least 0, as area
    // costs are at least MNAV_MIN_AREA_COST.
    MNAV_ASSERT(length > 0.0 && cost >= 0.0);
    const GridNode* parent = &g->nodes[from];
    double remaining = Distance(g, x, y, g->end.x, g->end.y);
    if (parent->length + length + remaining > g->limit)
    {
        g->tooLong = true;
        return;
    }
    uint32_t at = Slot(g, x, y);
    int32_t node = q->table[at];
    if (node == MNAV_NO_NODE)
    {
        if (q->nodeCount == q->bounds.nodes)
        {
            g->outOfNodes = true;
            return;
        }
        node = q->nodeCount++;
        q->table[at] = node;
        g->nodes[node] = (GridNode){
            x, y, MNAV_NO_NODE, MNAV_NO_NODE, (double)INFINITY, 0.0, remaining * g->cheapest};
    }
    GridNode* n = &g->nodes[node];
    double total = parent->cost + cost;
    // Closed nodes are final, as in the navmesh search: with a consistent
    // heuristic only rounding finds a cheaper way to one.
    if (n->heap == MNAV_CLOSED || total >= n->cost)
    {
        return;
    }
    n->cost = total;
    n->length = parent->length + length;
    n->parent = from;
    // Each node enters the open list once, and the nodes made are at most
    // its room; one in it is where the open list holds it.
    MNAV_ASSERT(n->heap == MNAV_NO_NODE ? q->heapCount < q->limits.nodes
                                        : q->indexHeap[n->heap] == node);
    if (n->heap == MNAV_NO_NODE)
    {
        Place(g, q->heapCount++, node);
    }
    SiftUp(g, n->heap);
}

// The eight directions, in the order a node's neighbours are tried; the
// four across a side come first.
static const Step s_steps[8] = {{1, 0}, {0, 1},  {-1, 0},  {0, -1},
                                {1, 1}, {-1, 1}, {-1, -1}, {1, -1}};

// Whether a step from (x, y) by (dx, dy) is allowed.
MNAV_NODISCARD static bool CanStep(const Grid* g, int32_t x, int32_t y, int32_t dx, int32_t dy)
{
    if (!Open(g, x + dx, y + dy))
    {
        return false;
    }
    return dx == 0 || dy == 0 || (Open(g, x + dx, y) && Open(g, x, y + dy));
}

static void ExpandAStar(Grid* g, int32_t node)
{
    int32_t x = g->nodes[node].x;
    int32_t y = g->nodes[node].y;
    mnavAreaType here = AreaAt(g, x, y);
    for (int32_t d = 0; d < g->directions; ++d)
    {
        int32_t dx = s_steps[d].dx;
        int32_t dy = s_steps[d].dy;
        if (!CanStep(g, x, y, dx, dy))
        {
            continue;
        }
        double length = (dx != 0 && dy != 0 ? DIAGONAL : 1.0) * (double)g->grid->cellSize;
        mnavAreaType there = AreaAt(g, x + dx, y + dy);
        double cost =
            length * ((double)g->filter->costs[here] + (double)g->filter->costs[there]) * 0.5 +
            mnavEnterCost(g->filter, here, there);
        Reach(g, node, x + dx, y + dy, length, cost);
    }
}

// Whether cell (x, y), reached moving straight by (dx, dy), has a forced
// neighbour: a side cell open with the one behind it blocked.
MNAV_NODISCARD static bool Forced(const Grid* g, int32_t x, int32_t y, int32_t dx, int32_t dy)
{
    if (dx != 0)
    {
        return (Open(g, x, y - 1) && !Open(g, x - dx, y - 1)) ||
               (Open(g, x, y + 1) && !Open(g, x - dx, y + 1));
    }
    return (Open(g, x - 1, y) && !Open(g, x - 1, y - dy)) ||
           (Open(g, x + 1, y) && !Open(g, x + 1, y - dy));
}

MNAV_NODISCARD static bool IsEnd(const Grid* g, int32_t x, int32_t y)
{
    return x == g->end.x && y == g->end.y;
}

// Whether a straight jump from (x, y), not counting it, finds a jump
// point.
MNAV_NODISCARD static bool StraightFinds(const Grid* g, int32_t x, int32_t y, int32_t dx,
                                         int32_t dy)
{
    for (;;)
    {
        x += dx;
        y += dy;
        if (!Open(g, x, y))
        {
            return false;
        }
        if (IsEnd(g, x, y) || Forced(g, x, y, dx, dy))
        {
            return true;
        }
    }
}

// Jumps from (x, y) by (dx, dy), the first step allowed; returns the
// steps to the jump point found, or 0.
static int32_t Jump(const Grid* g, int32_t x, int32_t y, int32_t dx, int32_t dy)
{
    for (int32_t steps = 1;; ++steps)
    {
        x += dx;
        y += dy;
        if (!Open(g, x, y))
        {
            return 0;
        }
        bool diagonal = dx != 0 && dy != 0;
        if (IsEnd(g, x, y) ||
            (diagonal ? StraightFinds(g, x, y, dx, 0) || StraightFinds(g, x, y, 0, dy)
                      : Forced(g, x, y, dx, dy)))
        {
            return steps;
        }
        if (diagonal && !(Open(g, x + dx, y) && Open(g, x, y + dy)))
        {
            return 0;
        }
    }
}

static int32_t Sign(int32_t v)
{
    return (v > 0) - (v < 0);
}

// The directions jump point search tries from a node: all allowed steps
// at the start, else those pruning by the way it came keeps.
static int32_t Directions(const Grid* g, int32_t node, Step out[8])
{
    const GridNode* n = &g->nodes[node];
    Step candidates[8];
    int32_t c = 0;
    if (n->parent == MNAV_NO_NODE)
    {
        for (int32_t d = 0; d < 8; ++d)
        {
            candidates[c++] = s_steps[d];
        }
    }
    else
    {
        int32_t dx = Sign(n->x - g->nodes[n->parent].x);
        int32_t dy = Sign(n->y - g->nodes[n->parent].y);
        if (dx != 0 && dy != 0)
        {
            // On a diagonal: its two axes and itself.
            candidates[c++] = (Step){dx, 0};
            candidates[c++] = (Step){0, dy};
            candidates[c++] = (Step){dx, dy};
        }
        else
        {
            // Straight: ahead, the two forward diagonals and the sides.
            int32_t sx = dy;
            int32_t sy = dx;
            candidates[c++] = (Step){dx, dy};
            candidates[c++] = (Step){dx + sx, dy + sy};
            candidates[c++] = (Step){dx - sx, dy - sy};
            candidates[c++] = (Step){sx, sy};
            candidates[c++] = (Step){-sx, -sy};
        }
    }
    int32_t count = 0;
    for (int32_t i = 0; i < c; ++i)
    {
        if (CanStep(g, n->x, n->y, candidates[i].dx, candidates[i].dy))
        {
            out[count++] = candidates[i];
        }
    }
    return count;
}

static void ExpandJump(Grid* g, int32_t node)
{
    Step directions[8];
    int32_t count = Directions(g, node, directions);
    int32_t x = g->nodes[node].x;
    int32_t y = g->nodes[node].y;
    for (int32_t d = 0; d < count; ++d)
    {
        int32_t dx = directions[d].dx;
        int32_t dy = directions[d].dy;
        int32_t steps = Jump(g, x, y, dx, dy);
        if (steps == 0)
        {
            continue;
        }
        double length =
            (double)steps * (dx != 0 && dy != 0 ? DIAGONAL : 1.0) * (double)g->grid->cellSize;
        Reach(g, node, x + steps * dx, y + steps * dy, length, length * g->uniform);
    }
}

// Takes cell (x, y), reached from node from by a way of the length given,
// as the cell passed nearest the end when it is nearer than the one held,
// or as near and cheaper, and within the path length.
static void Pass(const Grid* g, Passed* passed, int32_t from, const mnavCell* turn, int32_t x,
                 int32_t y, double length)
{
    const GridNode* parent = &g->nodes[from];
    double distance = Distance(g, x, y, g->end.x, g->end.y);
    if (parent->length + length + distance > g->limit)
    {
        return;
    }
    double remaining = distance * g->cheapest;
    double cost = parent->cost + length * g->uniform;
    if (remaining < passed->remaining || (remaining == passed->remaining && cost < passed->cost))
    {
        *passed = (Passed){from,
                           turn != nullptr,
                           turn != nullptr ? *turn : (mnavCell){0, 0},
                           (mnavCell){x, y},
                           cost,
                           parent->length + length,
                           remaining};
    }
}

// Walks again the straight jump StraightFinds makes from a cell a diagonal
// jump from node from reached, the given length from it, passing each cell;
// returns what StraightFinds does.
MNAV_NODISCARD static bool PassStraight(const Grid* g, Passed* passed, int32_t from, mnavCell turn,
                                        double length, int32_t dx, int32_t dy)
{
    int32_t x = turn.x;
    int32_t y = turn.y;
    for (int32_t steps = 1;; ++steps)
    {
        x += dx;
        y += dy;
        if (!Open(g, x, y))
        {
            return false;
        }
        Pass(g, passed, from, &turn, x, y, length + (double)steps * (double)g->grid->cellSize);
        if (IsEnd(g, x, y) || Forced(g, x, y, dx, dy))
        {
            return true;
        }
    }
}

// Walks again the jumps ExpandJump made from a node, as Jump makes them,
// passing every cell they crossed.
static void PassJumps(const Grid* g, int32_t node, Passed* passed)
{
    Step directions[8];
    int32_t count = Directions(g, node, directions);
    for (int32_t d = 0; d < count; ++d)
    {
        int32_t dx = directions[d].dx;
        int32_t dy = directions[d].dy;
        bool diagonal = dx != 0 && dy != 0;
        double step = (diagonal ? DIAGONAL : 1.0) * (double)g->grid->cellSize;
        int32_t x = g->nodes[node].x;
        int32_t y = g->nodes[node].y;
        for (int32_t steps = 1;; ++steps)
        {
            x += dx;
            y += dy;
            if (!Open(g, x, y))
            {
                break;
            }
            double length = (double)steps * step;
            Pass(g, passed, node, nullptr, x, y, length);
            mnavCell here = {x, y};
            // Both straight jumps run, as both cells they pass are reached.
            bool across = diagonal && PassStraight(g, passed, node, here, length, dx, 0);
            bool along = diagonal && PassStraight(g, passed, node, here, length, 0, dy);
            if (IsEnd(g, x, y) || (diagonal ? across || along : Forced(g, x, y, dx, dy)) ||
                (diagonal && !(Open(g, x + dx, y) && Open(g, x, y + dy))))
            {
                break;
            }
        }
    }
}

// Whether node a lies nearer the end than node b: by the heuristic, then
// the cost, then the index.
MNAV_NODISCARD static bool Nearer(const GridNode* nodes, int32_t a, int32_t b)
{
    if (nodes[a].remaining != nodes[b].remaining)
    {
        return nodes[a].remaining < nodes[b].remaining;
    }
    return nodes[a].cost != nodes[b].cost ? nodes[a].cost < nodes[b].cost : a < b;
}

// The cost every included area has, or 0 when they differ or entering
// one costs anything: jump point search skips the cells it jumps over.
static double Uniform(const mnavQueryFilter* filter)
{
    if (mnavEntersDear(filter))
    {
        return 0.0;
    }
    double cost = 0.0;
    for (int32_t a = 1; a < MNAV_AREA_TYPES; ++a)
    {
        if (!mnavIncludes(filter, (mnavAreaType)a))
        {
            continue;
        }
        double c = (double)filter->costs[a];
        if (cost != 0.0 && c != cost)
        {
            return 0.0;
        }
        cost = c;
    }
    return cost;
}

// Writes the path to a node, and on to a cell passed beyond it when
// passed is not NULL: its turning cells, from the start.
static mnavGridPath PathTo(const Grid* g, int32_t last, mnavPathEnd end, const Passed* passed)
{
    mnavCell* cells = g->query->cells;
    int32_t count = 0;
    for (int32_t n = last; n != MNAV_NO_NODE; n = g->nodes[n].parent)
    {
        // Each node made is on the way once at most.
        MNAV_ASSERT(count < g->query->limits.nodes);
        cells[count++] = (mnavCell){g->nodes[n].x, g->nodes[n].y};
    }
    for (int32_t i = 0; i < count / 2; ++i)
    {
        mnavCell swap = cells[i];
        cells[i] = cells[count - 1 - i];
        cells[count - 1 - i] = swap;
    }
    double cost = g->nodes[last].cost;
    double length = g->nodes[last].length;
    if (passed != nullptr)
    {
        // The cells hold twice the nodes and one more: room for two.
        if (passed->turns)
        {
            cells[count++] = passed->turn;
        }
        cells[count++] = passed->cell;
        cost = passed->cost;
        length = passed->length;
    }
    // Keep the ends and the cells where the direction changes.
    int32_t kept = count > 0 ? 1 : 0;
    for (int32_t i = 1; i < count; ++i)
    {
        bool turn = i + 1 == count ||
                    Sign(cells[i].x - cells[i - 1].x) != Sign(cells[i + 1].x - cells[i].x) ||
                    Sign(cells[i].y - cells[i - 1].y) != Sign(cells[i + 1].y - cells[i].y);
        if (turn)
        {
            cells[kept++] = cells[i];
        }
    }
    return (mnavGridPath){end, cost, length, cells, kept};
}

// Writes the path of a search that ended short of the end, to the cell
// nearest it. Jump point search makes nodes only where the way may turn,
// so that cell may be one it passed over: the jumps are walked again to
// find it.
static mnavGridPath PathToNearest(const Grid* g, mnavPathEnd end)
{
    const GridNode* best = &g->nodes[g->best];
    Passed passed = {MNAV_NO_NODE, false, {0, 0}, {0, 0}, best->cost, 0.0, best->remaining};
    if (g->uniform > 0.0 && g->directions == 8)
    {
        for (int32_t node = 0; node < g->query->nodeCount; ++node)
        {
            PassJumps(g, node, &passed);
        }
    }
    return passed.from != MNAV_NO_NODE ? PathTo(g, passed.from, end, &passed)
                                       : PathTo(g, g->best, end, nullptr);
}

MNAV_NODISCARD static bool GoodGrid(const mnavGrid* grid, mnavCell a, mnavCell b)
{
    return grid->areas != nullptr && grid->width >= 1 && grid->height >= 1 &&
           isfinite(grid->cellSize) && grid->cellSize > 0.0f &&
           (grid->moves == mnav_gridMovesEight || grid->moves == mnav_gridMovesFour) && a.x >= 0 &&
           a.y >= 0 && a.x < grid->width && a.y < grid->height && b.x >= 0 && b.y >= 0 &&
           b.x < grid->width && b.y < grid->height;
}

static MNAV_NOINLINE mnavResult FindGridPathWork(mnavQuery* query, const mnavGrid* grid,
                                                 const mnavQueryFilter* filter, mnavCell start,
                                                 mnavCell end, mnavGridPath* pathOut)
{
    if (query != nullptr && mnavHostCalledBack(&query->host))
    {
        return mnav_errorBusy;
    }
    if (query == nullptr || grid == nullptr || pathOut == nullptr || !GoodGrid(grid, start, end))
    {
        return mnav_errorInvalid;
    }
    if (grid->width > MNAV_MAX_GRID_SIDE || grid->height > MNAV_MAX_GRID_SIDE)
    {
        return mnav_errorLimit;
    }
    const mnavQueryFilter* usable = nullptr;
    mnavResult checked = mnavCheckFilter(filter, &usable);
    if (checked != mnav_success)
    {
        return checked;
    }
    // The filter is copied: the caller's may change before the next query.
    query->filter = *usable;
    query->search.active = false;
    query->flight.active = false;
    Grid g = {query,
              query->gridNodes,
              grid,
              &query->filter,
              end,
              grid->moves == mnav_gridMovesFour ? 4 : 8,
              Uniform(&query->filter),
              mnavCheapest(&query->filter),
              (double)query->bounds.pathLength,
              false,
              false,
              MNAV_NO_NODE,
              0};
    mnavClearTable(query);
    query->heapCount = 0;
    query->nodeCount = 1;
    g.nodes[0] = (GridNode){start.x,
                            start.y,
                            MNAV_NO_NODE,
                            MNAV_NO_NODE,
                            0.0,
                            0.0,
                            Distance(&g, start.x, start.y, end.x, end.y) * g.cheapest};
    query->table[Slot(&g, start.x, start.y)] = 0;
    if (!Open(&g, start.x, start.y))
    {
        *pathOut = PathTo(&g, 0, mnav_pathNone, nullptr);
        return mnav_success;
    }
    Place(&g, query->heapCount++, 0);
    while (query->heapCount > 0)
    {
        int32_t node = Pop(&g);
        g.best = Nearer(g.nodes, node, g.best) ? node : g.best;
        if (IsEnd(&g, g.nodes[node].x, g.nodes[node].y))
        {
            g.found = node;
            break;
        }
        if (g.uniform > 0.0 && g.directions == 8)
        {
            ExpandJump(&g, node);
        }
        else
        {
            ExpandAStar(&g, node);
        }
    }
    mnavPathEnd ending = g.found != MNAV_NO_NODE ? mnav_pathFound
                         : g.outOfNodes          ? mnav_pathOutOfNodes
                         : g.tooLong             ? mnav_pathTooLong
                                                 : mnav_pathNone;
    *pathOut =
        g.found != MNAV_NO_NODE ? PathTo(&g, g.found, ending, nullptr) : PathToNearest(&g, ending);
    return mnav_success;
}

static MNAV_NOINLINE mnavResult FindGridPathCounted(mnavQuery* query, const mnavGrid* grid,
                                                    const mnavQueryFilter* filter, mnavCell start,
                                                    mnavCell end, mnavGridPath* pathOut)
{
    mnavGridPath pathMade = {0};
    mnavResult result = mnavHostCountInvalid(
        MNAV_HOST(query), FindGridPathWork(query, grid, filter, start, end,
                                           pathOut != nullptr ? &pathMade : nullptr));
    mnavGiveOutput(result, false, pathOut, &pathMade, sizeof(pathMade));
    return result;
}

mnavResult mnavQuery_FindGridPath(mnavQuery* query, const mnavGrid* grid, mnavCell start,
                                  mnavCell end, const mnavQueryFilter* filter,
                                  mnavGridPath* pathOut)
{
    uint64_t env = mnavFloatEnvEnter();
    mnavResult result = FindGridPathCounted(query, grid, filter, start, end, pathOut);
    mnavFloatEnvLeave(env);
    return result;
}
