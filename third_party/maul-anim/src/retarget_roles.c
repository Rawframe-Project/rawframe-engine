// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A retargeting map between two humanoids from their bone roles (VRM
// 1.0's humanoid bones): the hips as the pelvis; along each spine, limb
// and finger, the roles both skeletons have, paired where both go
// straight from one to the next and joined into an interpolated chain
// where either has bones between; the eyes and the jaw paired. The map
// is then built as any map is.

#include "fpenv.h"
#include "skeleton_view.h"

#include "maul-anim/base.h"
#include "maul-anim/build.h"
#include "maul-anim/retarget.h"
#include "maul-anim/retargetbuild.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const char* const kNames[MANI_HUMANOID_ROLES] = {
    "hips",
    "spine",
    "chest",
    "upperChest",
    "neck",
    "head",
    "leftEye",
    "rightEye",
    "jaw",
    "leftUpperLeg",
    "leftLowerLeg",
    "leftFoot",
    "leftToes",
    "rightUpperLeg",
    "rightLowerLeg",
    "rightFoot",
    "rightToes",
    "leftShoulder",
    "leftUpperArm",
    "leftLowerArm",
    "leftHand",
    "rightShoulder",
    "rightUpperArm",
    "rightLowerArm",
    "rightHand",
    "leftThumbMetacarpal",
    "leftThumbProximal",
    "leftThumbDistal",
    "leftIndexProximal",
    "leftIndexIntermediate",
    "leftIndexDistal",
    "leftMiddleProximal",
    "leftMiddleIntermediate",
    "leftMiddleDistal",
    "leftRingProximal",
    "leftRingIntermediate",
    "leftRingDistal",
    "leftLittleProximal",
    "leftLittleIntermediate",
    "leftLittleDistal",
    "rightThumbMetacarpal",
    "rightThumbProximal",
    "rightThumbDistal",
    "rightIndexProximal",
    "rightIndexIntermediate",
    "rightIndexDistal",
    "rightMiddleProximal",
    "rightMiddleIntermediate",
    "rightMiddleDistal",
    "rightRingProximal",
    "rightRingIntermediate",
    "rightRingDistal",
    "rightLittleProximal",
    "rightLittleIntermediate",
    "rightLittleDistal",
};

const char* maniHumanoidRole_GetName(maniHumanoidRole role)
{
    return role >= 0 && (uint32_t)role < MANI_HUMANOID_ROLES ? kNames[role] : NULL;
}

maniHumanoidRole maniFindHumanoidRole(const char* name, size_t length)
{
    for (uint32_t r = 0; name != NULL && r < MANI_HUMANOID_ROLES; ++r)
    {
        if (strlen(kNames[r]) == length && memcmp(kNames[r], name, length) == 0)
        {
            return (maniHumanoidRole)r;
        }
    }
    return -1;
}

// The runs of roles from the root outward: the spine, the legs, the
// arms, then the fingers (each a run of three from the hand outward);
// each run's first role and length.
static const uint8_t kRuns[][2] = {
    {maniRoleSpine, 5},
    {maniRoleLeftUpperLeg, 4},
    {maniRoleRightUpperLeg, 4},
    {maniRoleLeftShoulder, 4},
    {maniRoleRightShoulder, 4},
    {25, 3},
    {28, 3},
    {31, 3},
    {34, 3},
    {37, 3},
    {40, 3},
    {43, 3},
    {46, 3},
    {49, 3},
    {52, 3},
};

// The roles paired alone, when both skeletons have them.
static const uint8_t kAlone[3] = {maniRoleLeftEye, maniRoleRightEye, maniRoleJaw};

static maniBuildResult Refuse(maniBuildReason reason, uint32_t item, uint32_t other)
{
    return (maniBuildResult){mani_errorInvalid, reason, item, other};
}

// Whether ancestor is a strict ancestor of bone.
MANI_NODISCARD static bool Above(const maniSkeleton* skeleton, uint32_t ancestor, uint32_t bone)
{
    uint32_t b = maniSkeletonParentOf(skeleton, bone);
    while (b != MANI_NO_BONE && b != ancestor)
    {
        b = maniSkeletonParentOf(skeleton, b);
    }
    return b == ancestor;
}

// A side's roles: each bone in range or MANI_NO_BONE, none given two
// roles, each run's roles each below the one before it present.
static maniBuildResult CheckRoles(const maniSkeleton* skeleton, const uint32_t* roles,
                                  uint32_t side)
{
    uint32_t n = maniSkeleton_GetBoneCount(skeleton);
    for (uint32_t r = 0; r < MANI_HUMANOID_ROLES; ++r)
    {
        if (roles[r] == MANI_NO_BONE)
        {
            continue;
        }
        if (roles[r] >= n)
        {
            return Refuse(maniBuildReasonRetargetRole, r, side);
        }
        for (uint32_t q = 0; q < r; ++q)
        {
            if (roles[q] == roles[r])
            {
                return Refuse(maniBuildReasonRetargetRole, r, side);
            }
        }
    }
    for (size_t k = 0; k < sizeof kRuns / sizeof kRuns[0]; ++k)
    {
        uint32_t before = MANI_NO_BONE;
        for (uint32_t r = kRuns[k][0]; r < (uint32_t)kRuns[k][0] + kRuns[k][1]; ++r)
        {
            if (roles[r] == MANI_NO_BONE)
            {
                continue;
            }
            if (before != MANI_NO_BONE && !Above(skeleton, before, roles[r]))
            {
                return Refuse(maniBuildReasonRetargetRole, r, side);
            }
            before = roles[r];
        }
    }
    return (maniBuildResult){mani_success, maniBuildReasonNone, 0, 0};
}

// Whether a skeleton goes from bone a to bone b, below it, in one step.
MANI_NODISCARD static bool Next(const maniSkeleton* skeleton, uint32_t a, uint32_t b)
{
    return maniSkeletonParentOf(skeleton, b) == a;
}

typedef struct Plan
{
    maniRetargetPairSource pairs[MANI_HUMANOID_ROLES];
    maniRetargetChainSource chains[MANI_HUMANOID_ROLES];
    uint32_t pairCount;
    uint32_t chainCount;
} Plan;

static void Pair(Plan* p, uint32_t source, uint32_t target)
{
    p->pairs[p->pairCount++] =
        (maniRetargetPairSource){target, source, 1.0f, maniRetargetTranslationOwn, false};
}

// A run's roles both sides have, in order: steps where both go straight
// from one to the next end in pairs; a stretch of steps where either has
// bones between becomes one chain from its first role to its last.
static void PlanRun(const maniRetargetRolesSource* s, uint32_t first, uint32_t length, Plan* p)
{
    uint32_t common[5];
    uint32_t count = 0;
    for (uint32_t r = first; r < first + length; ++r)
    {
        if (s->sourceRoles[r] != MANI_NO_BONE && s->targetRoles[r] != MANI_NO_BONE)
        {
            common[count++] = r;
        }
    }
    uint32_t k = 0;
    while (k < count)
    {
        uint32_t end = k;
        while (end + 1 < count &&
               !(Next(s->source, s->sourceRoles[common[end]], s->sourceRoles[common[end + 1]]) &&
                 Next(s->target, s->targetRoles[common[end]], s->targetRoles[common[end + 1]])))
        {
            ++end;
        }
        uint32_t a = common[k];
        uint32_t b = common[end];
        if (end == k)
        {
            Pair(p, s->sourceRoles[a], s->targetRoles[a]);
        }
        else
        {
            p->chains[p->chainCount++] = (maniRetargetChainSource){s->sourceRoles[a],
                                                                   s->sourceRoles[b],
                                                                   s->targetRoles[a],
                                                                   s->targetRoles[b],
                                                                   maniRetargetRotationInterpolated,
                                                                   1.0f,
                                                                   maniRetargetTranslationOwn,
                                                                   false};
        }
        k = end + 1;
    }
}

static MANI_NOINLINE maniBuildResult FromRolesWork(maniBuilder* builder,
                                                   const maniRetargetRolesSource* source)
{
    if (builder == NULL || source == NULL || source->sourceRoles == NULL ||
        source->targetRoles == NULL || source->source == NULL || source->target == NULL ||
        !maniSkeletonValid(source->source) || !maniSkeletonValid(source->target))
    {
        return Refuse(maniBuildReasonNone, 0, 0);
    }
    maniBuildResult r = CheckRoles(source->source, source->sourceRoles, 0);
    r = r.result == mani_success ? CheckRoles(source->target, source->targetRoles, 1) : r;
    if (r.result != mani_success)
    {
        return r;
    }
    static const maniVec3 kZero = {0.0f, 0.0f, 0.0f};
    Plan plan;
    plan.pairCount = 0;
    plan.chainCount = 0;
    for (size_t k = 0; k < sizeof kRuns / sizeof kRuns[0]; ++k)
    {
        PlanRun(source, kRuns[k][0], kRuns[k][1], &plan);
    }
    for (size_t k = 0; k < sizeof kAlone; ++k)
    {
        uint32_t a = source->sourceRoles[kAlone[k]];
        uint32_t b = source->targetRoles[kAlone[k]];
        if (a != MANI_NO_BONE && b != MANI_NO_BONE)
        {
            Pair(&plan, a, b);
        }
    }
    uint32_t hips = source->sourceRoles[maniRoleHips];
    uint32_t targetHips = source->targetRoles[maniRoleHips];
    maniRetargetPelvisSource pelvis = {hips,  targetHips, source->up, 1.0f, 1.0f,
                                       kZero, kZero,      1.0f,       1.0f};
    bool both = hips != MANI_NO_BONE && targetHips != MANI_NO_BONE;
    maniRetargetMapSource map = {source->source,          source->target, source->sourceReference,
                                 source->targetReference, plan.pairs,     plan.chains,
                                 both ? &pelvis : NULL,   plan.pairCount, plan.chainCount,
                                 source->matchNames};
    return maniBuildRetargetMap(builder, &map);
}

maniBuildResult maniBuildRetargetMapFromRoles(maniBuilder* builder,
                                              const maniRetargetRolesSource* source)
{
    uint64_t env = maniFloatEnvEnter();
    maniBuildResult result = FromRolesWork(builder, source);
    maniFloatEnvLeave(env);
    return result;
}
