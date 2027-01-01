// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Building retargeting maps: bone pairs, chains of any
// lengths on each side, the pelvis and a reference pose per skeleton,
// checked against both skeletons and laid out as each target bone's
// plan, so the transfer at runtime only composes rotations. Offline.

#ifndef MAUL_ANIM_RETARGETBUILD_H
#define MAUL_ANIM_RETARGETBUILD_H

#include "maul-anim/base.h"
#include "maul-anim/build.h"
#include "maul-anim/clip.h"
#include "maul-anim/retarget.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A target bone and the source bone it follows, the share of the
    // source's turn it takes (0 its reference, 1 all), its translation,
    // and whether its scale is its reference's times the source's over
    // the source reference's (per axis), else its reference's.
    typedef struct maniRetargetPairSource
    {
        uint32_t target;
        uint32_t source;
        float rotationWeight;
        maniRetargetTranslation translation;
        bool scale;
    } maniRetargetPairSource;

    // A chain on each side, from a start bone to an end bone below it (at
    // most MANI_MAX_IK_CHAIN_BONES bones each), its rotation mode and
    // weight, and its bones' translation and scale as a pair's.
    typedef struct maniRetargetChainSource
    {
        uint32_t sourceStart;
        uint32_t sourceEnd;
        uint32_t targetStart;
        uint32_t targetEnd;
        maniRetargetRotation rotation;
        float rotationWeight;
        maniRetargetTranslation translation;
        bool scale;
    } maniRetargetChainSource;

    // The pelvis: a bone on each side; the up axis (model space, length
    // 1); horizontal and vertical factors (0 or more) on the ratio of
    // the target reference pelvis's height over the source's, each
    // height its model position along up; per axis of the model, a blend
    // from that scaled change toward the unscaled one (absolute) and a
    // blend toward the source pelvis's own position (toSource), each in
    // [0, 1]; the share of the pelvis's translation change and of its
    // turn it takes. Root motion scales by the same horizontal and
    // vertical ratios.
    typedef struct maniRetargetPelvisSource
    {
        uint32_t source;
        uint32_t target;
        maniVec3 up;
        float horizontal;
        float vertical;
        maniVec3 absolute;
        maniVec3 toSource;
        float translationWeight;
        float rotationWeight;
    } maniRetargetPelvisSource;

    // A map: the two skeletons; each one's reference pose as locals in
    // bone order (NULL for its rest); bone pairs; chains; the pelvis or
    // NULL; and whether each target bone none of these maps follows the
    // source bone of the same name, if there is one (weight 1, its own
    // translation and scale).
    typedef struct maniRetargetMapSource
    {
        const maniSkeleton* source;
        const maniSkeleton* target;
        const maniTransform* sourceReference;
        const maniTransform* targetReference;
        const maniRetargetPairSource* pairs;
        const maniRetargetChainSource* chains;
        const maniRetargetPelvisSource* pelvis;
        uint32_t pairCount;
        uint32_t chainCount;
        bool matchNames;
    } maniRetargetMapSource;

    /// Builds a retargeting map file (kind 4) from a source and keeps it
    /// in the builder. Each target bone is mapped once at most: by a
    /// pair, a chain, the pelvis or a name, in that order.
    ///
    /// @param builder  The builder.
    /// @param source   The map.
    /// @return `mani_success`; `mani_errorLimit` with
    /// `maniBuildReasonRetargetChain` (item the chain, other 0) for a
    /// chain past MANI_MAX_IK_CHAIN_BONES bones from its start (no
    /// misuse); `mani_errorInvalid` with
    /// `maniBuildReasonNone` for a NULL builder, source or skeleton, a
    /// count without its list; `maniBuildReasonRetargetReference` (item
    /// the bone, other 0 for the source's pose and 1 for the target's: a
    /// local not finite or its rotation not of length 1 within a
    /// thousandth); `maniBuildReasonRetargetPair` (item the pair, other
    /// the target bone: a bone out of range, a target bone mapped
    /// before, a weight outside [0, 1], an unknown translation);
    /// `maniBuildReasonRetargetChain` (item the chain, other the target
    /// bone mapped before or 0: bones out of range, an end not below its
    /// start, an unknown mode or
    /// translation, a weight outside [0, 1]);
    /// `maniBuildReasonRetargetPelvis` (a bone out of range or the target
    /// mapped before, an up axis not of length 1, a factor negative or
    /// not finite, a blend or weight outside [0, 1], a reference pelvis
    /// at or below height 0); `mani_errorCapacity` when memory runs out.
    /// @par Thread safety
    /// Safe from any thread; the builder is used by one thread at a time.
    MANI_NODISCARD MANI_API maniBuildResult
    maniBuildRetargetMap(maniBuilder* builder, const maniRetargetMapSource* source);

    /// Builds a retargeting map as maniBuildRetargetMap does and, when it
    /// builds, keeps its JSON text form in the builder in place of the
    /// file: format "maul-anim retarget map", version 1; each reference
    /// pose as the bones whose local is not the rest bit for bit, by
    /// name, with translation, rotation and scale; pairs, chains and the
    /// pelvis (null when none) with bones by name and modes as words
    /// ("own", "scaled", "absolute"; "none", "interpolated", "oneToOne",
    /// "oneToOneReversed"); matchNames. Numbers as the shortest text
    /// that reads back to the same float.
    ///
    /// @param builder  The builder.
    /// @param source   The map.
    /// @return As maniBuildRetargetMap.
    /// @par Thread safety
    /// Safe from any thread; the builder is used by one thread at a time.
    MANI_NODISCARD MANI_API maniBuildResult
    maniWriteRetargetMapJson(maniBuilder* builder, const maniRetargetMapSource* source);

    /// Builds a retargeting map file from its JSON text form, as
    /// maniWriteRetargetMapJson writes it: members an object does not
    /// take are refused; the references, pairs and chains may be left
    /// out (empty), as may the pelvis (none), matchNames (false), a
    /// reference entry's translation, rotation or scale (its bone's
    /// rest), a pair's or chain's translation ("own") and scale (false),
    /// and the pelvis's absolute and toSource (zero). A bone a reference
    /// lists twice is refused. The source read is then built as
    /// maniBuildRetargetMap builds it.
    ///
    /// @param builder  The builder.
    /// @param text     The UTF-8 text (a leading byte order mark skipped);
    ///                 may be NULL when length is 0.
    /// @param length   The text's length in bytes.
    /// @param source   The source skeleton.
    /// @param target   The target skeleton.
    /// @return As maniBuildRetargetMap, items by place in the text's
    /// lists; or `mani_errorInvalid` with maniBuildReasonNone for a NULL
    /// builder or skeleton or a NULL text with a length, maniBuildReasonJson
    /// or maniBuildReasonForm (other a maniGraphForm), item the byte
    /// offset; `mani_errorVersion` with maniBuildReasonForm for a key or a
    /// version only another version of the form has.
    /// @par Thread safety
    /// Safe from any thread; the builder is used by one thread at a time.
    MANI_NODISCARD MANI_API maniBuildResult maniBuildRetargetMapJson(maniBuilder* builder,
                                                                     const char* text,
                                                                     size_t length,
                                                                     const maniSkeleton* source,
                                                                     const maniSkeleton* target);

    // A humanoid bone role: VRM 1.0's humanoid bones, by their names
    // there (maniHumanoidRole_GetName).
    typedef int32_t maniHumanoidRole;
    enum
    {
        maniRoleHips = 0,
        maniRoleSpine = 1,
        maniRoleChest = 2,
        maniRoleUpperChest = 3,
        maniRoleNeck = 4,
        maniRoleHead = 5,
        maniRoleLeftEye = 6,
        maniRoleRightEye = 7,
        maniRoleJaw = 8,
        maniRoleLeftUpperLeg = 9,
        maniRoleLeftLowerLeg = 10,
        maniRoleLeftFoot = 11,
        maniRoleLeftToes = 12,
        maniRoleRightUpperLeg = 13,
        maniRoleRightLowerLeg = 14,
        maniRoleRightFoot = 15,
        maniRoleRightToes = 16,
        maniRoleLeftShoulder = 17,
        maniRoleLeftUpperArm = 18,
        maniRoleLeftLowerArm = 19,
        maniRoleLeftHand = 20,
        maniRoleRightShoulder = 21,
        maniRoleRightUpperArm = 22,
        maniRoleRightLowerArm = 23,
        maniRoleRightHand = 24,
        // Each hand's fingers, thumb to little, three bones each from the
        // hand outward; the left hand's, then the right's.
        maniRoleLeftThumbMetacarpal = 25,
        maniRoleLeftThumbProximal = 26,
        maniRoleLeftThumbDistal = 27,
        maniRoleLeftIndexProximal = 28,
        maniRoleLeftIndexIntermediate = 29,
        maniRoleLeftIndexDistal = 30,
        maniRoleLeftMiddleProximal = 31,
        maniRoleLeftMiddleIntermediate = 32,
        maniRoleLeftMiddleDistal = 33,
        maniRoleLeftRingProximal = 34,
        maniRoleLeftRingIntermediate = 35,
        maniRoleLeftRingDistal = 36,
        maniRoleLeftLittleProximal = 37,
        maniRoleLeftLittleIntermediate = 38,
        maniRoleLeftLittleDistal = 39,
        maniRoleRightThumbMetacarpal = 40,
        maniRoleRightThumbProximal = 41,
        maniRoleRightThumbDistal = 42,
        maniRoleRightIndexProximal = 43,
        maniRoleRightIndexIntermediate = 44,
        maniRoleRightIndexDistal = 45,
        maniRoleRightMiddleProximal = 46,
        maniRoleRightMiddleIntermediate = 47,
        maniRoleRightMiddleDistal = 48,
        maniRoleRightRingProximal = 49,
        maniRoleRightRingIntermediate = 50,
        maniRoleRightRingDistal = 51,
        maniRoleRightLittleProximal = 52,
        maniRoleRightLittleIntermediate = 53,
        maniRoleRightLittleDistal = 54,
    };

// How many humanoid roles there are.
#define MANI_HUMANOID_ROLES 55u

    /// Returns a humanoid role's name in VRM 1.0 ("hips", "upperChest",
    /// "leftThumbMetacarpal", ...).
    ///
    /// @param role  The role.
    /// @return The name, NUL-terminated and static; NULL past the roles.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API const char* maniHumanoidRole_GetName(maniHumanoidRole role);

    /// Finds a humanoid role by its VRM 1.0 name.
    ///
    /// @param name    The name's UTF-8 bytes; may be NULL when length is 0.
    /// @param length  Its length in bytes.
    /// @return The role, or -1 for a name no role has.
    /// @par Thread safety
    /// Safe from any thread.
    MANI_API maniHumanoidRole maniFindHumanoidRole(const char* name, size_t length);

    // A map between two humanoids from their roles: each skeleton's bone
    // for each role (MANI_HUMANOID_ROLES, MANI_NO_BONE for a role it
    // lacks), each one's reference pose as maniRetargetMapSource takes it,
    // the model's up and whether unmapped bones follow names.
    typedef struct maniRetargetRolesSource
    {
        const maniSkeleton* source;
        const maniSkeleton* target;
        const maniTransform* sourceReference;
        const maniTransform* targetReference;
        const uint32_t* sourceRoles;
        const uint32_t* targetRoles;
        maniVec3 up;
        bool matchNames;
    } maniRetargetRolesSource;

    /// Builds a retargeting map between two humanoids from their roles,
    /// as maniBuildRetargetMap builds the map these make:
    /// - the hips, when both have them, as the pelvis: up as given,
    ///   factors 1, no blends, weights 1;
    /// - along the spine (spine to head), each leg (upper leg to toes),
    ///   each arm (shoulder to hand) and each finger, the roles both
    ///   skeletons have, in order: where either skeleton has bones
    ///   between two of them (its own roles the other lacks, or bones of
    ///   no role), the run of such steps as one interpolated chain from
    ///   its first role to its last; every other one a pair. Pairs and
    ///   chains take their bones' rotations at weight 1, their own
    ///   translations and no scale;
    /// - the eyes and the jaw, when both have them, as pairs.
    /// A role either skeleton lacks is left out.
    ///
    /// @param builder  The builder.
    /// @param source   The roles.
    /// @return As maniBuildRetargetMap; also `mani_errorInvalid` with
    /// `maniBuildReasonNone` for NULL roles, and
    /// `maniBuildReasonRetargetRole` for a role's bone out of range or
    /// given two roles, or not below the role before it.
    /// @par Thread safety
    /// Safe from any thread; the builder is used by one thread at a time.
    MANI_NODISCARD MANI_API maniBuildResult
    maniBuildRetargetMapFromRoles(maniBuilder* builder, const maniRetargetRolesSource* source);

    // A clip to retarget: an opened map, its two skeletons and an opened
    // clip of its source; and the target bone that takes the clip's
    // root motion, or MANI_NO_BONE for the first target bone that
    // follows the root motion bone alone.
    typedef struct maniRetargetClipSource
    {
        const maniRetargetMap* map;
        const maniSkeleton* source;
        const maniSkeleton* target;
        const maniClip* clip;
        uint32_t rootMotionBone;
    } maniRetargetClipSource;

    /// Builds a full-precision clip of the target from a clip of the
    /// source through a map (bake it once, play it as any clip), and
    /// keeps it in the builder. The clip keeps the source clip's sample
    /// rate, duration, loop policy and additive basis. At each sample
    /// the source's pose is made a pose of the target by
    /// maniRetargetMap_RetargetPose; a channel that is the target's rest at every
    /// sample is left out. An additive clip's differences are each added
    /// to the source's rest, carried, and taken as differences from the
    /// source's rest carried. Float tracks keep their values at the
    /// samples and their interpolation (linear or step); discrete
    /// tracks, events and markers are copied. Root motion carries as
    /// moves: each translation's horizontal and vertical parts scaled as
    /// maniRetargetMap_RetargetRootMotion scales them, both turned from the root
    /// motion bone's parent's reference frame to the target bone's
    /// parent's; its source's axes follow that turn (all axes, and the
    /// whole rotation, where it takes an axis off the axes).
    ///
    /// @param builder  The builder.
    /// @param source   The clip to retarget.
    /// @return `mani_success`; `mani_errorInvalid` with
    /// `maniBuildReasonNone` for a NULL builder, source or field;
    /// `maniBuildReasonRetargetClip` (other 0 the source
    /// skeleton, 1 the target, 2 the clip: a skeleton not the map's, a
    /// clip not of the source); `maniBuildReasonRootMotion` (item the
    /// target bone: past the target's bones, or MANI_NO_BONE where no
    /// bone follows the root motion bone alone);
    /// `maniBuildReasonBasis` for an additive clip whose difference
    /// from its basis carried is not finite (a scale component of 0 in
    /// the basis); `mani_errorCapacity` when memory runs out.
    /// @par Thread safety
    /// Safe from any thread; the builder is used by one thread at a time.
    MANI_NODISCARD MANI_API maniBuildResult
    maniBuildRetargetedClip(maniBuilder* builder, const maniRetargetClipSource* source);

#ifdef __cplusplus
}
#endif

#endif // MAUL_ANIM_RETARGETBUILD_H
