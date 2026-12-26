// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A query context's insides, shared by the queries that use it.

#ifndef MAUL_NAV_SRC_QUERY_H
#define MAUL_NAV_SRC_QUERY_H

#include "allocator.h"
#include "host_code.h"

#include "maul-nav/base.h"
#include "maul-nav/navmesh.h"
#include "maul-nav/query.h"

#include <stdint.h>

// A node's way in: an edge index below 8, 8 plus the side for a tile link,
// an off-mesh link (its low is the link's slot times 2, plus 1 when crossed
// backward), or the start or end point.
#define MNAV_TAG_LINK    8
#define MNAV_TAG_OFFMESH 16
#define MNAV_TAG_START   0xFE
#define MNAV_TAG_END     0xFF

// No node, or a node that has left the open list.
#define MNAV_NO_NODE (-1)

// A portal into a polygon, or the start or end point: where the search
// stands, the way it came, and its cost so far.
// An open navmesh search node and its total, its cost plus its
// heuristic, kept beside it in the heap.
typedef struct mnavHeapEntry
{
    double total;
    int32_t node;
} mnavHeapEntry;

typedef struct mnavSearchNode
{
    // The portal's ends, in the order of the polygon left, and its midpoint;
    // for an off-mesh link, its takeoff and landing points, and the landing.
    mnavPos3 a;
    mnavPos3 b;
    mnavPos3 at;
    // The cost so far, the length so far in meters, and the heuristic: the
    // distance to the end times the cheapest included area's cost.
    double cost;
    double length;
    double remaining;
    // The polygon entered: its 0-based slot and index.
    int32_t slot;
    int32_t polygon;
    // The portal: TAG_ values, and the link's start along the side.
    int32_t tag;
    int32_t low;
    int32_t parent;
    // The node's place in the open list, or MNAV_NO_NODE once closed.
    int32_t heap;
} mnavSearchNode;

// A grid search's node: a cell reached, the way it came, its
// cost and length so far and the heuristic, and its place in the open
// list, MNAV_NO_NODE before it enters it, or MNAV_CLOSED.
typedef struct mnavGridNode
{
    int32_t x;
    int32_t y;
    int32_t parent;
    int32_t heap;
    double cost;
    double length;
    double remaining;
} mnavGridNode;

// A graph search's node: a point reached, its parent node, its cost and
// length so far and the heuristic, and its place in the open list,
// MNAV_NO_NODE before it enters it, or MNAV_CLOSED.
typedef struct mnavGraphNode
{
    int32_t point;
    // The area of the edge the node was reached by when entering areas
    // costs something, else 0: the node of a point and an area.
    mnavAreaType area;
    int32_t parent;
    int32_t heap;
    double cost;
    double length;
    double remaining;
} mnavGraphNode;

// A flight search's node: an open block of the flight volume,
// its lowest voxel and side; the point the path passes in it, in voxels
// of the volume's frame; its length so far and the distance left, in
// voxels; the way it came, and the neighbor that reached it; whether the
// way bends through that neighbor's block's center (and, for the end,
// the face beyond); and its place in the
// open list, MNAV_NO_NODE before it enters it, or MNAV_CLOSED.
typedef struct mnavFlightSearchNode
{
    int32_t block[4];
    double point[3];
    double cost;
    double remaining;
    int32_t parent;
    int32_t via;
    int32_t bend;
    int32_t heap;
} mnavFlightSearchNode;

// A grid node out of the open list, its cost final.
#define MNAV_CLOSED (-2)

// A portal's ends as the funnel sees them, walking into the polygon: the
// left one, then the right one.
typedef struct mnavPortal
{
    mnavPos3 left;
    mnavPos3 right;
    // At a takeoff point, the off-mesh link crossed next, as the search
    // node's low; -1 otherwise.
    int32_t link;
    // The cost per meter of the polygon it leads into, 0 when the pull is
    // by length.
    float cost;
} mnavPortal;

// A search in progress: the end it heads for, what stopped ways on, and
// what it has found; kept in the context between slices.
typedef struct mnavSearch
{
    mnavQuery* query;
    const mnavNavmesh* navmesh;
    // The navmesh's commits when the search began.
    uint64_t commits;
    const mnavQueryFilter* filter;
    // The heuristic's scale.
    double cheapest;
    mnavPos3 end;
    int32_t endSlot;
    int32_t endPolygon;
    double limit;
    // The most nodes it may make, kept from its beginning.
    int32_t nodeLimit;
    bool outOfNodes;
    bool tooLong;
    bool notLoaded;
    bool active;
    // The node nearest the end so far, and the end's node once found.
    int32_t best;
    int32_t found;
    // A confined search's cluster: each slot's cluster, or NULL for every
    // slot, and the one cluster whose slots it expands; with beyond set,
    // nodes outside are opened but never expanded.
    const int32_t* clusterOf;
    int32_t cluster;
    bool beyond;
    // Whether off-mesh links are followed from where they land back to
    // where they take off, so that the costs found are those of walking to
    // the start rather than from it.
    bool backward;
    // The nodes whose closing ends the search, its tag -1 for none: a
    // slot, a tag and a range of lows, as nodes'.
    int32_t goal[4];
    // Whether nodes stand on portals at their point toward the end; a
    // search with no end stands them at the portals' midpoints.
    bool toward;
    // Whether its straight path weighs the filter's costs: not when the
    // caller gave none, so every area costs 1 and the pull by length is
    // the same path, nor when the filter pulls by length.
    bool weighs;
} mnavSearch;

// Whether a slot's tile lies outside the cluster a search is confined to.
MNAV_NODISCARD static inline bool mnavOutsideCluster(const mnavSearch* s, int32_t slot)
{
    return s->clusterOf != nullptr && s->clusterOf[slot] != s->cluster;
}

// A flight search in progress, in plain data so that the
// context keeps it between slices: the volume and its commits when it
// began, the end, what stopped ways on, and the nodes found. A search
// that needed no nodes (refused, or the start's block holding the end)
// is ready from its beginning.
typedef struct mnavFlightSliced
{
    const struct mnavFlightVolume* volume;
    uint64_t commits;
    mnavPos3 start;
    mnavPos3 endPoint;
    double end[3];
    int32_t endBlock[4];
    double limit;
    int32_t nodeLimit;
    int32_t current;
    int32_t from;
    int32_t found;
    int32_t best;
    // For a search ready from its beginning: its end, or the length of
    // the straight way.
    mnavPathEnd ready;
    bool straight;
    double straightLength;
    bool outOfNodes;
    bool tooLong;
    bool notLoaded;
    bool active;
} mnavFlightSliced;

// The search over a hierarchy's transitions, with one entry more for the
// end: each one's cost and parent, its cost on to the end, and its place in
// the heap, and the heap.
typedef struct mnavGraphSearch
{
    double* costs;
    double* joins;
    int32_t* parents;
    int32_t* places;
    int32_t* heap;
    int32_t heapCount;
} mnavGraphSearch;

struct mnavQuery
{
    mnavMemory memory;
    // Marked while its allocator or a link generation's clearance test
    // runs.
    mnavHostCode host;
    mnavQueryLimits limits;
    // The bounds the path searches the host calls keep, within the limits.
    mnavSearchLimits bounds;
    // One block of nodes serves a navmesh, grid, graph or flight search,
    // whichever ran last; grid, graph and flight nodes are the smaller.
    union
    {
        mnavSearchNode* nodes;
        mnavGridNode* gridNodes;
        mnavGraphNode* graphNodes;
        mnavFlightSearchNode* flightNodes;
    };
    int32_t nodeCount;
    // The open list, a binary heap: for a navmesh search, each node with
    // the total it leaves by, so that comparing two reads the heap alone;
    // for grid, surface and spatial searches, node indices.
    union
    {
        mnavHeapEntry* heap;
        int32_t* indexHeap;
    };
    int32_t heapCount;
    // Open addressing over node keys: node indices, MNAV_NO_NODE for empty.
    int32_t* table;
    uint32_t tableMask;
    // Whether every cell is empty: a search that takes its own entries
    // out again leaves the next one nothing to clear.
    bool tableClean;
    // The cell each node of a navmesh path search went into, so that the
    // search can take its nodes out of the table again (path.c).
    uint32_t* nodeCells;
    mnavPolygonId* corridor;
    // The corridor's portals, then the straight path: a node gives one
    // portal, an off-mesh link two, and the end one more, so twice the
    // nodes plus one bound both. Then the links crossed. The exact search,
    // which pulls no corridor, keeps a table of the nodes it made there:
    // the node table's size of int32_t, at most four per node, where the
    // portals hold two of 56 bytes per node.
    union
    {
        mnavPortal* portals;
        int32_t* madeTable;
    };
    // The straight path's points, a grid path's cells or a graph path's
    // points.
    union
    {
        mnavPos3* points;
        mnavCell* cells;
        int32_t* graphPoints;
    };
    mnavPathLink* links;
    // The search, and its own copy of the filter it began with.
    mnavSearch search;
    mnavQueryFilter filter;
    mnavFlightSliced flight;
    mnavGraphSearch graph;
    // The last path a search gave, in arrays of its own that no other call
    // writes: its polygons, points and links, their counts, and which path
    // it is, so that a path handed back can be checked to be this one and
    // within it. A flight path's points are kept in the same points.
    mnavPolygonId* pathPolygons;
    mnavPos3* pathPoints;
    mnavPathLink* pathLinks;
    int32_t pathPolygonCount;
    int32_t pathPointCount;
    int32_t pathLinkCount;
    uint64_t generation;
};

// Keeps the path a search made in the path arrays, which it then names,
// so that a call that is no search leaves it whole; the path kept before
// it is replaced.
void mnavKeepPath(mnavQuery* query, mnavPath* path);

// Keeps a flight path's points the same way, replacing the kept path, and
// gives where they now lie.
const mnavPos3* mnavKeepPoints(mnavQuery* query, const mnavPos3* points, int32_t count);

// Empties the node table for a search, unless it is empty already.
void mnavClearTable(mnavQuery* query);

// The table cell holding the node with a key, or the empty cell where it
// would go.
uint32_t mnavFindNode(const mnavQuery* query, int32_t slot, int32_t polygon, int32_t tag,
                      int32_t low);

// Confines the search just begun to the slots of one cluster, by each
// slot's cluster; with beyond, nodes outside are opened but never expanded;
// with no end, the search is Dijkstra's and never reaches the end, so that
// it runs until its open list empties.
void mnavConfineSearch(mnavQuery* query, const int32_t* clusterOf, int32_t cluster, bool beyond,
                       bool noEnd);

// Turns the search just begun backward: off-mesh links are followed from
// where they land to where they take off. Walks cost the same either way,
// so its costs are those of the way from each node to the start.
void mnavTurnSearchBackward(mnavQuery* query);

// Aims the search at another point: the end point, and the end polygon's
// slot and index, or -1 for an end never reached; and at the nodes whose
// closing ends it, goal's slot, tag and lowest and highest low, its tag
// -1 for none.
void mnavAimSearch(mnavQuery* query, mnavPos3 end, int32_t endSlot, int32_t endPolygon,
                   const int32_t goal[4]);

// Starts the search over from node n, as it was reached: keeps only the
// nodes on its way, closed, and opens n alone.
void mnavRestartSearch(mnavQuery* query, int32_t n);

// Puts node n in the open list, by its cost and heuristic summed; ties
// go to the node made first.
void mnavPushNode(mnavQuery* query, int32_t n);

// Takes the first node off the open list.
int32_t mnavPopNode(mnavQuery* query);

// The search heuristic's scale: the cheapest included area's cost, or less
// for a kind of link the filter crosses that costs less per meter.
double mnavHeuristicScale(const mnavNavmesh* navmesh, const mnavQueryFilter* filter);

// The search calls without the misuse count, for calls inside the
// library, which run in its floating-point environment already. A bounded
// search keeps the context's search limits (mnavQuery_SetSearchLimits),
// as the searches a host calls do; one the library makes for itself (a
// hierarchy's, a link generation's) keeps the context's full limits.
mnavResult mnavBeginPathWork(mnavQuery* query, const mnavNavmesh* navmesh,
                             const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                             mnavPos3 start, mnavPolygonId endPolygon, mnavPos3 end, bool bounded);
mnavResult mnavContinuePathWork(mnavQuery* query, const mnavNavmesh* navmesh, int32_t nodes,
                                bool* endedOut);
mnavResult mnavFindPathWork(mnavQuery* query, const mnavNavmesh* navmesh,
                            const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                            mnavPos3 start, mnavPolygonId endPolygon, mnavPos3 end, bool bounded,
                            mnavPath* pathOut);
mnavResult mnavFinishPathWork(mnavQuery* query, const mnavNavmesh* navmesh, mnavPath* pathOut);
mnavResult mnavCheckReachableWork(mnavQuery* query, const mnavNavmesh* navmesh,
                                  const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                                  mnavPos3 start, mnavPolygonId endPolygon, mnavPos3 end,
                                  bool bounded, mnavPathEnd* endOut);
mnavResult mnavMoveAlongSurfaceWork(mnavQuery* query, const mnavNavmesh* navmesh,
                                    const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                                    mnavPos3 start, mnavPos3 end, mnavMove* moveOut);
mnavResult mnavRaycastWork(mnavQuery* query, const mnavNavmesh* navmesh,
                           const mnavQueryFilter* filter, mnavPolygonId startPolygon,
                           mnavPos3 start, mnavPos3 end, mnavRay* rayOut);
mnavResult mnavGetHeightWork(const mnavNavmesh* navmesh, mnavPolygonId polygon, double x, double z,
                             double* heightOut);

#endif // MAUL_NAV_SRC_QUERY_H
