// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The shape a foot placement takes on a skeleton, shared by the
// placement and the graph builder's check of a foot placement node.

#ifndef MAUL_ANIM_SRC_IK_FEET_H
#define MAUL_ANIM_SRC_IK_FEET_H

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

// Whether count feet (1 to MANI_MAX_FEET) take the skeleton's bones as a
// placement does: each foot's hip, knee and ankle bones of the skeleton,
// the pelvis above every hip, each bone above the next, no foot's bones
// another's hip or above it; and an up finite and of a length above 0.
// Only the feet's bones are read.
MANI_NODISCARD bool maniFeetShapeValid(const maniSkeleton* skeleton, uint32_t pelvis, maniVec3 up,
                                       const maniFootSolve* feet, uint32_t count);

#endif // MAUL_ANIM_SRC_IK_FEET_H
