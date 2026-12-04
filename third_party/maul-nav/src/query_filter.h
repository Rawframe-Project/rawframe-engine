// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Query filters: checking them and reading them.

#ifndef MAUL_NAV_SRC_QUERY_FILTER_H
#define MAUL_NAV_SRC_QUERY_FILTER_H

#include "maul-nav/bake.h"
#include "maul-nav/base.h"
#include "maul-nav/query.h"

#include <stdint.h>

// Checks a caller's filter, NULL for the default, and points usable at the
// filter to use: mnav_errorInvalid for one not built from
// mnavDefaultQueryFilter or with a NaN cost, entering cost or link factor,
// mnav_errorLimit for a cost or link factor past MNAV_MIN_AREA_COST or
// MNAV_MAX_AREA_COST or an entering cost below 0 or past
// MNAV_MAX_ENTER_COST, an infinity included.
mnavResult mnavCheckFilter(const mnavQueryFilter* filter, const mnavQueryFilter** usable);

// Whether a filter includes an area type. No polygon has area 0. Inline:
// every search step asks it.
MNAV_NODISCARD static inline bool mnavIncludes(const mnavQueryFilter* filter, mnavAreaType area)
{
    return area < MNAV_AREA_TYPES && ((filter->areas >> area) & 1u) != 0;
}

// What a step from an area into another costs on top of its length: the
// entered area's entering cost, 0 within one area. Inline: every search
// step asks it.
static inline double mnavEnterCost(const mnavQueryFilter* filter, mnavAreaType from,
                                   mnavAreaType to)
{
    return from != to && to < MNAV_AREA_TYPES ? (double)filter->enterCosts[to] : 0.0;
}

// What crossing a link costs under a filter: its declared cost times its
// kind's factor, a product of two binary32 values and so exact in a
// double. The kind is one a link def was checked to hold.
static inline double mnavLinkCost(const mnavQueryFilter* filter, mnavLinkKind kind, float cost)
{
    return (double)cost * (double)filter->kindCosts[(uint32_t)kind % MNAV_LINK_KINDS];
}

// Whether entering an area the filter includes costs anything.
MNAV_NODISCARD bool mnavEntersDear(const mnavQueryFilter* filter);

// Whether a filter lets the agent cross links of a kind.
MNAV_NODISCARD bool mnavCrosses(const mnavQueryFilter* filter, mnavLinkKind kind);

// The lowest cost among the areas a filter includes, 1 when it includes
// none.
double mnavCheapest(const mnavQueryFilter* filter);

#endif // MAUL_NAV_SRC_QUERY_FILTER_H
