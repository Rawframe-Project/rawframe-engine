// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The map a resource is planned with: the state each of its parts is in, as
// disjoint boxes of mips, layers and planes that cover the whole, and the
// passes that used and set each. A move to a state cuts the boxes it meets
// and makes the barriers.

#ifndef MAUL_RHI_SRC_PLAN_MAP_H
#define MAUL_RHI_SRC_PLAN_MAP_H

#include "device_core.h"

// The map of one resource during planning: its boxes in one half of the
// device's room while the next map is built in the other, the planes of
// the whole, and whether a limit was reached.
typedef struct mrhiPlanMap
{
    mrhiDevice* device;
    uint32_t resource;
    uint8_t planes;
    bool texture;
    mrhiBox* boxes;
    mrhiBox* next;
    uint32_t count;
    uint32_t nextCount;
    uint32_t half;
    // The code of the limit the map found full: 0 for none.
    mrhiDiagnosticCode full;
    // Whether the barriers a move makes are the library's.
    bool library;
    // The parts of the whole, which the boxes cover exactly once.
    uint64_t volume;
} mrhiPlanMap;

// The common part of two boxes: whether they meet, with it in out, in the
// first's state and tracking.
MRHI_NODISCARD bool mrhiMeetBoxes(const mrhiBox* a, const mrhiBox* b, mrhiBox* out);

// Orders a pass after the passes of other classes a part's tracking
// names.
void mrhiFollowPasses(mrhiFramePass* pass, const uint32_t* passes);

// Starts the map of a resource, by its slot plus one, whose whole is in one
// state.
mrhiPlanMap mrhiStartMap(mrhiDevice* device, uint32_t resource, bool texture, const mrhiBox* whole);

// Moves a part of the map to a state, before a pass or at the frame's end
// (pass 0): barriers from every state it meets, at the end only from
// other states. Before a pass, the pass follows the other classes' users
// of each part it races, and the passes that set each other part's state;
// a part it changes or writes is then set by it alone.
void mrhiMoveInMap(mrhiPlanMap* map, uint32_t pass, mrhiBox cut);

// Whether the barriers that are the program's have reached its limit.
MRHI_NODISCARD bool mrhiIsBarrierBudgetFull(const mrhiDevice* device);

#endif // MAUL_RHI_SRC_PLAN_MAP_H
