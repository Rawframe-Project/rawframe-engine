// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The modify and foot lock nodes' JSON forms, read and written: each
// modifier an object naming its kind under "modifier", each locked foot
// an object, bones by name, a weight or release as a number or
// {"parameter": name}. Offline.

#ifndef MAUL_ANIM_SRC_GRAPH_JSON_MODIFY_H
#define MAUL_ANIM_SRC_GRAPH_JSON_MODIFY_H

#include "graph_json_read.h"
#include "graph_json_write.h"

#include "maul-anim/base.h"
#include "maul-anim/graphbuild.h"

#include <stdbool.h>
#include <stdint.h>

// A modify node's members (in the order kind, inputs, modifiers) into s:
// a list of 1 to MANI_MAX_GRAPH_MODIFIERS objects, each with
// "modifier" ("copy", "twist" or "limit") and "weight" (1 when left
// out). A copy: "source" and "target" bones, "channels" (a list of
// "rotation", "translation" and "scale"), "model" (false), and the
// offset's "translation" ([0, 0, 0]), "rotation" ([0, 0, 0, 1]) and
// "scale" ([1, 1, 1]). A twist: "source", "axis", "bones" and "shares"
// (lists of one length). A limit: "bone", "axis" ([0, 0, 0]), "limit"
// (a chain's limit object, none when left out), and "low" and "high"
// for a box, both or neither.
MANI_NODISCARD bool maniGraphJsonModify(maniGraphReader* r, const maniGraphScope* scope,
                                        const uint32_t* members, maniGraphModifyNodeSource* s);

// A modify node's members after its inputs, each modifier's members
// left out where they read as their defaults.
void maniGraphJsonPutModify(maniGraphWriter* w, const maniGraphSource* source,
                            const maniGraphModifyNodeSource* s);

// A foot lock node's members (in the order kind, inputs, feet, release,
// reset, position, rotation) into s: feet a list of 1 to MANI_MAX_FEET
// objects, each with "hip", "knee", "ankle", "planted" (a parameter),
// "pole" (none when left out) and "hinge" ([0, 0, 0]); release 0.2
// seconds and the parameters none when left out.
MANI_NODISCARD bool maniGraphJsonFootLock(maniGraphReader* r, const maniGraphScope* scope,
                                          const uint32_t* members, maniGraphFootLockNodeSource* s);

// A foot lock node's members after its inputs, those that read as their
// defaults left out.
void maniGraphJsonPutFootLock(maniGraphWriter* w, const maniGraphSource* source,
                              const maniGraphFootLockNodeSource* s);

#endif // MAUL_ANIM_SRC_GRAPH_JSON_MODIFY_H
