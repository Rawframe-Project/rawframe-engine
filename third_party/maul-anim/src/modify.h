// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Bone modifiers' check and application, shared by maniPose_ApplyModifiers
// and the graph's modify node.

#ifndef MAUL_ANIM_SRC_MODIFY_H
#define MAUL_ANIM_SRC_MODIFY_H

#include "maul-anim/base.h"
#include "maul-anim/modify.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdint.h>

// mani_success when every modifier is valid for a skeleton of boneCount
// bones (its bones in range, its kind, channels and numbers as
// maniPose_ApplyModifiers takes them); else its refusal, and the first
// refused modifier's index into wrongOut.
maniResult maniModifiersCheck(uint32_t boneCount, const maniModifier* modifiers, uint32_t count,
                              uint32_t* wrongOut);

// Checked modifiers applied in order to a pose of the skeleton that is
// not a difference.
void maniModifiersApply(maniPose* pose, const maniSkeleton* skeleton, const maniModifier* modifiers,
                        uint32_t count);

#endif // MAUL_ANIM_SRC_MODIFY_H
