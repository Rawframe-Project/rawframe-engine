// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Foot lock nodes' words: a node's data words checked on open, its block
// in an instance (the time its updates gave, each foot's hold) checked
// when a saved state restores it, and its step.

#ifndef MAUL_ANIM_SRC_GRAPH_LOCK_H
#define MAUL_ANIM_SRC_GRAPH_LOCK_H

#include "graph_file.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

// A block: the seconds its updates gave since it last stepped (binary64,
// low word first, not negative), then MANI_MAX_FEET holds of
// MANI_GRAPH_HOLD_WORDS: whether the foot is held planted (0 or 1), the
// hold's weight (binary32 in [0, 1], 1 while planted), and its ankle's
// world origin (three binary32) and rotation (four, kept normalized);
// origin and rotation all zero at weight 0.
#define MANI_GRAPH_HOLD_WORDS       9u
#define MANI_GRAPH_LOCK_BLOCK_WORDS (2u + MANI_GRAPH_HOLD_WORDS * MANI_MAX_FEET)
enum
{
    maniGraphLockPending = 0,
    maniGraphLockHolds = 2,
    maniGraphHoldWeight = 1,
    maniGraphHoldOrigin = 2,
    maniGraphHoldRotation = 5,
};

// A foot as the step takes it: its leg, whether it is planted, its pole
// (model space, zero for none) and hinge; active false for a foot the
// step leaves alone, its hold kept (outside a subset's bones).
typedef struct maniGraphLockFoot
{
    uint32_t hip;
    uint32_t knee;
    uint32_t ankle;
    bool planted;
    bool active;
    maniVec3 pole;
    maniVec3 hinge;
} maniGraphLockFoot;

// The first wrong data word of the node whose words begin at data and
// whose block starts at block, or UINT32_MAX: a count from 1 to
// MANI_MAX_FEET, a release a float parameter or a finite number at least
// 0, a reset trigger, a vec3 position and a quat rotation (each or none),
// the block's word; each foot's bones of the skeleton, a float planted,
// a vec3 pole or none and a finite hinge; the words of the feet past the
// count 0.
uint32_t maniGraphLockValid(const maniGraph* g, uint32_t data, uint32_t block);

// The first wrong word of a saved block (little-endian words at bytes),
// or UINT32_MAX: the time finite and not negative; each hold's planted
// word 0 or 1, its weight in [0, 1] (1 when planted), its origin and
// rotation all zero at weight 0, else finite with the rotation of length
// 1 within binary32's drift.
uint32_t maniGraphSavedLockValid(const uint8_t* bytes);

// Adds seconds to the time the node's block keeps.
void maniGraphLockAdd(uint32_t* block, double seconds);

// Drops every hold and the time kept.
void maniGraphResetLock(uint32_t* block);

// Steps the block by the time it keeps and holds the feet in pose, a
// pose of the skeleton holding the node's input: a planted foot not yet
// held takes its ankle's place (in the world, through the placement) as
// its hold, or where a fading hold has it; a held foot that lifts starts
// fading, by the time over release seconds (at once for release 0 or
// below); each foot with a hold of weight above 0 is solved onto it by
// that weight, its leg as a two-bone solve and its ankle's rotation
// turned toward the hold's. A leg the solve refuses (a crafted file's
// bones out of order) is left as it is.
void maniGraphLockPose(uint32_t* block, const maniGraphLockFoot* feet, uint32_t count,
                       float release, maniVec3 position, maniQuat rotation,
                       const maniSkeleton* skeleton, maniPose* pose);

#endif // MAUL_ANIM_SRC_GRAPH_LOCK_H
