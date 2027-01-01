// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A bound on the work one call does on a document. A small file can name any
// amount: clips of days, a thousand layers on a bone, one curve under a
// thousand stacks. So each call that reads or plays animations counts its
// steps as it takes them, and ends where it has taken its share.

#ifndef MAUL_ANIM_SRC_FBX_WORK_H
#define MAUL_ANIM_SRC_FBX_WORK_H

#include "fbx_document.h"

#include "maul-anim/base.h"
#include "maul-anim/import.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The steps a call may still take. A step is a model or a channel evaluated
// at a sample, or something read on the way there: a key, a property or a
// connection looked at.
typedef struct maniFbxWork
{
    uint64_t left;
} maniFbxWork;

// A call's share: 67,108,864 steps, and one for each byte of the document.
maniFbxWork maniFbxWorkOf(const maniFbx* fbx);

// More steps, for what the call stores in the host's memory.
void maniFbxAllow(maniFbxWork* work, uint64_t steps);

// Takes steps; false where too few are left, and then none are. A call
// without a bound has NULL for its work.
MANI_NODISCARD bool maniFbxSpend(maniFbxWork* work, uint64_t steps);

// maniFbxSpend as a result: success, or refused (Build, item: Timing).
maniImportResult maniFbxStep(maniFbxWork* work, uint64_t steps);

// The steps of a search among a node's children, and among an object's
// properties and its template's.
uint64_t maniFbxChildSteps(const maniFbx* fbx, uint32_t node);
uint64_t maniFbxPropertySteps(const maniFbx* fbx, uint32_t object);

// The steps of reading a name, a string property.
uint64_t maniFbxNameSteps(const maniFbx* fbx, uint32_t property);

#endif // MAUL_ANIM_SRC_FBX_WORK_H
