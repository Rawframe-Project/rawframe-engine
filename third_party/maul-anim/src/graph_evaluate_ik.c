// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// IK and full-body nodes evaluated: goals and
// settings read from the node's words and the instance's parameters, the
// solve run on a copy of the input, the input given when a crafted file's
// bones or settings are refused.

#include "graph_evaluate_ik.h"

#include "bytes.h"
#include "graph_body.h"
#include "graph_chain.h"
#include "graph_file.h"
#include "graph_instance.h"
#include "graph_lock.h"
#include "graph_modify.h"
#include "graph_subset.h"
#include "ik_chain.h"
#include "modify.h"
#include "pose_memory.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/bodyik.h"
#include "maul-anim/ik.h"
#include "maul-anim/modify.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// A vec3 parameter's value, or zero for none (also past the count).
static maniVec3 Vector(const maniGraphEvaluation* e, uint32_t parameter)
{
    const maniGraphValue* v = maniGraphEvalValue(e, parameter);
    if (v == NULL)
    {
        return (maniVec3){0.0f, 0.0f, 0.0f};
    }
    return (maniVec3){v->f[0], v->f[1], v->f[2]};
}

// A quat parameter's value, or no turn for none (also past the count).
static maniQuat Rotation(const maniGraphEvaluation* e, uint32_t parameter)
{
    const maniGraphValue* v = maniGraphEvalValue(e, parameter);
    if (v == NULL)
    {
        return (maniQuat){0.0f, 0.0f, 0.0f, 1.0f};
    }
    return (maniQuat){v->f[0], v->f[1], v->f[2], v->f[3]};
}

// A binary32 data word.
static float Number(const maniGraphEvaluation* e, uint32_t at)
{
    uint32_t bits = maniGraphEvalWord(e, at);
    float value = 0.0f;
    memcpy(&value, &bits, sizeof value);
    return value;
}

// Three binary32 data words from at.
static maniVec3 Axis(const maniGraphEvaluation* e, uint32_t at)
{
    float f[3];
    for (uint32_t k = 0; k < 3; ++k)
    {
        uint32_t bits = maniGraphEvalWord(e, at + k);
        memcpy(&f[k], &bits, sizeof bits);
    }
    return (maniVec3){f[0], f[1], f[2]};
}

// A scalar clamped from low to high (a parameter's value may lie past).
static float Clamped(const maniGraphEvaluation* e, uint32_t at, float low, float high)
{
    float v = maniGraphEvalScalar(e, at);
    return v < low ? low : (v > high ? high : v);
}

// The input of an IK node copied to out; false with none (out then
// neutral) or a weight of 0 at data word weightAt.
MANI_NODISCARD static bool IkInput(const maniGraphEvaluation* e, const uint8_t* record,
                                   uint32_t weightAt, maniPose* out)
{
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return false;
    }
    maniPoseCopy(out, input);
    return Clamped(e, weightAt, 0.0f, 1.0f) > 0.0f;
}

// A two-bone node: its input with its chain solved; the input when the
// solve refuses (a crafted file's bones not each an ancestor of the
// next).
void maniGraphEvaluateTwoBone(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    uint32_t d = maniLoadU32(record + 12);
    if (!IkInput(e, record, d + maniGraphTwoBoneWeight, out))
    {
        return;
    }
    maniTwoBoneSolve s = {maniGraphEvalWord(e, d),
                          maniGraphEvalWord(e, d + 1),
                          maniGraphEvalWord(e, d + 2),
                          Vector(e, maniGraphEvalWord(e, d + maniGraphTwoBoneGoal)),
                          Vector(e, maniGraphEvalWord(e, d + maniGraphTwoBonePole)),
                          Axis(e, d + maniGraphTwoBoneHinge),
                          maniGraphEvalScalar(e, d + maniGraphTwoBoneTwist),
                          Clamped(e, d + maniGraphTwoBoneSoften, 0.0f, 1.0f),
                          Clamped(e, d + maniGraphTwoBoneWeight, 0.0f, 1.0f)};
    (void)maniPose_SolveTwoBone(out, e->binding->skeleton, &s, NULL);
}

// An aim node: its input with its bones aimed; the input when the solve
// refuses.
void maniGraphEvaluateAim(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    uint32_t d = maniLoadU32(record + 12);
    if (!IkInput(e, record, d + maniGraphAimWeight, out))
    {
        return;
    }
    maniAimSolve s = {.count = maniGraphEvalWord(e, d),
                      .goal = Vector(e, maniGraphEvalWord(e, d + maniGraphAimGoal)),
                      .pole = Vector(e, maniGraphEvalWord(e, d + maniGraphAimPole)),
                      .forward = Axis(e, d + maniGraphAimForward),
                      .offset = Axis(e, d + maniGraphAimOffset),
                      .up = Axis(e, d + maniGraphAimUp),
                      .twist = maniGraphEvalScalar(e, d + maniGraphAimTwist),
                      .cone = Clamped(e, d + maniGraphAimCone, 0.0f, MANI_AIM_MAX_CONE),
                      .weight = Clamped(e, d + maniGraphAimWeight, 0.0f, 1.0f)};
    for (uint32_t k = 0; k < MANI_MAX_AIM_BONES; ++k)
    {
        uint32_t bits = maniGraphEvalWord(e, d + maniGraphAimShares + k);
        s.bones[k] = maniGraphEvalWord(e, d + maniGraphAimBones + k);
        memcpy(&s.shares[k], &bits, sizeof bits);
    }
    (void)maniPose_SolveAim(out, e->binding->skeleton, &s, NULL);
}

// A chain node: its input with its chain solved; the input when the
// solve refuses (a crafted file's bones not a chain) or its limits are
// not one per turning bone of the bound skeleton's path.
void maniGraphEvaluateChain(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out,
                            bool fabrik)
{
    uint32_t d = maniLoadU32(record + 12);
    if (!IkInput(e, record, d + maniGraphChainWeight, out))
    {
        return;
    }
    const maniSkeleton* skeleton = e->binding->skeleton;
    uint32_t bones[MANI_MAX_IK_CHAIN_BONES];
    uint32_t path =
        maniIkChainPath(skeleton, maniGraphEvalWord(e, d), maniGraphEvalWord(e, d + 1), bones);
    uint32_t count = maniGraphEvalWord(e, d + maniGraphChainLimitCount);
    if (count != 0 && (count >= MANI_MAX_IK_CHAIN_BONES || count + 1 != path))
    {
        return;
    }
    maniJointLimit limits[MANI_MAX_IK_CHAIN_BONES] = {0};
    for (uint32_t k = 0; k < count; ++k)
    {
        limits[k] = maniGraphChainLimit(e->graph, d, k);
    }
    uint32_t rotation = maniGraphEvalWord(e, d + maniGraphChainRotation);
    maniChainSolve s = {.root = maniGraphEvalWord(e, d),
                        .end = maniGraphEvalWord(e, d + 1),
                        .limits = count > 0 ? limits : NULL,
                        .goal = Vector(e, maniGraphEvalWord(e, d + maniGraphChainGoal)),
                        .pole = Vector(e, maniGraphEvalWord(e, d + maniGraphChainPole)),
                        .rotation = Rotation(e, rotation),
                        .iterations = maniGraphEvalWord(e, d + maniGraphChainIterations),
                        .tolerance = Number(e, d + maniGraphChainTolerance),
                        .step = Number(e, d + maniGraphChainStep),
                        .rotationWeight =
                            rotation != MANI_NO_PARAMETER
                                ? Clamped(e, d + maniGraphChainRotationWeight, 0.0f, 1.0f)
                                : 0.0f,
                        .weight = Clamped(e, d + maniGraphChainWeight, 0.0f, 1.0f)};
    (void)(fabrik ? maniPose_SolveFabrik(out, skeleton, &s, NULL)
                  : maniPose_SolveCcd(out, skeleton, &s, NULL));
}

// Effector k of the body node whose words begin at d, its goals and
// weights the parameters' values now.
static maniBodyEffector Effector(const maniGraphEvaluation* e, uint32_t d, uint32_t k)
{
    uint32_t at = maniGraphBodyEffectorAt(d, k);
    return (maniBodyEffector){
        .bone = maniGraphEvalWord(e, at + maniGraphEffectorBone),
        .position = Vector(e, maniGraphEvalWord(e, at + maniGraphEffectorPosition)),
        .rotation = Rotation(e, maniGraphEvalWord(e, at + maniGraphEffectorRotation)),
        .positionWeight = Clamped(e, at + maniGraphEffectorPositionWeight, 0.0f, 1.0f),
        .rotationWeight = Clamped(e, at + maniGraphEffectorRotationWeight, 0.0f, 1.0f),
        .strength = Number(e, at + maniGraphEffectorStrength),
        .pullChain = Number(e, at + maniGraphEffectorPull)};
}

// A full-body node: its input with the body solved, its effectors,
// settings and the solve's scratch laid in the instance's room from a
// 16-byte boundary; the input when the solve refuses (a crafted file's
// bones not a part the solve takes, a goal not finite, a room short), or
// when its effectors or settings are more than the solve takes (the bytes
// changed since the open).
void maniGraphEvaluateBody(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out,
                           bool sdls)
{
    uint32_t d = maniLoadU32(record + 12);
    if (!IkInput(e, record, d + maniGraphBodyWeight, out))
    {
        return;
    }
    uint32_t count = maniGraphEvalWord(e, d + maniGraphBodyEffectorCount);
    uint32_t settings = maniGraphEvalWord(e, d + maniGraphBodySettingCount);
    if (count > MANI_MAX_BODY_IK_EFFECTORS || settings > MANI_MAX_BODY_IK_BONES)
    {
        return;
    }
    uint8_t* room = (uint8_t*)e->instance + e->instance->roomAt;
    size_t at = (16u - (uintptr_t)room % 16u) % 16u;
    maniBodyEffector* effectors = (void*)(room + at);
    at += maniGraphBodyRounded(count * sizeof(maniBodyEffector));
    maniBodyBone* bones = (void*)(room + at);
    at += maniGraphBodyRounded(settings * sizeof(maniBodyBone));
    // The room holds every body node's arrays (maniGraphBodyRoom); the
    // check keeps a room short of them from being written past.
    size_t have = e->instance->cachesAt - e->instance->roomAt;
    if (at > have)
    {
        return;
    }
    for (uint32_t k = 0; k < count; ++k)
    {
        effectors[k] = Effector(e, d, k);
    }
    for (uint32_t k = 0; k < settings; ++k)
    {
        bones[k] = maniGraphBodySetting(e->graph, d, k);
    }
    const maniBodySolve s = {.top = maniGraphEvalWord(e, d + maniGraphBodyTop),
                             .topMode =
                                 (maniBodyTopMode)maniGraphEvalWord(e, d + maniGraphBodyMode),
                             .effectors = effectors,
                             .bones = bones,
                             .effectorCount = count,
                             .boneCount = settings,
                             .iterations = maniGraphEvalWord(e, d + maniGraphBodyIterations),
                             .stretch = maniGraphEvalWord(e, d + maniGraphBodyStretch) != 0,
                             .tolerance = Number(e, d + maniGraphBodyTolerance),
                             .weight = Clamped(e, d + maniGraphBodyWeight, 0.0f, 1.0f)};
    const maniSkeleton* skeleton = e->binding->skeleton;
    (void)(sdls ? maniPose_SolveBodySdls(out, skeleton, &s, room + at, have - at, NULL)
                : maniPose_SolveBodyXpbd(out, skeleton, &s, room + at, have - at, NULL));
}

// A foot placement node: its input with its feet placed; the input when
// the placement refuses (a crafted file's bones out of order, an up of
// length 0). A normal of length 0 (none, or a parameter not yet set)
// reads as flat ground.
void maniGraphEvaluateFeet(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    uint32_t d = maniLoadU32(record + 12);
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    maniPoseCopy(out, input);
    maniVec3 up = Axis(e, d + maniGraphFeetUp);
    uint32_t count = maniGraphEvalWord(e, d);
    count = count < MANI_MAX_FEET ? count : MANI_MAX_FEET;
    maniFootSolve feet[MANI_MAX_FEET];
    for (uint32_t k = 0; k < count; ++k)
    {
        uint32_t f = d + maniGraphFeetFeet + k * MANI_GRAPH_FOOT_WORDS;
        maniVec3 normal = Vector(e, maniGraphEvalWord(e, f + maniGraphFootNormal));
        bool flat = normal.x == 0.0f && normal.y == 0.0f && normal.z == 0.0f;
        feet[k] = (maniFootSolve){maniGraphEvalWord(e, f),
                                  maniGraphEvalWord(e, f + 1),
                                  maniGraphEvalWord(e, f + 2),
                                  Vector(e, maniGraphEvalWord(e, f + maniGraphFootGround)),
                                  flat ? up : normal,
                                  Vector(e, maniGraphEvalWord(e, f + maniGraphFootPole)),
                                  Axis(e, f + maniGraphFootHinge),
                                  Clamped(e, f + maniGraphFootWeight, 0.0f, 1.0f)};
    }
    maniFeetSolve s = {maniGraphEvalWord(e, d + maniGraphFeetPelvis),
                       up,
                       feet,
                       count,
                       Clamped(e, d + maniGraphFeetDrop, 0.0f, HUGE_VALF),
                       Clamped(e, d + maniGraphFeetTilt, 0.0f, MANI_FEET_MAX_TILT),
                       Clamped(e, d + maniGraphFeetSoften, 0.0f, 1.0f)};
    (void)maniPose_PlaceFeet(out, e->binding->skeleton, &s, NULL, NULL);
}

// A modify node: its input with its modifiers applied, the weights'
// parameters clamped to [0, 1]; the input when the modifiers are refused
// (the bytes changed since the open).
void maniGraphEvaluateModify(const maniGraphEvaluation* e, const uint8_t* record, maniPose* out)
{
    uint32_t d = maniLoadU32(record + 12);
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    maniPoseCopy(out, input);
    const maniGraph* g = e->graph;
    uint32_t count = maniGraphWord(g, d);
    count = count < MANI_MAX_GRAPH_MODIFIERS ? count : MANI_MAX_GRAPH_MODIFIERS;
    maniModifier modifiers[MANI_MAX_GRAPH_MODIFIERS];
    maniGraphHeldTwist held[MANI_MAX_GRAPH_MODIFIERS];
    bool flagsOk = true;
    for (uint32_t k = 0; k < count; ++k)
    {
        uint32_t m = d + 1 + k * MANI_GRAPH_MODIFIER_WORDS;
        float weight = maniGraphEvalScalar(e, m + maniGraphModifierWeight);
        weight = weight > 0.0f ? (weight < 1.0f ? weight : 1.0f) : 0.0f;
        bool ok = true;
        maniGraphModifierRead(g, m, weight, &modifiers[k], &held[k], &ok);
        flagsOk = flagsOk && ok;
    }
    const maniSkeleton* skeleton = e->binding->skeleton;
    uint32_t wrong = 0;
    if (flagsOk && maniModifiersCheck(maniSkeleton_GetBoneCount(skeleton), modifiers, count,
                                      &wrong) == mani_success)
    {
        maniModifiersApply(out, skeleton, modifiers, count);
    }
}

// Whether a bone is the plan's (every bone without one); the plan's
// list increases.
MANI_NODISCARD static bool Planned(const maniGraphEvaluation* e, uint32_t bone)
{
    if (e->plan == NULL)
    {
        return true;
    }
    const uint32_t* list = maniGraphSubsetList(e->plan);
    for (uint32_t k = 0; k < e->plan->count && list[k] <= bone; ++k)
    {
        if (list[k] == bone)
        {
            return true;
        }
    }
    return false;
}

// A foot lock node: its input with its feet held; the input as it is
// without a block that fits. A foot whose bones lie past the skeleton
// (the bytes changed since the open), or under a subset whose ankle is
// not planned, is left as its input has it, its hold kept.
void maniGraphEvaluateFootLock(const maniGraphEvaluation* e, uint32_t p, const uint8_t* record,
                               maniPose* out)
{
    uint32_t d = maniLoadU32(record + 12);
    const maniPose* input = maniGraphEvalInput(e, record, 0);
    if (input == NULL)
    {
        maniGraphEvalNeutral(e, out, false);
        return;
    }
    maniPoseCopy(out, input);
    uint32_t* block = maniGraphNodeBlock(e->instance, p);
    if (block == NULL)
    {
        return;
    }
    const maniSkeleton* skeleton = e->binding->skeleton;
    uint32_t bones = maniSkeleton_GetBoneCount(skeleton);
    uint32_t count = maniGraphEvalWord(e, d);
    count = count < MANI_MAX_FEET ? count : MANI_MAX_FEET;
    maniGraphLockFoot feet[MANI_MAX_FEET];
    for (uint32_t k = 0; k < count; ++k)
    {
        uint32_t f = d + maniGraphLockFeet + k * MANI_GRAPH_LOCKED_FOOT_WORDS;
        const maniGraphValue* planted =
            maniGraphEvalValue(e, maniGraphEvalWord(e, f + maniGraphLockedPlanted));
        uint32_t leg[3] = {maniGraphEvalWord(e, f), maniGraphEvalWord(e, f + 1),
                           maniGraphEvalWord(e, f + 2)};
        bool inside = leg[0] < bones && leg[1] < bones && leg[2] < bones;
        feet[k] = (maniGraphLockFoot){leg[0],
                                      leg[1],
                                      leg[2],
                                      planted != NULL && planted->f[0] >= 0.5f,
                                      inside && Planned(e, leg[2]),
                                      Vector(e, maniGraphEvalWord(e, f + maniGraphLockedPole)),
                                      Axis(e, f + maniGraphLockedHinge)};
    }
    maniVec3 position = Vector(e, maniGraphEvalWord(e, d + maniGraphLockPosition));
    const maniGraphValue* rotation =
        maniGraphEvalValue(e, maniGraphEvalWord(e, d + maniGraphLockRotation));
    maniQuat turn = rotation != NULL ? maniQuatNormalize((maniQuat){rotation->f[0], rotation->f[1],
                                                                    rotation->f[2], rotation->f[3]})
                                     : (maniQuat){0.0f, 0.0f, 0.0f, 1.0f};
    maniGraphLockPose(block, feet, count, maniGraphEvalScalar(e, d + maniGraphLockRelease),
                      position, turn, skeleton, out);
}
