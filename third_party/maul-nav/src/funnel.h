// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// From a search's last node to its corridor and straight path.

#ifndef MAUL_NAV_SRC_FUNNEL_H
#define MAUL_NAV_SRC_FUNNEL_H

#include "query.h"

#include "maul-nav/navmesh.h"
#include "maul-nav/query.h"

#include <stdint.h>

// Writes the polygons from the start to node last into the corridor and
// returns how many.
int32_t mnavPathPolygons(mnavQuery* query, const mnavNavmesh* navmesh, int32_t last);

// Writes the straight path from the start to node last into the points,
// and the off-mesh links it crosses into the links; returns the points.
// Under a filter, the path weighs each polygon's cost per meter; NULL
// pulls it by length.
int32_t mnavStraighten(mnavQuery* query, const mnavNavmesh* navmesh, int32_t last,
                       const mnavQueryFilter* filter, int32_t* linkCount);

// The filter whose costs a straight path weighs: the filter, or NULL when
// it is NULL or pulls by length, so that the pull is by length.
const mnavQueryFilter* mnavWeighing(const mnavQueryFilter* filter);

// The cost per meter a portal into a polygon carries: the polygon's area's
// cost under a filter mnavWeighing gave, 0 under NULL, so that the pull is
// by length.
float mnavPortalCost(const mnavNavmesh* navmesh, const mnavQueryFilter* filter, mnavPolygonId id);

// Where a straight path of count points crosses an edge portal, from point
// *corner on: the first of its segments to meet the portal, or one that
// runs along it from a point on it; *corner moves to that segment. The
// funnel passes the path through every portal, so one does, but for
// rounding, when the current corner stands for the crossing.
mnavPos3 mnavCrossing(const mnavPos3* points, int32_t count, const mnavPortal* portal,
                      int32_t* corner);

// Pulls the first portals of the context tight into the straight path,
// stretch by stretch between off-mesh links: the first portal is the start
// point, the last the end. With weigh set, where the portals' costs per
// meter differ, each stretch is pulled run by run, the points between runs
// placed where the way costs least; without, as when the costs are all
// one, by length. Returns the points; linkCount receives the links.
int32_t mnavPullPortals(mnavQuery* query, const mnavNavmesh* navmesh, int32_t portals, bool weigh,
                        int32_t* linkCount);

#endif // MAUL_NAV_SRC_FUNNEL_H
