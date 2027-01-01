// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// What the chain solvers share: a chain's bones from its
// ends, its solve checked, its model frames recomposed below a turned
// bone as far as they are read, a turn applied to a bone within its
// limit, and the end's rotation and the weight applied once the chain is
// solved.

#ifndef MAUL_ANIM_SRC_IK_CHAIN_H
#define MAUL_ANIM_SRC_IK_CHAIN_H

#include "ik_frame.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

// A chain being solved: its bones from the root to the end, the frame
// of the root's parent, each bone's local frame as the pose holds it,
// the model frames of the first `fresh` bones (a turn leaves its bone's
// and those below it stale), each bone's axis (the next bone's rest
// offset, unit, zero for none), and the turning bones' input locals.
typedef struct maniIkChain
{
    uint32_t bones[MANI_MAX_IK_CHAIN_BONES];
    maniIkFrame locals[MANI_MAX_IK_CHAIN_BONES];
    maniIkFrame frames[MANI_MAX_IK_CHAIN_BONES];
    maniVec3 axes[MANI_MAX_IK_CHAIN_BONES];
    maniTransform before[MANI_MAX_IK_CHAIN_BONES];
    maniIkFrame top;
    uint32_t count;
    uint32_t fresh;
} maniIkChain;

// The chain's bones root first into bones; their count, or 0 when the
// root is not an ancestor of the end (or is the end) or the path passes
// MANI_MAX_IK_CHAIN_BONES.
uint32_t maniIkChainPath(const maniSkeleton* skeleton, uint32_t root, uint32_t end,
                         uint32_t* bones);

// Whether a chain's count - 1 limits, one per turning bone, are valid:
// known kinds, numbers in range, no hinge along its bone's axis.
MANI_NODISCARD bool maniIkChainLimitsValid(const maniSkeleton* skeleton, const uint32_t* bones,
                                           uint32_t count, const maniJointLimit* limits);

// Whether the root is an ancestor of the end on a path of more than
// MANI_MAX_IK_CHAIN_BONES bones: a chain past its bound.
MANI_NODISCARD bool maniIkChainPathPast(const maniSkeleton* skeleton, uint32_t root, uint32_t end);

// A chain solve checked against the pose: mani_errorInvalid for a NULL
// argument, mani_errorLimit for a chain
// past MANI_MAX_IK_CHAIN_BONES or more than MANI_MAX_IK_ITERATIONS
// iterations, mani_errorInvalid for bones not a chain, invalid limits or
// numbers out of range (a pole allowed when poles is true, a step when
// steps is), else mani_success.
maniResult maniIkChainCheck(const maniPose* pose, const maniSkeleton* skeleton,
                            const maniChainSolve* solve, bool poles, bool steps);

// The chain set up from the pose: bones, every frame, axes, input
// locals.
void maniIkChainBegin(maniIkChain* chain, const maniPose* pose, const maniSkeleton* skeleton,
                      const maniChainSolve* solve);

// The model frames of the chain's first count bones made fresh: the
// stale ones composed root first, each its parent's then its local. A
// solver asks for the frames it is about to read, so a sweep down the
// chain composes each a few times, not once for every bone above it.
void maniIkChainFrames(maniIkChain* chain, uint32_t count);

// Bone k, its parent's frame fresh, turned by a model-space turn, then
// limited; its frame and those below left stale.
void maniIkChainTurn(maniIkChain* chain, maniPose* pose, const maniSkeleton* skeleton,
                     const maniChainSolve* solve, uint32_t k, maniQuat turn);

// The end's origin, its frame fresh.
maniVec3 maniIkChainEnd(const maniIkChain* chain);

// The end turned toward the wanted rotation by its weight, then every
// turned bone's correction weighted on its input local; whether the end
// lies within the tolerance at full weight.
MANI_NODISCARD bool maniIkChainFinish(maniIkChain* chain, maniPose* pose,
                                      const maniChainSolve* solve);

#endif // MAUL_ANIM_SRC_IK_CHAIN_H
