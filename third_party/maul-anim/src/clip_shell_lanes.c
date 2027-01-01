// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The shell metric's matrices of a skeleton's bones, eight samples at a
// time.

#include "clip_shell_lanes.h"

#include "clip_shell.h"
#include "skeleton_view.h"

void maniShellBoneLanes(const maniSkeleton* skeleton, uint32_t bone, bool additive,
                        const maniShellParts* p, maniShellLanes* out)
{
    if (!additive)
    {
        maniShellLocalLanes(p, out);
        return;
    }
    maniShellParts over;
    for (uint32_t l = 0; l < MANI_SHELL_LANES; ++l)
    {
        maniTransform t = maniShellAbsolute(skeleton, bone, true, maniShellGetPart(p, l));
        maniShellSetPart(&over, l, &t);
    }
    maniShellLocalLanes(&over, out);
}

void maniShellUnderLanes(const maniSkeleton* skeleton, const maniShellLanes* row, uint32_t bone,
                         const maniShellLanes* local, maniShellLanes* out)
{
    uint32_t parent = maniSkeletonParentInline(skeleton, bone);
    if (parent == MANI_NO_BONE)
    {
        *out = *local;
        return;
    }
    maniShellMulLanes(&row[parent], local, out);
}
