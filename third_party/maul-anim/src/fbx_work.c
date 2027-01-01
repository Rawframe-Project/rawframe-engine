// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The steps a call may take on an FBX document.

#include "fbx_work.h"

#include "fbx_value.h"

#include "maul-anim/build.h"

static const uint64_t kSteps = (uint64_t)1 << 26;

maniFbxWork maniFbxWorkOf(const maniFbx* fbx)
{
    return (maniFbxWork){kSteps + fbx->size};
}

void maniFbxAllow(maniFbxWork* work, uint64_t steps)
{
    work->left = steps < UINT64_MAX - work->left ? work->left + steps : UINT64_MAX;
}

bool maniFbxSpend(maniFbxWork* work, uint64_t steps)
{
    if (work == NULL)
    {
        return true;
    }
    bool enough = steps < work->left;
    work->left = enough ? work->left - steps : 0;
    return enough;
}

maniImportResult maniFbxStep(maniFbxWork* work, uint64_t steps)
{
    return maniFbxSpend(work, steps) ? maniFbxSuccess()
                                     : maniFbxFail(maniImportReasonBuild, 0, maniBuildReasonTiming);
}

uint64_t maniFbxChildSteps(const maniFbx* fbx, uint32_t node)
{
    uint64_t steps = 1;
    for (uint32_t c = node != MANI_FBX_NONE ? fbx->nodes[node].firstChild : MANI_FBX_NONE;
         c != MANI_FBX_NONE; c = fbx->nodes[c].next)
    {
        ++steps;
    }
    return steps;
}

uint64_t maniFbxPropertySteps(const maniFbx* fbx, uint32_t object)
{
    const maniFbxObject* o = &fbx->objects[object];
    return maniFbxChildSteps(fbx, o->properties) + maniFbxChildSteps(fbx, o->templateProperties);
}

uint64_t maniFbxNameSteps(const maniFbx* fbx, uint32_t property)
{
    const uint8_t* bytes = NULL;
    uint32_t length = 0;
    return maniFbxString(fbx, property, &bytes, &length) ? 1 + (uint64_t)length / 16 : 1;
}
