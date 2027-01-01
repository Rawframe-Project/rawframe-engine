// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The aim's steps shared by the single solve and the batch: the check of
// a solve, an aim solved under its first bone's parent's model frame,
// and the aim's line through the offset point. The batch takes the
// common aims four at a time and must give these steps' bits for each.

#ifndef MAUL_ANIM_SRC_IK_AIM_H
#define MAUL_ANIM_SRC_IK_AIM_H

#include "ik_frame.h"

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>

// maniPose_SolveAim's result for a solve, the pose aside: the solve's
// bones, numbers and ranges.
maniResult maniAimCheck(const maniSkeleton* skeleton, const maniAimSolve* s);

// A checked aim solved on a usable pose, its first bone's parent's model
// frame given (maniIkParentModel's bits); *reachedOut as
// maniPose_SolveAim's when not NULL.
void maniAimSolveUnder(maniPose* pose, const maniSkeleton* skeleton, const maniAimSolve* solve,
                       const maniIkFrame* parent, bool* reachedOut);

#endif // MAUL_ANIM_SRC_IK_AIM_H
