// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The context: the host's allocator and task system, the tables of the
// effects, instances, meshes, grids and layouts it owns, and the count of
// refused calls.

#ifndef MAUL_VFX_SRC_CONTEXT_H
#define MAUL_VFX_SRC_CONTEXT_H

#include "slots.h"
#include "tasks.h"

#include "maul-vfx/context.h"

struct mvfxContext
{
    mvfxAllocator allocator;
    mvfxTasks tasks;
    mvfxSlots effects;
    mvfxSlots instances;
    mvfxSlots meshes;
    mvfxSlots grids;
    mvfxSlots layouts;
    // How many instances the context has created, which seeds those whose
    // def gives no seed.
    uint64_t instancesCreated;
    // How many grids' values it has made or changed, their serials; how
    // many meshes' positions, theirs.
    uint64_t gridValues;
    uint64_t meshValues;
    // How many steps it has taken.
    uint64_t steps;
    // The particles its instances hold, against limits.particles (0 for no
    // budget).
    int64_t particlesHeld;
    int64_t particleBudget;
    // The host's wind (mvfxContext_SetWind), in the world's space, which
    // each instance takes at its step's start.
    float wind[3];
    // Atomic: outputs for several views may count it at once.
    _Atomic uint64_t misuse;
    // The host's allocator, which allocator's functions call; and how many
    // calls of host code the context is in (a step, whose tasks and host
    // modules are the host's, or an allocation): its own calls from host
    // code meanwhile are refused with mvfx_errorBusy. Atomic: instances step
    // on the host's threads.
    mvfxAllocator hostAllocator;
    _Atomic int32_t hostCalls;
};

// Counts one refused call against the context.
void mvfxCountMisuse(mvfxContext* context);

// Marks a call of host code begun and ended.
void mvfxEnterHost(mvfxContext* context);
void mvfxLeaveHost(mvfxContext* context);

// Whether a call of the context's comes from host code it is calling, and
// is refused: one misuse counted. False for NULL.
MVFX_NODISCARD bool mvfxRefusesHostCall(mvfxContext* context);

#endif
