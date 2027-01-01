// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// FBX skins: what other importer parts ask of them.

#ifndef MAUL_ANIM_SRC_FBX_SKIN_H
#define MAUL_ANIM_SRC_FBX_SKIN_H

#include "fbx_document.h"
#include "fbx_work.h"

#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

// Whether a skin links models and every one is a bone of the skeleton;
// false where the work runs out.
MANI_NODISCARD bool maniFbxSkinWithin(const maniFbx* fbx, uint32_t skin, maniFbxWork* work,
                                      const maniSkeleton* skeleton);

// A skin's clusters linking a model, in connection order: its joints,
// as maniBuildFbxSkin numbers them. Counted with clusters NULL.
uint32_t maniFbxSkinClusters(const maniFbx* fbx, uint32_t skin, uint32_t* clusters);

#endif // MAUL_ANIM_SRC_FBX_SKIN_H
