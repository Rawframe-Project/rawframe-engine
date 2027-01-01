// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The two-bone solve in its three steps, shared by the single solve and
// the batch: the chain's frames and shape from the pose, the model-space
// turns from the shape, the turns written back as local corrections.
// The batch takes the turns four chains at a time and must give these
// steps' bits for each chain.

#ifndef MAUL_ANIM_SRC_IK_TWO_BONE_H
#define MAUL_ANIM_SRC_IK_TWO_BONE_H

#include "ik_frame.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>

// A chain's frames and shape: its start's parent's model frame (the
// caller's, which must outlive the chain), its middle's parent's and
// middle's model frames, and the start-to-middle, middle-to-end and
// start-to-goal vectors after maniIkRescale. Nothing is copied that the
// single solve keeps in place.
typedef struct maniTwoBoneChain
{
    const maniIkFrame* startParent;
    maniIkFrame middleParent;
    maniIkFrame middle;
    maniVec3 v[3];
} maniTwoBoneChain;

// Whether a solve fits a usable pose of a checked skeleton.
MANI_NODISCARD bool maniTwoBoneValid(const maniPose* pose, const maniSkeleton* skeleton,
                                     const maniTwoBoneSolve* solve);

// A valid solve's chain, its start's parent's model frame given.
void maniTwoBoneFrames(const maniPose* pose, const maniSkeleton* skeleton,
                       const maniTwoBoneSolve* solve, const maniIkFrame* startParent,
                       maniTwoBoneChain* chain);

// The start's and middle's model-space turns, and whether the softened
// goal is within reach.
void maniTwoBoneTurns(const maniTwoBoneSolve* solve, const maniTwoBoneChain* chain,
                      maniQuat* turnStartOut, maniQuat* turnMiddleOut, bool* reachedOut);

// The turns as weighted local corrections of the start and middle.
void maniTwoBoneApply(maniPose* pose, const maniTwoBoneSolve* solve, const maniTwoBoneChain* chain,
                      maniQuat turnStart, maniQuat turnMiddle);

#endif // MAUL_ANIM_SRC_IK_TWO_BONE_H
