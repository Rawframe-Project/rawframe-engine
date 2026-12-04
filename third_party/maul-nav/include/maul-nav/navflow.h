// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Flow fields over the navmesh: for every polygon, the cost of
// its cheapest way to the nearest of a set of goal points and the polygon
// to go to next, so that any number of agents sharing the goals find their
// way at the cost of one search.

#ifndef MAUL_NAV_NAVFLOW_H
#define MAUL_NAV_NAVFLOW_H

#include "maul-nav/base.h"
#include "maul-nav/draw.h"
#include "maul-nav/navmesh.h"
#include "maul-nav/query.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

// The most polygons, tile slots and off-mesh links a navmesh flow field
// may hold.
#define MNAV_MAX_NAV_FLOW_POLYGONS 16777216
#define MNAV_MAX_NAV_FLOW_TILES    1048576
#define MNAV_MAX_NAV_FLOW_LINKS    1048576

    // What a navmesh flow field may hold; its memory is taken for them all
    // when it is made, and a build needs no more.
    typedef struct mnavNavFlowLimits
    {
        // Polygons in the tiles searched, 1 to MNAV_MAX_NAV_FLOW_POLYGONS.
        int32_t polygons;
        // Tile slots of the navmesh, 1 to MNAV_MAX_NAV_FLOW_TILES.
        int32_t tiles;
        // Off-mesh links of the navmesh, counted as its links limit counts
        // them (by crossings), 1 to MNAV_MAX_NAV_FLOW_LINKS.
        int32_t links;
    } mnavNavFlowLimits;

    // How a navmesh flow field is made. Build it with
    // mnavDefaultNavFlowDef.
    typedef struct mnavNavFlowDef
    {
        uint32_t cookie;
        // MNAV_ABI_VERSION, set by mnavDefaultNavFlowDef.
        uint32_t version;
        // The allocator the field uses; zeroed for the C library's.
        mnavAllocator allocator;
        mnavNavFlowLimits limits;
    } mnavNavFlowDef;

    // A navmesh flow field: the memory for its polygons, and the field last
    // built.
    typedef struct mnavNavFlow mnavNavFlow;

    // A goal: a point on a polygon.
    typedef struct mnavNavFlowGoal
    {
        mnavPolygonId polygon;
        mnavPos3 point;
    } mnavNavFlowGoal;

    // A polygon's way to the goals. An agent on the polygon heads for the
    // portal from left to right, then goes on to the next polygon; where
    // the way leaves by an off-mesh link, both ends are the link's takeoff
    // point and link names it.
    typedef struct mnavPolygonFlow
    {
        // The cost from the portal's midpoint, or the goal point on a goal
        // polygon; infinite where no goal is reached.
        double cost;
        // The next polygon, zeroed on a goal polygon and where no goal is
        // reached.
        mnavPolygonId next;
        mnavPos3 left;
        mnavPos3 right;
        // The link taken, zeroed when none.
        mnavLinkId link;
    } mnavPolygonFlow;

// The cookie mnavDefaultNavFlowDef sets and mnavCreateNavFlow checks.
#define MNAV_NAV_FLOW_DEF_COOKIE 0x4E41564Eu

    /// Returns the default navmesh flow field def: up to 65,536 polygons,
    /// 4,096 tile slots and 4,096 off-mesh links.
    /// Built in the program, so that it carries the version of the
    /// headers the program includes.
    ///
    /// @return The def.
    /// @par Thread safety
    /// Safe from any thread.
    static inline mnavNavFlowDef mnavDefaultNavFlowDef(void)
    {
#ifdef __cplusplus
        mnavNavFlowDef def = {};
#else
    mnavNavFlowDef def = {0};
#endif
        def.cookie = MNAV_NAV_FLOW_DEF_COOKIE;
        def.version = MNAV_ABI_VERSION;
        def.limits.polygons = 65536;
        def.limits.tiles = 4096;
        def.limits.links = 4096;
        return def;
    }

    /// Makes a navmesh flow field with the memory its limits need.
    ///
    /// @param def      The def, from mnavDefaultNavFlowDef.
    /// @param fieldOut Receives the field, or NULL on failure.
    /// @return `mnav_success`; `mnav_errorInvalid` for a NULL argument or a def
    /// not from mnavDefaultNavFlowDef; `mnav_errorVersion` for one built
    /// against another version of the headers; `mnav_errorInvalid` also for an
    /// allocator with one function or a limit below 1; `mnav_errorLimit` for a
    /// limit past its MNAV_MAX_NAV_FLOW_ value; `mnav_errorCapacity` when the
    /// allocator fails.
    /// @par Thread safety
    /// Safe from any thread.
    MNAV_NODISCARD MNAV_API mnavResult mnavCreateNavFlow(const mnavNavFlowDef* def,
                                                         mnavNavFlow** fieldOut);

    /// Destroys a navmesh flow field. Called back in from the field's
    /// allocator, it does nothing and counts one misuse.
    ///
    /// @param field The field, or NULL.
    /// @par Thread safety
    /// Safe from any thread; the field is used by one thread at a time.
    MNAV_API void mnavDestroyNavFlow(mnavNavFlow* field);

    /// Returns how many calls against the navmesh flow field were refused as
    /// misuse since it was made: an argument refused with `mnav_errorInvalid`
    /// when the navmesh flow field was the first object the call was given, and
    /// a call back in from host code it ran (`mnav_errorBusy`).
    ///
    /// @param field The field.
    /// @return The count; 0 for NULL.
    /// @par Thread safety
    /// Safe from any thread. It may be read at any time, also while host
    /// code the object runs calls back in.
    MNAV_API uint64_t mnavNavFlow_GetMisuse(const mnavNavFlow* field);

    /// Begins building the field over the tiles of a region, as
    /// mnavNavFlow_Build builds it over all; polygons outside the region
    /// are as left out, and only those inside count toward the field's
    /// limit. mnavNavFlow_Continue does the work; however it is divided, the
    /// field is the same.
    ///
    /// @param field     The field; its last field is dropped.
    /// @param navmesh   The navmesh; the work needs it unchanged.
    /// @param region    The tiles searched, or NULL for all.
    /// @param goals     The goals; those outside the region are left out.
    /// @param goalCount How many, at least 0.
    /// @param filter    The areas usable and their costs, and the link
    ///                  kinds, or NULL; copied.
    /// @return As mnavNavFlow_Build; also `mnav_errorInvalid` for a region with
    /// x0 past x1 or z0 past z1. Also `mnav_errorBusy` when called back in from
    /// the field's allocator, one misuse counted.
    /// @par Thread safety
    /// Safe from any thread. Any number of threads may read the navmesh at
    /// once while no commit runs on it; the field is used by one thread at
    /// a time.
    MNAV_NODISCARD MNAV_API mnavResult mnavNavFlow_Begin(
        mnavNavFlow* field, const mnavNavmesh* navmesh, const mnavTileRange* region,
        const mnavNavFlowGoal* goals, int32_t goalCount, const mnavQueryFilter* filter);

    /// Continues the work begun on a field: settles up to a number of
    /// polygons, fewer when the work ends first.
    ///
    /// @param field    The field.
    /// @param navmesh  The navmesh the work began on.
    /// @param polygons The most polygons to settle, at least 1.
    /// @param endedOut Receives whether the work has ended. May be NULL. Zeroed
    ///                 on any failure but mnav_errorBusy, which leaves it as it
    ///                 was.
    /// @return `mnav_success`, also when the work had already ended;
    /// `mnav_errorInvalid` for a NULL field or navmesh, fewer than 1 polygon,
    /// or a navmesh other than the field's; `mnav_errorState` for nothing
    /// begun, or a navmesh committed to since the work began: begin again. Also
    /// `mnav_errorBusy` when called back in from the field's allocator, one
    /// misuse counted.
    /// @par Thread safety
    /// Safe from any thread. Any number of threads may read the navmesh at
    /// once while no commit runs on it; the field is used by one thread at
    /// a time.
    MNAV_NODISCARD MNAV_API mnavResult mnavNavFlow_Continue(mnavNavFlow* field,
                                                            const mnavNavmesh* navmesh,
                                                            int32_t polygons, bool* endedOut);

    /// Builds the field for a navmesh and a set of goal points by one
    /// search backward from all of them, as path searches price their ways:
    /// a polygon stands at the midpoint of the portal it is
    /// left by toward the goals, and its cost is the next polygon's plus
    /// the walk between them times the next polygon's area cost, with an
    /// off-mesh link's cost, times its kind's factor in the filter, where
    /// the way crosses one and the next
    /// polygon's entering cost where its area is another. Ties go to the lower
    /// cost, then the polygon of the lower slot and index; the same navmesh
    /// and goals give the same field on every platform. A polygon with two
    /// ways on of equal cost keeps one of them, the same on every platform,
    /// but which one is not promised. Goals on polygons the filter leaves
    /// out are left out.
    ///
    /// @param field     The field; its last field is replaced.
    /// @param navmesh   The navmesh; reads need it unchanged since.
    /// @param goals     The goals.
    /// @param goalCount How many, at least 0.
    /// @param filter    The areas usable and their costs, and the link
    ///                  kinds, or NULL; copied.
    /// @return `mnav_success`; `mnav_errorInvalid` for a NULL argument, a
    /// negative count, a goal polygon id never handed out or a goal point not
    /// finite, or a filter not built from mnavDefaultQueryFilter or with a NaN
    /// cost; `mnav_errorLimit` for a goal point more than
    /// MNAV_MAX_QUERY_DISTANCE from the navmesh's origin on an axis, or a
    /// filter cost past MNAV_MIN_AREA_COST or MNAV_MAX_AREA_COST, an infinity
    /// included; `mnav_errorStale` for a goal polygon whose tile was replaced
    /// or removed; `mnav_errorCapacity` for a navmesh of more polygons (in the
    /// tiles searched), tile slots or off-mesh links than the field's limits. A
    /// build allocates nothing. On an error the field holds nothing. Also
    /// `mnav_errorBusy` when called back in from the field's allocator, one
    /// misuse counted.
    /// @par Thread safety
    /// Safe from any thread. Any number of threads may read the navmesh at
    /// once while no commit runs on it; the field is used by one thread at
    /// a time.
    MNAV_NODISCARD MNAV_API mnavResult mnavNavFlow_Build(mnavNavFlow* field,
                                                         const mnavNavmesh* navmesh,
                                                         const mnavNavFlowGoal* goals,
                                                         int32_t goalCount,
                                                         const mnavQueryFilter* filter);

    /// Reads a polygon's way to the goals from the field.
    ///
    /// @param field   The field.
    /// @param navmesh The navmesh the field was built on.
    /// @param polygon The polygon.
    /// @param flowOut Receives its way. Zeroed on any failure.
    /// @return `mnav_success`; `mnav_errorInvalid` for a NULL argument, a
    /// navmesh other than the field's or a polygon id never handed out;
    /// `mnav_errorOutside` for a polygon outside the region; `mnav_errorState`
    /// for nothing begun, a navmesh committed to since the work began, or work
    /// not yet ended; `mnav_errorStale` for a polygon whose tile was replaced
    /// or removed.
    /// @par Thread safety
    /// Safe from any thread. Any number of threads may read a field at once
    /// while no build runs on it.
    MNAV_NODISCARD MNAV_API mnavResult mnavNavFlow_GetFlow(const mnavNavFlow* field,
                                                           const mnavNavmesh* navmesh,
                                                           mnavPolygonId polygon,
                                                           mnavPolygonFlow* flowOut);

    /// Appends an arrow for each polygon of the field that has a way on
    /// (mnav_debugFlow): from the mean of the polygon's corners to the
    /// midpoint of its portal, or to the takeoff point where the way leaves
    /// by an off-mesh link, with two barbs a quarter of its length (at most
    /// half a meter) on the ground plane.
    ///
    /// @param field   The field.
    /// @param navmesh The navmesh the field was built on.
    /// @param buffer  The buffer appended to. Left as it was on any failure but
    ///                the buffer filling (mnav_errorCapacity), which writes what
    ///                fits and counts what the whole needs.
    /// @return `mnav_success`, appending nothing when nothing was begun;
    /// `mnav_errorInvalid` for a NULL argument, a navmesh other than the
    /// field's, or a buffer with a count out of range, an array missing or an
    /// origin not finite; `mnav_errorState` for a navmesh committed to since
    /// the work began, or work not yet ended; `mnav_errorCapacity` when the
    /// buffer filled, its counts saying what the whole needs.
    /// @par Thread safety
    /// Safe from any thread. Any number of threads may read a field at once
    /// while no build runs on it; the buffer is used by one thread at a
    /// time.
    MNAV_NODISCARD MNAV_API mnavResult mnavNavFlow_Debug(const mnavNavFlow* field,
                                                         const mnavNavmesh* navmesh,
                                                         mnavDebugBuffer* buffer);

#ifdef __cplusplus
}
#endif

#endif // MAUL_NAV_NAVFLOW_H
