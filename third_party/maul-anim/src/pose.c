// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A pose's memory: a 64-byte header, then the local transforms per
// component in groups of eight bones (translation x, y, z, rotation x, y,
// z, w, scale x, y, z: ten runs of eight floats a group), then the model
// matrices, twelve floats a bone. Padding bones in the last group hold
// the identity, so passes over whole groups read finite values.

#include "maul-anim/pose.h"

#include "affine_lanes.h"
#include "bytes.h"
#include "decompose.h"
#include "fpenv.h"
#include "invariant.h"
#include "pose_memory.h"
#include "simd.h"
#include "skeleton_view.h"
#include "vecmath.h"

#include "maul-anim/base.h"
#include "maul-anim/skeleton.h"

#include <string.h>

enum
{
    kHeaderSize = 64,
    kGroupBones = 8,
    kComponents = 10,
    kGroupFloats = kGroupBones * kComponents,
    kModelFloats = 12,
    // "MPOS": marks memory maniInitPose made.
    kPoseTag = 0x534F504Du,
};

struct maniPose
{
    uint32_t tag;
    uint32_t boneCount;
    uint32_t groups;
    uint32_t modelCurrent;
    uint64_t identity;
    // 1 for a difference, 0 for a pose of the skeleton.
    uint32_t difference;
    uint8_t reserved[kHeaderSize - 28];
};

static_assert(sizeof(struct maniPose) == kHeaderSize, "the header is 64 bytes");
static_assert(kHeaderSize == MANI_POSE_HEADER_SIZE && kGroupBones == MANI_POSE_GROUP_BONES &&
                  kComponents == MANI_POSE_COMPONENTS,
              "pose_memory.h describes this layout");

static const maniTransform s_identity = {
    {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};

static float* Locals(maniPose* pose)
{
    return (float*)((uint8_t*)pose + kHeaderSize);
}

static const float* ConstLocals(const maniPose* pose)
{
    return (const float*)((const uint8_t*)pose + kHeaderSize);
}

static float* Models(maniPose* pose)
{
    return Locals(pose) + (size_t)pose->groups * kGroupFloats;
}

static const float* ConstModels(const maniPose* pose)
{
    return ConstLocals(pose) + (size_t)pose->groups * kGroupFloats;
}

static void StoreLocal(float* locals, uint32_t bone, const maniTransform* t)
{
    float* group = locals + (size_t)(bone / kGroupBones) * kGroupFloats + bone % kGroupBones;
    const float values[kComponents] = {
        t->translation.x, t->translation.y, t->translation.z, t->rotation.x, t->rotation.y,
        t->rotation.z,    t->rotation.w,    t->scale.x,       t->scale.y,    t->scale.z};
    for (uint32_t c = 0; c < kComponents; ++c)
    {
        group[c * kGroupBones] = values[c];
    }
}

static maniTransform LoadLocal(const float* locals, uint32_t bone)
{
    const float* g = locals + (size_t)(bone / kGroupBones) * kGroupFloats + bone % kGroupBones;
    return (maniTransform){
        {g[0], g[8], g[16]}, {g[24], g[32], g[40], g[48]}, {g[56], g[64], g[72]}};
}

size_t maniSkeleton_GetPoseSize(const maniSkeleton* skeleton)
{
    return maniSkeletonValid(skeleton) ? maniPoseSizeOf(skeleton->boneCount) : 0;
}

size_t maniPoseSizeOf(uint32_t boneCount)
{
    size_t bones = boneCount;
    size_t groups = (bones + kGroupBones - 1) / kGroupBones;
    size_t size =
        kHeaderSize + groups * kGroupFloats * sizeof(float) + bones * kModelFloats * sizeof(float);
    return (size + MANI_POSE_ALIGNMENT - 1) / MANI_POSE_ALIGNMENT * MANI_POSE_ALIGNMENT;
}

bool maniPoseFits(const maniPose* pose, const maniSkeleton* skeleton)
{
    return pose != NULL && pose->tag == kPoseTag && pose->identity == skeleton->identity &&
           pose->boneCount == skeleton->boneCount;
}

bool maniPoseMatches(const maniPose* pose, const maniSkeleton* skeleton)
{
    return maniSkeletonValid(skeleton) && maniPoseFits(pose, skeleton);
}

maniPose* maniPoseMakeHeader(const maniSkeleton* skeleton, void* memory)
{
    maniPose* pose = memory;
    uint32_t bones = skeleton->boneCount;
    *pose = (maniPose){
        .tag = kPoseTag,
        .boneCount = bones,
        .groups = (bones + kGroupBones - 1) / kGroupBones,
        .identity = skeleton->identity,
    };
    // The padding bones of the last group.
    for (uint32_t bone = bones; bone < pose->groups * kGroupBones; ++bone)
    {
        StoreLocal(Locals(pose), bone, &s_identity);
    }
    return pose;
}

MANI_NOINLINE maniResult maniInitPoseEntered(const maniSkeleton* skeleton, void* memory,
                                             size_t size, maniPose** poseOut)
{
    if (!maniSkeletonValid(skeleton) || memory == NULL || poseOut == NULL ||
        (uintptr_t)memory % MANI_POSE_ALIGNMENT != 0)
    {
        return mani_errorInvalid;
    }
    if (size < maniSkeleton_GetPoseSize(skeleton))
    {
        return mani_errorCapacity;
    }
    maniPose* pose = maniPoseMakeHeader(skeleton, memory);
    maniResult result = maniPose_SetRest(pose, skeleton);
    *poseOut = pose;
    return result;
}

maniResult maniInitPose(const maniSkeleton* skeleton, void* memory, size_t size, maniPose** poseOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = maniInitPoseEntered(skeleton, memory, size, poseOut);
    maniFloatEnvLeave(env);
    return result;
}

uint32_t maniPose_GetBoneCount(const maniPose* pose)
{
    return pose->boneCount;
}

maniTransform maniPose_GetLocal(const maniPose* pose, uint32_t bone)
{
    return bone < pose->boneCount ? LoadLocal(ConstLocals(pose), bone) : s_identity;
}

void maniPoseMarkStale(maniPose* pose)
{
    pose->modelCurrent = 0;
}

void maniPoseCopy(maniPose* to, const maniPose* from)
{
    MANI_ASSERT(to->tag == kPoseTag && from->tag == kPoseTag);
    MANI_ASSERT(to->identity == from->identity && to->boneCount == from->boneCount);
    memcpy(Locals(to), ConstLocals(from), (size_t)from->groups * kGroupFloats * sizeof(float));
    to->difference = from->difference;
    to->modelCurrent = 0;
}

void maniPoseSetKind(maniPose* pose, bool difference)
{
    pose->difference = difference ? 1u : 0u;
}

bool maniPose_IsDifference(const maniPose* pose)
{
    return pose->difference != 0;
}

void maniPose_SetLocal(maniPose* pose, uint32_t bone, maniTransform transform)
{
    if (bone < pose->boneCount)
    {
        StoreLocal(Locals(pose), bone, &transform);
        pose->modelCurrent = 0;
    }
}

MANI_NODISCARD static bool RangeFits(const maniPose* pose, uint32_t first, uint32_t count)
{
    return first <= pose->boneCount && count <= pose->boneCount - first;
}

maniResult maniPose_ReadLocals(const maniPose* pose, uint32_t first, uint32_t count,
                               maniTransform* transformsOut)
{
    if (pose == NULL || (transformsOut == NULL && count > 0) || !RangeFits(pose, first, count))
    {
        return mani_errorInvalid;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        transformsOut[i] = LoadLocal(ConstLocals(pose), first + i);
    }
    return mani_success;
}

maniResult maniPose_WriteLocals(maniPose* pose, uint32_t first, uint32_t count,
                                const maniTransform* transforms)
{
    if (pose == NULL || (transforms == NULL && count > 0) || !RangeFits(pose, first, count))
    {
        return mani_errorInvalid;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        StoreLocal(Locals(pose), first + i, &transforms[i]);
    }
    if (count > 0)
    {
        pose->modelCurrent = 0;
    }
    return mani_success;
}

maniResult maniPoseSetRestLocals(maniPose* pose, const maniSkeleton* skeleton)
{
    if (!maniPoseMatches(pose, skeleton))
    {
        return mani_errorInvalid;
    }
    // The skeleton's rests in the pose's layout, padding lanes the
    // identity as the pose's are.
    memcpy(Locals(pose), maniSkeletonSection(skeleton, maniSkeletonRestGroups),
           (size_t)pose->groups * kGroupFloats * sizeof(float));
    pose->modelCurrent = 0;
    pose->difference = 0;
    return mani_success;
}

static MANI_NOINLINE maniResult PoseSetRestWork(maniPose* pose, const maniSkeleton* skeleton)
{
    maniResult result = maniPoseSetRestLocals(pose, skeleton);
    return result == mani_success ? maniPose_ComputeModel(pose, skeleton) : result;
}

maniResult maniPose_SetRest(maniPose* pose, const maniSkeleton* skeleton)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = PoseSetRestWork(pose, skeleton);
    maniFloatEnvLeave(env);
    return result;
}

// Four locals' affine matrices on four lanes, lane k the bone at slot
// first + k of a group: maniAffineFromTrs's expressions, each lane's in
// the scalar's order, so each matrix has the scalar's bits. Entry i of
// lane k into out[i][k].
static void LocalLanes(const float* group, uint32_t first, float out[kModelFloats][4])
{
    const float* g = group + first;
    manif4 x = maniF4Load(g + 3 * kGroupBones);
    manif4 y = maniF4Load(g + 4 * kGroupBones);
    manif4 z = maniF4Load(g + 5 * kGroupBones);
    manif4 w = maniF4Load(g + 6 * kGroupBones);
    manif4 sx = maniF4Load(g + 7 * kGroupBones);
    manif4 sy = maniF4Load(g + 8 * kGroupBones);
    manif4 sz = maniF4Load(g + 9 * kGroupBones);
    manif4 xx = maniF4Mul(x, x);
    manif4 yy = maniF4Mul(y, y);
    manif4 zz = maniF4Mul(z, z);
    manif4 xy = maniF4Mul(x, y);
    manif4 xz = maniF4Mul(x, z);
    manif4 yz = maniF4Mul(y, z);
    manif4 wx = maniF4Mul(w, x);
    manif4 wy = maniF4Mul(w, y);
    manif4 wz = maniF4Mul(w, z);
    manif4 one = maniF4Set1(1.0f);
    manif4 two = maniF4Set1(2.0f);
    maniF4Store(out[0], maniF4Mul(maniF4Sub(one, maniF4Mul(two, maniF4Add(yy, zz))), sx));
    maniF4Store(out[1], maniF4Mul(maniF4Mul(two, maniF4Add(xy, wz)), sx));
    maniF4Store(out[2], maniF4Mul(maniF4Mul(two, maniF4Sub(xz, wy)), sx));
    maniF4Store(out[3], maniF4Mul(maniF4Mul(two, maniF4Sub(xy, wz)), sy));
    maniF4Store(out[4], maniF4Mul(maniF4Sub(one, maniF4Mul(two, maniF4Add(xx, zz))), sy));
    maniF4Store(out[5], maniF4Mul(maniF4Mul(two, maniF4Add(yz, wx)), sy));
    maniF4Store(out[6], maniF4Mul(maniF4Mul(two, maniF4Add(xz, wy)), sz));
    maniF4Store(out[7], maniF4Mul(maniF4Mul(two, maniF4Sub(yz, wx)), sz));
    maniF4Store(out[8], maniF4Mul(maniF4Sub(one, maniF4Mul(two, maniF4Add(xx, yy))), sz));
    maniF4Store(out[9], maniF4Load(g));
    maniF4Store(out[10], maniF4Load(g + kGroupBones));
    maniF4Store(out[11], maniF4Load(g + 2 * kGroupBones));
}

// The model pass: each bone's local matrix taken four bones at a time,
// then composed onto its parent's model, the parent's columns on four
// lanes. Every entry is the scalar maniAffineFromTrs and maniAffineMul's.
// A parent composed just before its child is taken from the registers,
// not loaded back across the overlapping stores that wrote it.
MANI_NOINLINE maniResult maniComputeModelEntered(maniPose* pose, const maniSkeleton* skeleton)
{
    if (!maniPoseMatches(pose, skeleton) || pose->difference != 0)
    {
        return mani_errorInvalid;
    }
    const float* locals = Locals(pose);
    float* models = Models(pose);
    const uint8_t* parents = maniSkeletonSection(skeleton, maniSkeletonParents);
    float local[kModelFloats][4];
    manif4 held[4] = {maniF4Zero(), maniF4Zero(), maniF4Zero(), maniF4Zero()};
    uint32_t heldBone = MANI_NO_BONE;
    for (uint32_t bone = 0; bone < pose->boneCount; ++bone)
    {
        int k = (int)(bone % 4u);
        if (k == 0)
        {
            LocalLanes(locals + (size_t)(bone / kGroupBones) * kGroupFloats, bone % kGroupBones,
                       local);
        }
        uint32_t parent = maniLoadU16(parents + 2 * (size_t)bone);
        float* to = models + (size_t)bone * kModelFloats;
        if (parent == MANI_NO_BONE)
        {
            for (int i = 0; i < kModelFloats; ++i)
            {
                to[i] = local[i][k];
            }
            for (int j = 0; j < 4; ++j)
            {
                held[j] =
                    maniF4Set(local[3 * j][k], local[3 * j + 1][k], local[3 * j + 2][k], 0.0f);
            }
            heldBone = bone;
            continue;
        }
        // Opening the skeleton checked depth-first order, but the bytes
        // may have changed since: a parent not composed before its child
        // refuses the pose.
        if (parent >= bone)
        {
            pose->modelCurrent = 0;
            return mani_errorFormat;
        }
        manif4 columns[4];
        if (parent == heldBone)
        {
            memcpy(columns, held, sizeof columns);
        }
        else
        {
            maniAffineLanesLoad(models + (size_t)parent * kModelFloats, columns);
        }
        maniAffineLanesMul(columns, &local[0][k], 4, held);
        heldBone = bone;
        maniAffineLanesStore(held, to, bone + 1 == pose->boneCount);
    }
    pose->modelCurrent = 1;
    return mani_success;
}

maniResult maniPose_ComputeModel(maniPose* pose, const maniSkeleton* skeleton)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = maniComputeModelEntered(pose, skeleton);
    maniFloatEnvLeave(env);
    return result;
}

const float* maniPoseModelData(const maniPose* pose)
{
    return ConstModels(pose);
}

bool maniPoseOfSkeleton(const maniPose* pose, uint64_t identity, uint32_t boneCount)
{
    return pose != NULL && pose->tag == kPoseTag && pose->identity == identity &&
           pose->boneCount == boneCount && pose->difference == 0;
}

void maniPoseStoreModel(maniPose* pose, uint32_t bone, const maniAffine* model)
{
    MANI_ASSERT(pose->tag == kPoseTag && bone < pose->boneCount);
    memcpy(Models(pose) + (size_t)bone * kModelFloats, model->m, sizeof model->m);
}

void maniPoseMarkModelCurrent(maniPose* pose)
{
    pose->modelCurrent = 1;
}

bool maniPose_IsModelCurrent(const maniPose* pose)
{
    return pose->modelCurrent != 0;
}

maniAffine maniPose_GetModel(const maniPose* pose, uint32_t bone)
{
    maniAffine model = {{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}};
    if (bone < pose->boneCount)
    {
        memcpy(model.m, ConstModels(pose) + (size_t)bone * kModelFloats, sizeof model.m);
    }
    return model;
}

maniResult maniPose_ReadModels(const maniPose* pose, uint32_t first, uint32_t count,
                               maniAffine* matricesOut)
{
    if (pose == NULL || (matricesOut == NULL && count > 0) || !RangeFits(pose, first, count))
    {
        return mani_errorInvalid;
    }
    if (count > 0)
    {
        memcpy(matricesOut, ConstModels(pose) + (size_t)first * kModelFloats,
               (size_t)count * sizeof(maniAffine));
    }
    return mani_success;
}

static MANI_NOINLINE maniResult DecomposeAffineWork(const maniAffine* matrix,
                                                    maniTransform* transformOut)
{
    if (matrix == NULL || transformOut == NULL || !maniDecompose(matrix, transformOut))
    {
        return mani_errorInvalid;
    }
    return mani_success;
}

maniResult maniDecomposeAffine(const maniAffine* matrix, maniTransform* transformOut)
{
    uint64_t env = maniFloatEnvEnter();
    maniResult result = DecomposeAffineWork(matrix, transformOut);
    maniFloatEnvLeave(env);
    return result;
}

MANI_NOINLINE maniTransform maniPoseModelTransformEntered(const maniPose* pose, uint32_t bone)
{
    maniTransform out = s_identity;
    if (bone < pose->boneCount)
    {
        maniAffine model = maniPose_GetModel(pose, bone);
        if (!maniDecompose(&model, &out))
        {
            out = s_identity;
        }
    }
    return out;
}

maniTransform maniPose_GetModelTransform(const maniPose* pose, uint32_t bone)
{
    uint64_t env = maniFloatEnvEnter();
    maniTransform result = maniPoseModelTransformEntered(pose, bone);
    maniFloatEnvLeave(env);
    return result;
}
