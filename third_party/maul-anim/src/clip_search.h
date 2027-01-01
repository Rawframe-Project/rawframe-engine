// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Folding and the bit rate search by the shell metric.

#ifndef MAUL_ANIM_SRC_CLIP_SEARCH_H
#define MAUL_ANIM_SRC_CLIP_SEARCH_H

#include "clip_plan.h"

#include "maul-anim/base.h"

// Decides a plan: each bone channel folded to default or constant by the
// shell metric, then the sub-tracks numbered, and each animated one's rate
// in each segment. The float tracks are folded before.
maniResult maniSearchPlan(maniCompressPlan* p);

#endif // MAUL_ANIM_SRC_CLIP_SEARCH_H
