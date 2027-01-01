// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The IK and foot placement nodes' JSON form, read and written: bones
// by name,
// goal and pole parameters by name, axes as [x, y, z], twist, soften,
// cone and weight as numbers or {"parameter": name}. Offline.

#ifndef MAUL_ANIM_SRC_GRAPH_JSON_IK_H
#define MAUL_ANIM_SRC_GRAPH_JSON_IK_H

#include "graph_json_read.h"
#include "graph_json_write.h"

#include "maul-anim/base.h"
#include "maul-anim/graphbuild.h"
#include "maul-anim/ik.h"

#include <stdbool.h>
#include <stdint.h>

// A two-bone node's members (values in members in the order kind,
// inputs, start, middle, end, goal, pole, hinge, twist, soften, weight,
// MANI_JSON_NONE when absent) into s: no pole, a zero hinge, twist 0,
// soften and weight 1 when left out.
MANI_NODISCARD bool maniGraphJsonTwoBone(maniGraphReader* r, const maniGraphScope* scope,
                                         const uint32_t* members, maniGraphTwoBoneNodeSource* s);

// An aim node's members (in the order kind, inputs, bones, goal,
// forward, shares, pole, offset, up, twist, cone, weight) into s: equal
// shares, no pole, zero offset and up, twist and cone 0 and weight 1 when
// left out. Bones are a list of 1 to MANI_MAX_AIM_BONES names, shares a
// list of as many numbers.
MANI_NODISCARD bool maniGraphJsonAim(maniGraphReader* r, const maniGraphScope* scope,
                                     const uint32_t* members, maniGraphAimNodeSource* s);

// A foot placement node's members (in the order kind, inputs, pelvis,
// feet, up, drop, tilt, soften) into s: up [0, 1, 0], drop and tilt 0,
// soften 1 when left out. Feet are a list of 1 to MANI_MAX_FEET objects
// of members hip, knee, ankle and ground, and normal, pole, hinge and
// weight (none, none, zero and 1 when left out).
MANI_NODISCARD bool maniGraphJsonFeet(maniGraphReader* r, const maniGraphScope* scope,
                                      const uint32_t* members, maniGraphFeetNodeSource* s);

// A two-bone, aim or foot placement node's members after its inputs:
// the shares, poles and normals when it has them, a hinge unless zero,
// every other member always.
void maniGraphJsonPutIk(maniGraphWriter* w, const maniGraphSource* source,
                        const maniGraphNodeSource* n);

// A chain node's members (in the order kind, inputs, root, end, goal,
// iterations, a FABRIK node's pole or a CCD node's step, rotation,
// tolerance, rotationWeight, weight, limits) into s: no pole, step 0, no
// rotation, tolerance 0, weights 1 and no limits when left out; limits a
// list of one object per turning bone.
MANI_NODISCARD bool maniGraphJsonChain(maniGraphReader* r, const maniGraphScope* scope,
                                       const uint32_t* members, bool fabrik,
                                       maniGraphChainNodeSource* s);

// A chain node's members after its inputs: its pole, rotation and
// limits when it has them, a CCD node's step, every other member always.
void maniGraphJsonPutChain(maniGraphWriter* w, const maniGraphSource* source,
                           const maniGraphNodeSource* n);

// A bone of the reader's skeleton by name.
MANI_NODISCARD bool maniGraphJsonBone(maniGraphReader* r, uint32_t value, uint32_t* out);

// [x, y, z] into v, v as it is when value is MANI_JSON_NONE.
MANI_NODISCARD bool maniGraphJsonVector(maniGraphReader* r, uint32_t value, maniVec3* v);

// A limit: {"kind": "none"}, {"kind": "cone", "cone": half angle,
// "twist": [low, high]} (the twist free when left out) or {"kind":
// "hinge", "axis": [x, y, z], "range": [low, high]}.
MANI_NODISCARD bool maniGraphJsonLimit(maniGraphReader* r, uint32_t object, maniJointLimit* l);

// A bone's name; ", key: [x, y, z]"; a limit's object.
void maniGraphJsonPutBone(maniGraphWriter* w, uint32_t bone);
void maniGraphJsonPutVector(maniGraphWriter* w, const char* key, maniVec3 v);
void maniGraphJsonPutLimit(maniGraphWriter* w, const maniJointLimit* l);

// ", key: [x, y, z]" unless every component is +0, the reader's when it
// is left out.
void maniGraphJsonPutVectorOr(maniGraphWriter* w, const char* key, maniVec3 v);

#endif // MAUL_ANIM_SRC_GRAPH_JSON_IK_H
