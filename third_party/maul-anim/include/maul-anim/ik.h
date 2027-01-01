// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Inverse kinematics on a pose: a two-bone chain
// bent to reach a goal and turned toward a pole; a bone aimed at a goal,
// or a chain of up to MANI_MAX_AIM_BONES sharing the turn (a look-at
// over spine, neck and head), its up toward a pole; a longer chain bent
// by CCD or FABRIK within its bones' limits. A solver reads the pose's
// locals, composes the model frames of its bones' root path itself (the
// pose's model need not be current), writes the corrected locals of the
// bones it turns and leaves the model stale. Goals and poles are in the
// model space of the pose; axes fixed to a bone are in that bone's local
// frame. Stateless: the result is a function of the pose and the inputs.

#ifndef MAUL_ANIM_IK_H
#define MAUL_ANIM_IK_H

#include "maul-anim/base.h"
#include "maul-anim/pose.h"
#include "maul-anim/skeleton.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A two-bone solve: the start, middle and end bones, each an ancestor
    // of the next (not necessarily its parent).
    typedef struct maniTwoBoneSolve
    {
        uint32_t start;
        uint32_t middle;
        uint32_t end;
        // Where the end bone's origin should be, in model space.
        maniVec3 goal;
        // A model-space direction the chain's bend turns toward, from the
        // start; zero for none (the chain keeps its bend plane). Near the
        // start-to-goal line the plane blends to the chain's own, so it
        // never flips.
        maniVec3 pole;
        // The middle bone's hinge in its local frame, a positive turn
        // about it opening the chain; zero for the chain's own bend
        // plane.
        maniVec3 hinge;
        // A turn of the bend plane about the start-to-goal line, radians.
        float twist;
        // In [0, 1]: the share of the chain's length past which a goal
        // is reached only gradually (ozz's soften); 1 for none.
        float soften;
        // In [0, 1]: the correction's share, 1 for all of it.
        float weight;
    } maniTwoBoneSolve;

    /// Bends a two-bone chain of a pose toward a goal: the middle bone
    /// turns about its hinge so the chain spans the goal's distance (a
    /// goal out of reach straightens it, one closer than the bones'
    /// difference folds it), then the start bone turns the chain onto the
    /// goal, its bend toward the pole, twisted. A goal at the start turns
    /// nothing at the start; a bone of no length turns nothing at the
    /// middle. The solve on its own result changes nothing.
    ///
    /// @param pose       A pose of the skeleton (not a difference); the
    ///                   start and middle bones' locals are written.
    /// @param skeleton   Its skeleton.
    /// @param solve      The solve.
    /// @param reachedOut Receives whether the goal is reached at full
    ///                   weight (within the softened reach and further
    ///                   than the bones' difference); may be NULL.
    /// @return `mani_success`; `mani_errorInvalid` for a NULL pose,
    /// skeleton or solve, a pose of another skeleton or a difference,
    /// bones out of range or not each an ancestor of the next, a goal,
    /// pole, hinge or twist not finite, a soften or weight outside [0, 1].
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_SolveTwoBone(maniPose* pose,
                                                             const maniSkeleton* skeleton,
                                                             const maniTwoBoneSolve* solve,
                                                             bool* reachedOut);

    /// Bends several two-bone chains of one pose, as many single solves
    /// would one after another, with each chain's bits the same: four
    /// chains at a time, the frames of a root path shared with the chain
    /// before it as far as both paths go, so a character's limbs share
    /// the walk from the root. Solves are taken in order, four to a group;
    /// for the most sharing, list chains whose root paths share the most
    /// together.
    ///
    /// No chain may turn a bone on another chain's root path: a start or
    /// middle is never another solve's end or one of its ancestors. So no
    /// solve sees another's corrections and their order changes nothing.
    /// The check walks each chain's end to the root against every other
    /// chain, a cost growing with count squared. The solves and the flags
    /// must not lie in the pose's memory.
    ///
    /// @param pose       A pose of the skeleton (not a difference); every
    ///                   solve's start and middle locals are written.
    /// @param skeleton   Its skeleton.
    /// @param solves     count solves; may be NULL when count is 0.
    /// @param count      How many solves.
    /// @param reachedOut Receives count flags, as maniPose_SolveTwoBone's
    ///                   reachedOut for each solve; may be NULL.
    /// @return `mani_success`; `mani_errorInvalid`, with nothing written,
    /// for a NULL pose or skeleton, a pose of another skeleton or a
    /// difference (even with no solves), NULL solves with a count, a solve
    /// that maniPose_SolveTwoBone refuses, or a chain turning a bone on
    /// another chain's root path.
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_SolveTwoBones(maniPose* pose,
                                                              const maniSkeleton* skeleton,
                                                              const maniTwoBoneSolve* solves,
                                                              uint32_t count, bool* reachedOut);

// The most bones an aim spreads its turn over.
#define MANI_MAX_AIM_BONES 8u
// The widest cone an aim takes, pi radians.
#define MANI_AIM_MAX_CONE 3.14159265358979f

    // An aim: count bones, an ancestor first and the aiming bone last,
    // each an ancestor of the next; one for an aim at a single bone.
    typedef struct maniAimSolve
    {
        uint32_t bones[MANI_MAX_AIM_BONES];
        // Each bone's share of the turn, at least 0 and not all 0: each,
        // root first, turns its share of what is still needed among the
        // bones from it down (the last all of it).
        float shares[MANI_MAX_AIM_BONES];
        uint32_t count;
        // Where to aim, in model space.
        maniVec3 goal;
        // A model-space direction the up axis turns toward, from the
        // aiming bone; zero for none. Near the aim line its plane blends
        // to the bone's own, so it never flips.
        maniVec3 pole;
        // In the aiming bone's local frame, each carried by the bone's
        // whole model frame, its scale and mirror included: the unit
        // direction that aims, the point it aims from (relative to the
        // bone's origin), and the axis kept toward the pole (zero for
        // none).
        maniVec3 forward;
        maniVec3 offset;
        maniVec3 up;
        // A turn about the aim line, radians.
        float twist;
        // In (0, MANI_AIM_MAX_CONE]: the largest turn of the forward
        // from the input pose's; 0 for none.
        float cone;
        // In [0, 1]: the corrections' share, 1 for all of them.
        float weight;
    } maniAimSolve;

    /// Aims a bone of a pose at a goal: its forward from its offset point
    /// turned onto the goal by the shortest arc, then about that line so
    /// its up axis lies in the plane of the line and the pole, then by
    /// the twist; with more bones each turns its share. A cone stops the
    /// forward at its edge. A goal at the aiming bone, or nearer to it
    /// than the offset lies from the forward line, turns nothing.
    ///
    /// @param pose       A pose of the skeleton (not a difference); the
    ///                   aim's bones' locals are written.
    /// @param skeleton   Its skeleton.
    /// @param solve      The aim.
    /// @param reachedOut Receives whether the forward points at the goal
    ///                   at full weight (not stopped by the cone, the goal
    ///                   reachable); may be NULL.
    /// @return `mani_success`; `mani_errorLimit` for a count past
    /// MANI_MAX_AIM_BONES; `mani_errorInvalid` for a NULL pose, skeleton
    /// or solve, a pose of another skeleton or a difference, a count of
    /// 0, bones out of range or not
    /// each an ancestor of the next, shares negative, not finite or all
    /// 0, a forward not of length 1 within a thousandth, a goal, pole,
    /// offset, up or twist not finite, a cone outside [0,
    /// MANI_AIM_MAX_CONE], a weight
    /// outside [0, 1].
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_SolveAim(maniPose* pose,
                                                         const maniSkeleton* skeleton,
                                                         const maniAimSolve* solve,
                                                         bool* reachedOut);

    /// Aims several bones of one pose, as many single aims would one
    /// after another, with each aim's bits the same: the frames of a root
    /// path shared with the aim before it as far as both paths go, and
    /// aims at a single bone, without a cone, under frames without a
    /// scale (a head's look-at, eyes, a turret's barrels) four at a time.
    /// Solves are taken in order, four to a group; for the most sharing,
    /// list aims whose root paths share the most together.
    ///
    /// No aim may turn a bone on another aim's root path: none of an
    /// aim's bones is another's aiming bone or one of its ancestors. So
    /// no aim sees another's corrections and their order changes nothing.
    /// The check walks each aiming bone to the root against every other
    /// aim, a cost growing with count squared. The solves and the flags
    /// must not lie in the pose's memory.
    ///
    /// @param pose       A pose of the skeleton (not a difference); every
    ///                   aim's bones' locals are written.
    /// @param skeleton   Its skeleton.
    /// @param solves     count aims; may be NULL when count is 0.
    /// @param count      How many aims.
    /// @param reachedOut Receives count flags, as maniPose_SolveAim's
    ///                   reachedOut for each aim; may be NULL.
    /// @return `mani_success`; for the first aim that maniPose_SolveAim
    /// refuses, its status (`mani_errorLimit` or `mani_errorInvalid`);
    /// `mani_errorInvalid` for a NULL pose or skeleton, a pose of another
    /// skeleton or a difference (even with no aims), NULL solves with a
    /// count, or an aim turning a bone on another aim's root path. Nothing
    /// is written when it refuses.
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_SolveAims(maniPose* pose,
                                                          const maniSkeleton* skeleton,
                                                          const maniAimSolve* solves,
                                                          uint32_t count, bool* reachedOut);

// The most bones a CCD or FABRIK chain holds, its end included.
#define MANI_MAX_IK_CHAIN_BONES 32u
// The most iterations a chain solve takes.
#define MANI_MAX_IK_ITERATIONS 256u

    // How a joint limit bounds a bone's rotation.
    typedef int32_t maniJointLimitKind;
    enum
    {
        // Free.
        maniJointLimitNone = 0,
        // The swing within a cone, the twist within a range.
        maniJointLimitCone = 1,
        // A turn about one axis within a range, nothing else.
        maniJointLimitHinge = 2,
    };

    // A bone's limit, on its local rotation relative to its rest local
    // rotation (the rest's rotation then this turn), split into a swing
    // and a twist about the bone's axis: the direction of the next bone
    // of the chain at rest, in the bone's frame. A bone whose next bone
    // lies at its origin has no axis; its whole turn is its swing, as is
    // a half turn about an axis perpendicular to the bone's (the bone
    // pointing opposite its rest direction), where the split has no
    // twist.
    typedef struct maniJointLimit
    {
        maniJointLimitKind kind;
        // A hinge's axis in the bone's rest frame, of length 1 within a
        // thousandth and not along the bone's axis; unused by a cone.
        maniVec3 axis;
        // A cone's half angle, in [0, pi].
        float cone;
        // A hinge's angle range about its axis, low <= high in [-pi, pi].
        float low;
        float high;
        // A cone's twist range about the bone's axis, low <= high in
        // [-pi, pi]; -pi and pi for none.
        float twistLow;
        float twistHigh;
    } maniJointLimit;

    // A chain solve: the root bone and the end bone, an ancestor of it,
    // every bone of the path between in the chain (at most
    // MANI_MAX_IK_CHAIN_BONES, the end included); the bones from the
    // root to the end's parent turn so the end's origin reaches the goal.
    typedef struct maniChainSolve
    {
        uint32_t root;
        uint32_t end;
        // One limit per turning bone, the root's first, or NULL for none.
        const maniJointLimit* limits;
        // Where the end's origin should be, in model space.
        maniVec3 goal;
        // FABRIK's pole: a model-space direction the chain's bend turns
        // toward, from the root; zero for none. CCD takes none (zero).
        maniVec3 pole;
        // The end bone's wanted model rotation, taken by rotationWeight.
        maniQuat rotation;
        // From 1 to MANI_MAX_IK_ITERATIONS.
        uint32_t iterations;
        // The solve stops once the end lies this near the goal; 0 for
        // every iteration.
        float tolerance;
        // CCD's bound on each turn of a bone in one sweep, radians in
        // [0, pi]; 0 for none. FABRIK takes none (0).
        float step;
        // In [0, 1]: the share of rotation the end takes; 0 for none.
        float rotationWeight;
        // In [0, 1]: the corrections' share, 1 for all of them.
        float weight;
    } maniChainSolve;

    /// Bends a chain of a pose toward a goal by cyclic coordinate descent:
    /// each iteration sweeps from the end's parent to the root, each bone
    /// turning by the shortest arc that takes its direction to the end
    /// onto its direction to the goal (cut to the step bound), then
    /// limited. Stops early once the end lies within the tolerance; then
    /// the end bone turns toward the wanted rotation by its weight. A
    /// bone whose origin lies on the end or the goal turns nothing.
    ///
    /// @param pose       A pose of the skeleton (not a difference); the
    ///                   chain's turning bones' and the end's locals are
    ///                   written.
    /// @param skeleton   Its skeleton.
    /// @param solve      The solve.
    /// @param reachedOut Receives whether the end lies within the
    ///                   tolerance of the goal at full weight; may be
    ///                   NULL.
    /// @return `mani_success`; `mani_errorLimit` for a path past
    /// MANI_MAX_IK_CHAIN_BONES or more than MANI_MAX_IK_ITERATIONS
    /// iterations; `mani_errorInvalid` for a NULL pose, skeleton or solve,
    /// a pose of another skeleton or a difference, bones out of range, a
    /// root not an ancestor of the end, a limit of an unknown kind or out
    /// of range or a hinge along its bone's axis, a goal, pole or rotation
    /// not finite, a pole not zero, a rotation of length 0, no
    /// iterations, a tolerance below 0 or not finite, a step outside [0,
    /// pi], a rotation weight or weight outside [0, 1].
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_SolveCcd(maniPose* pose,
                                                         const maniSkeleton* skeleton,
                                                         const maniChainSolve* solve,
                                                         bool* reachedOut);

    /// Bends a chain of a pose toward a goal by FABRIK (Aristidou and
    /// Lasenby): with a pole, the chain first turns about the
    /// root-to-goal line so its bend faces the pole (blended near the
    /// line); each iteration places the end on the goal and each joint at
    /// its bone's length from the one below it, back to the root, then
    /// from the root turns each bone by the shortest arc onto its joint's
    /// place (its twist kept), limited, the next joint where the turned
    /// bone puts it. Stops early once the end lies within the tolerance;
    /// then the end bone turns toward the wanted rotation by its weight.
    ///
    /// @param pose       A pose of the skeleton (not a difference); the
    ///                   chain's turning bones' and the end's locals are
    ///                   written.
    /// @param skeleton   Its skeleton.
    /// @param solve      The solve; its step must be 0.
    /// @param reachedOut Receives whether the end lies within the
    ///                   tolerance of the goal at full weight; may be
    ///                   NULL.
    /// @return As maniPose_SolveCcd, but for a pole other than zero, which
    /// FABRIK takes, and a step other than 0, which it refuses with
    /// `mani_errorInvalid`.
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_SolveFabrik(maniPose* pose,
                                                            const maniSkeleton* skeleton,
                                                            const maniChainSolve* solve,
                                                            bool* reachedOut);

// The most feet a placement takes.
#define MANI_MAX_FEET 8u
// The most a placement turns a foot toward its ground's normal, pi
// radians.
#define MANI_FEET_MAX_TILT 3.14159265358979f

    // A foot of a placement: its leg as a two-bone chain (hip, knee and
    // ankle, each an ancestor of the next) and the ground below it, in
    // the pose's model space, as the program's ray down from the foot
    // found it.
    typedef struct maniFootSolve
    {
        uint32_t hip;
        uint32_t knee;
        uint32_t ankle;
        // A point of the ground below the foot, and the ground's normal
        // there (any length above 0).
        maniVec3 ground;
        maniVec3 normal;
        // As maniTwoBoneSolve's pole and hinge.
        maniVec3 pole;
        maniVec3 hinge;
        // In [0, 1]: the share of the ground's height and tilt the foot
        // takes; 0 keeps the foot where the pose has it.
        float weight;
    } maniFootSolve;

    // Feet placed on uneven ground: the pose's ground is the plane
    // through the model's origin across up, and each foot moves up by the
    // height of the ground below it, at its weight; the pelvis drops so
    // the lowest foot can reach, within a limit; each leg is solved onto
    // its foot's place; each foot keeps the rotation the pose gave it and
    // turns toward its ground's normal about its ankle, within a tilt.
    typedef struct maniFeetSolve
    {
        // A strict ancestor of every hip: the bone lowered.
        uint32_t pelvis;
        // The model's up (any length above 0).
        maniVec3 up;
        const maniFootSolve* feet;
        uint32_t count;
        // At least 0: the most the pelvis drops.
        float drop;
        // In [0, MANI_FEET_MAX_TILT]: the most a foot turns toward its
        // ground's normal, radians.
        float tilt;
        // In [0, 1]: each leg's soften, as maniTwoBoneSolve's.
        float soften;
    } maniFeetSolve;

    /// Places feet on uneven ground (slopes, steps, stairs). With up u,
    /// each foot's ankle at A in the input pose and its ground point G,
    /// the foot's height h = weight * dot(G, u). The pelvis drops along u
    /// by the largest -h, at least 0 and at most the drop limit. Then, in
    /// order, each leg is bent as maniPose_SolveTwoBone bends it (twist 0,
    /// weight 1) to put its ankle at A + h u. Then, in order, each ankle
    /// takes back the model rotation it had in the input pose (bending the
    /// leg does not turn the foot), turned about its origin, in model
    /// space, by its weight times the angle from u to the foot's normal,
    /// that angle at most the tilt, about the axis cross(u, normal) (no
    /// turn for a normal along u or against it). A foot of weight 0 stays
    /// where the pose had it: with the pelvis kept, its leg and ankle are
    /// not written and it counts as reached; with the pelvis dropped, its
    /// leg is bent without soften.
    ///
    /// No foot's hip, knee or ankle may be another foot's hip or an
    /// ancestor of it, so each step of a foot changes no other foot's
    /// chain.
    ///
    /// @param pose       A pose of the skeleton (not a difference); the
    ///                   pelvis's local translation and every hip's, knee's
    ///                   and ankle's local rotation are written.
    /// @param skeleton   Its skeleton.
    /// @param solve      The placement.
    /// @param reachedOut Receives count flags, as maniPose_SolveTwoBone's
    ///                   reachedOut for each leg; may be NULL.
    /// @param dropOut    Receives how far the pelvis dropped; may be NULL.
    /// @return `mani_success`; `mani_errorInvalid`, with nothing written,
    /// for a NULL pose, skeleton or solve, a pose of another skeleton or a
    /// difference, a count of 0 or past MANI_MAX_FEET, NULL feet, bones out
    /// of range or not in the order above, a foot's chain on another's,
    /// a vector not finite, an up or a normal of length 0, a weight or
    /// soften outside [0, 1], a drop below 0 or not finite, a tilt outside
    /// [0, MANI_FEET_MAX_TILT].
    /// @par Thread safety
    /// Safe from any thread; the pose is used by one thread at a time.
    MANI_NODISCARD MANI_API maniResult maniPose_PlaceFeet(maniPose* pose,
                                                          const maniSkeleton* skeleton,
                                                          const maniFeetSolve* solve,
                                                          bool* reachedOut, float* dropOut);

#ifdef __cplusplus
}
#endif

#endif // MAUL_ANIM_IK_H
