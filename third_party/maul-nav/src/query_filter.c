// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Query filters.

#include "query_filter.h"

#include "maul-nav/bake.h"
#include "maul-nav/base.h"
#include "maul-nav/query.h"

#include <math.h>
#include <stdint.h>

// Every walkable area type: all but area 0.
#define WALKABLE_AREAS (~(uint64_t)1)

#define ONES4  1.0f, 1.0f, 1.0f, 1.0f
#define ONES16 ONES4, ONES4, ONES4, ONES4

// The filter a NULL one stands for, mnavDefaultQueryFilter's: every
// walkable area at a cost of 1.
static const mnavQueryFilter s_default = {MNAV_QUERY_FILTER_COOKIE,
                                          {ONES16, ONES16, ONES16, ONES16},
                                          WALKABLE_AREAS,
                                          ~(uint64_t)0,
                                          {0},
                                          {ONES16, ONES16, ONES16, ONES16},
                                          false};

static_assert(sizeof(s_default.costs) == 64 * sizeof(float), "the default lists 64 costs");
static_assert(sizeof(s_default.kindCosts) == 64 * sizeof(float), "the default lists 64 factors");

// Whether every cost, entering cost and link factor lies within its
// bounds: one pass with no branch per area or kind, which a NaN fails, as
// it fails every ordered comparison.
MNAV_NODISCARD static bool AllWithin(const mnavQueryFilter* filter)
{
    int within = 1;
    for (int32_t a = 0; a < MNAV_AREA_TYPES; ++a)
    {
        float cost = filter->costs[a];
        float enter = filter->enterCosts[a];
        within &= (cost >= MNAV_MIN_AREA_COST) & (cost <= MNAV_MAX_AREA_COST) & (enter >= 0.0f) &
                  (enter <= MNAV_MAX_ENTER_COST);
    }
    for (int32_t k = 0; k < MNAV_LINK_KINDS; ++k)
    {
        float factor = filter->kindCosts[k];
        within &= (factor >= MNAV_MIN_AREA_COST) & (factor <= MNAV_MAX_AREA_COST);
    }
    return within != 0;
}

mnavResult mnavCheckFilter(const mnavQueryFilter* filter, const mnavQueryFilter** usable)
{
    if (filter == nullptr)
    {
        *usable = &s_default;
        return mnav_success;
    }
    if (filter->cookie != MNAV_QUERY_FILTER_COOKIE)
    {
        return mnav_errorInvalid;
    }
    if (AllWithin(filter))
    {
        *usable = filter;
        return mnav_success;
    }
    // Something is wrong: which status, in the order the costs are read.
    for (int32_t a = 0; a < MNAV_AREA_TYPES; ++a)
    {
        float cost = filter->costs[a];
        if (isnan(cost))
        {
            return mnav_errorInvalid;
        }
        if (cost < MNAV_MIN_AREA_COST || cost > MNAV_MAX_AREA_COST)
        {
            return mnav_errorLimit;
        }
    }
    for (int32_t a = 0; a < MNAV_AREA_TYPES; ++a)
    {
        float cost = filter->enterCosts[a];
        if (isnan(cost))
        {
            return mnav_errorInvalid;
        }
        if (cost < 0.0f || cost > MNAV_MAX_ENTER_COST)
        {
            return mnav_errorLimit;
        }
    }
    for (int32_t k = 0; k < MNAV_LINK_KINDS; ++k)
    {
        float factor = filter->kindCosts[k];
        if (isnan(factor))
        {
            return mnav_errorInvalid;
        }
        if (factor < MNAV_MIN_AREA_COST || factor > MNAV_MAX_AREA_COST)
        {
            return mnav_errorLimit;
        }
    }
    *usable = filter;
    return mnav_success;
}

double mnavCheapest(const mnavQueryFilter* filter)
{
    // In binary32, as the costs are, with no branch per area: the least is
    // the same value either way.
    float cheapest = INFINITY;
    for (int32_t a = 1; a < MNAV_AREA_TYPES; ++a)
    {
        float cost = ((filter->areas >> a) & 1u) != 0 ? filter->costs[a] : INFINITY;
        cheapest = cost < cheapest ? cost : cheapest;
    }
    // With nothing included only the start polygon is usable and the
    // heuristic never matters; 1 keeps it finite.
    return cheapest < INFINITY ? (double)cheapest : 1.0;
}

bool mnavEntersDear(const mnavQueryFilter* filter)
{
    for (int32_t a = 1; a < MNAV_AREA_TYPES; ++a)
    {
        if (mnavIncludes(filter, (mnavAreaType)a) && filter->enterCosts[a] > 0.0f)
        {
            return true;
        }
    }
    return false;
}

bool mnavCrosses(const mnavQueryFilter* filter, mnavLinkKind kind)
{
    return (uint32_t)kind < MNAV_LINK_KINDS && ((filter->kinds >> kind) & 1u) != 0;
}
