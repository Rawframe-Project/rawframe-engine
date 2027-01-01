// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Bone modifiers on a pose, applied in order, each by its weight: a
// bone's rotation, translation or scale copied onto another, in local or
// model space, with an offset; a bone's twist about an axis spread over
// other bones at given shares (forearm twist bones); a bone's rotation
// held within a joint limit and its translation within a box. Like the
// IK solvers, they read the pose's locals, compose the model frames they
// need themselves (the pose's model need not be current), write the
// locals they change and leave the model stale. Each modifier sees the
// pose as the ones before it left it. Stateless: the result is a function
// of the pose and the inputs.

#ifndef MAUL_ANIM_MODIFY_H
#define MAUL_ANIM_MODIFY_H

#include "maul-anim/base.h"
#include "maul-anim/ik.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // What a modifier does.
    typedef int32_t maniModifierKind;
    enum
    {
        // maniCopyModifier.
        maniModifierCopy = 0,
        // maniTwistModifier.
        maniModifierTwist = 1,
        // maniLimitModifier.
        maniModifierLimit = 2,
    };

// The channels a copy takes, or'ed together.
#define MANI_COPY_ROTATION    1u
#define MANI_COPY_TRANSLATION 2u
#define MANI_COPY_SCALE       4u

// The most bones a twist spreads over.
#define MANI_MAX_TWIST_BONES 8u

    // A copy from one bone onto another. In local space, the target's
    // local rotation becomes the source's then the offset's, its
    // translation the source's plus the offset's, its scale the source's
    // times the offset's, component by component. In model space (model
    // true), the target's model rotation becomes the source's then the
    // offset's, and its model origin the source's plus the offset's
    // translation, a model-space step; the target's local is solved under
    // its parent's model frame (a parent frame with no inverse leaves the
    // translation as it was). Scale copies in local space only.
    typedef struct maniCopyModifier
    {
        uint32_t source;
        // A bone other than the source.
        uint32_t target;
        // A nonzero set of MANI_COPY_ROTATION, MANI_COPY_TRANSLATION and,
        // in local space, MANI_COPY_SCALE.
        uint32_t channels;
        bool model;
        // Its rotation of length 1 within a thousandth, every number
        // finite.
        maniTransform offset;
    } maniCopyModifier;

    // A twist spread: the source's twist about the axis, the angle in
    // [-pi, pi] of the twist part of its local rotation relative to its
    // rest (the rest's rotation then this turn), taken once before any
    // bone turns; each bone then turns about the same axis, in its own
    // frame, by that angle times its share and the weight. The source may
    // be one of the bones: a share of -1 on it takes its twist out.
    typedef struct maniTwistModifier
    {
        uint32_t source;
        // Of length 1 within a thousandth, in the source's frame and each
        // bone's.
        maniVec3 axis;
        // From 1 to MANI_MAX_TWIST_BONES bones and their shares, each
        // share finite in [-1, 1].
        const uint32_t* bones;
        const float* shares;
        uint32_t count;
    } maniTwistModifier;

    // A bone's local rotation relative to its rest held within a joint
    // limit, as a chain solve's (maniJointLimit), and its local
    // translation within a box.
    typedef struct maniLimitModifier
    {
        uint32_t bone;
        // The bone's axis the limit splits its twist about, in its rest
        // frame: zero for none, else of length 1 within a thousandth.
        maniVec3 axis;
        // maniJointLimitNone for no rotation limit; a hinge's axis not
        // along the bone's axis.
        maniJointLimit rotation;
        // Whether the translation is held: each component within
        // [low, high], low <= high, every number finite.
        bool box;
        maniVec3 low;
        maniVec3 high;
    } maniLimitModifier;

    // One modifier: its kind, its weight and the members of that kind.
    typedef struct maniModifier
    {
        maniModifierKind kind;
        // In [0, 1]: the share of the change the modifier makes, each
        // channel it writes moved from the bone's local by that share
        // (rotations by the normalized lerp of the shorter arc, a twist's
        // angle scaled); 0 leaves the pose as it was.
        float weight;
        union
        {
            maniCopyModifier copy;
            maniTwistModifier twist;
            maniLimitModifier limit;
        };
    } maniModifier;

    /// Applies modifiers to a pose, in order, each by its weight, each
    /// seeing the pose as the ones before it left it. Writes the locals
    /// of the bones they change and leaves the pose's model stale.
    ///
    /// @param pose A pose of the skeleton, not a difference pose.
    /// @param skeleton The pose's skeleton.
    /// @param modifiers count modifiers; NULL when count is 0.
    /// @param count How many.
    /// @return `mani_success`; `mani_errorLimit` for a twist over more
    /// than MANI_MAX_TWIST_BONES bones; `mani_errorInvalid` for a NULL
    /// pose or skeleton, NULL modifiers with a count, a pose of another
    /// skeleton or a difference, a bone out of range, an unknown kind or
    /// channel, a number out of its range or not finite, or a copy onto
    /// its own source. Every modifier is checked first: a refused call
    /// leaves the pose as it was.
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_ApplyModifiers(maniPose* pose,
                                                               const maniSkeleton* skeleton,
                                                               const maniModifier* modifiers,
                                                               uint32_t count);

#ifdef __cplusplus
}
#endif

#endif // MAUL_ANIM_MODIFY_H
