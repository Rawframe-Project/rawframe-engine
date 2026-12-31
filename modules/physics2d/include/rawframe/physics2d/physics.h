#pragma once

// 2D physics in the World through Maul2D, whose types
// stay behind this module. One physics world per World, stepped once per
// tick by one system in the simulation phase, `rawframe.physics2d.step`:
//
//   1. bodies follow their entities, in entity order: an entity that gained
//      the three body components gets a body, one that lost them or is gone
//      loses it, and a changed Body2D makes the body again;
//   2. what gameplay wrote since the last step goes in: a Pose2D that is
//      not what the last step wrote is a teleport, which makes the body
//      again there (so a body put somewhere carries nothing of where it was,
//      and steps as one made there would: what a predicting client relies
//      on), a Velocity2D likewise a new velocity, and an Impulse2D is
//      applied and cleared;
//   3. joints follow their entities as bodies do, and one whose body was
//      made again is made again with it;
//   4. every character (components.h) finds how far it can move along the
//      velocity gameplay wants and is given the velocity that takes it
//      there; then the world steps once, with the settings' substeps;
//   5. every Contact2D is written from the step's contact and overlap
//      streams, and every body's pose and velocity are written back;
//   6. every attached entity (components.h's Attach2D) is put at its
//      parent's pose and offset, parents before children.
//
// Gameplay systems that push bodies run before the step (`before
// rawframe.physics2d.step`); those that read where bodies went, after. The
// same components and the same writes give the same bits on every machine:
// nothing here depends on addresses, hash order, or time.

#include "rawframe/composition/participant.h"
#include "rawframe/execution/share.h"
#include "rawframe/physics/collision.h"
#include "rawframe/physics/rewind.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/result/result.h"
#include "rawframe/tilemap/tilemap.h"
#include "rawframe/wind/wind.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_runtime/simulation.h"
#include "rawframe/world_snapshot/part.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::physics2d {

/// A tilemap bodies may be made of: the identity a Tiles2D names it by, and
/// its tiles.
struct BodyTilemap {
    std::uint64_t id = 0;
    std::shared_ptr<const tilemap::Tilemap> map;
};

struct Physics2DSettings {
    /// Meters a second squared.
    float gravityX = 0;
    float gravityY = -10;
    /// Solver substeps per tick: accuracy, never catch-up.
    std::uint32_t substeps = 4;
    std::uint32_t bodyCapacity = 4096;
    std::uint32_t shapeCapacity = 4096;
    std::uint32_t jointCapacity = 1024;
    bool sleeping = true;
    /// Ticks of every body's pose kept for casting back in time;
    /// nought keeps none.
    std::uint32_t historyTicks = 64;
    /// Every tilemap a body may be made of, each identity once.
    std::vector<BodyTilemap> tilemaps;
    physics::CollisionDocument collision;
    /// The air that bodies with an AirDrag2D feel, as whoever gathers it left
    /// it before the step; none is air that stands.
    std::shared_ptr<const wind::Field> air;
};

struct Physics2DStatistics {
    std::uint64_t steps = 0;
    std::uint64_t bodiesMade = 0;
    std::uint64_t bodiesRemoved = 0;
    /// Bodies whose Body2D or Pose2D could not be made (a size that is not
    /// positive, a value that is not finite), until either changes.
    std::uint64_t bodiesRefused = 0;
    std::uint64_t teleports = 0;
    std::uint64_t velocitiesSet = 0;
    std::uint64_t impulses = 0;
    /// Kinematic targets carried out.
    std::uint64_t targets = 0;
    /// Constant forces applied (components.h's Force2D), one an entity a
    /// step, and align drives (Align2D) made and refused.
    std::uint64_t forcesApplied = 0;
    std::uint64_t alignsMade = 0;
    std::uint64_t alignsRefused = 0;
    /// Pushes of the air (components.h's AirDrag2D), one a body awake a step,
    /// and bodies the wind woke.
    std::uint64_t airPushes = 0;
    std::uint64_t airWoken = 0;
    /// Character moves made (components.h's Character2D), steps climbed,
    /// bodies pushed, carries by what a character stood on, and stances
    /// that could not grow yet.
    std::uint64_t characterMoves = 0;
    std::uint64_t stepsClimbed = 0;
    std::uint64_t characterPushes = 0;
    std::uint64_t charactersCarried = 0;
    std::uint64_t stancesWaiting = 0;
    /// Joints made, taken away with their entities, and refused (a body
    /// without one, values out of range, any other shape of axes), each once
    /// however long it waits.
    std::uint64_t jointsMade = 0;
    std::uint64_t jointsRemoved = 0;
    std::uint64_t jointsRefused = 0;
    /// Joints broken past their limits.
    std::uint64_t jointsBroken = 0;
    /// Attachments that could not follow (no parent pose, a loop, a body of
    /// their own), each counted when it first could not.
    std::uint64_t attachmentsRefused = 0;
    /// Contacts and sensor overlaps that began.
    std::uint64_t contactsBegun = 0;
    std::uint64_t overlapsBegun = 0;
    /// Rays cast back in time, and those whose moment had to be clamped.
    std::uint64_t raysRewound = 0;
    std::uint64_t rewindsClamped = 0;
    /// Calls that the library refused as wrong. A body or a joint that it
    /// cannot make, tried again while it waits, is one; any other is a fault of
    /// this module.
    std::uint64_t callsRefused = 0;
};

inline constexpr std::string_view kStepSystem = "rawframe.physics2d.step";
/// As a tick begins, the riders' poses are noted, and after its barrier who was
/// let out or got another seat in it is put there (physics/attachments.h).
inline constexpr std::string_view kAttachedBeginSystem = "rawframe.physics2d.attached_begin";
inline constexpr std::string_view kAttachedSettleSystem = "rawframe.physics2d.attached_settle";

/// Questions about where bodies are, answered from the last step: what
/// gameplay sees between steps.
/// Only from the World's thread, between steps or from a system.
class Physics2DQueries {
public:
    Physics2DQueries() = default;
    Physics2DQueries(const Physics2DQueries&) = delete;
    Physics2DQueries& operator=(const Physics2DQueries&) = delete;
    virtual ~Physics2DQueries() = default;

    /// The closest body along the ray from the origin to the origin plus
    /// `toward`, sensors included, of the collision class whose identity is
    /// `among` (a class the settings do not declare meets nothing), or of any
    /// for physics::kEveryClass.
    [[nodiscard]] virtual RayHit2D
    castRay(double originX, double originY, float towardX, float towardY, std::uint64_t among) const noexcept = 0;
    /// The same ray against every body where it was at an earlier moment: on
    /// its way between two poses, and at the earlier of them if its entity
    /// jumped meanwhile (world::Jumps). The moment is clamped into the kept
    /// history, and never past the last step; a body without a trail back
    /// to it is tried where it is and its hit marked discontinuous, and one
    /// the moment's gate keeps is tried where it is. Nothing moves.
    [[nodiscard]] virtual RayHit2D castRayAt(double originX,
                                             double originY,
                                             float towardX,
                                             float towardY,
                                             const physics::Moment& moment,
                                             std::uint64_t among) const noexcept = 0;
    /// Where `entity`, which is at `now`, was shown to the moment's viewer. One
    /// who rides (Attach2D) is in their seat of now, in what carries them where
    /// that was then; a body is where a ray cast back meets it. The viewer
    /// themselves, unless they ride, and what is not known are at `now`.
    [[nodiscard]] virtual Pose2D
    poseAt(world::EntityHandle entity, const Pose2D& now, const physics::Moment& moment) const noexcept = 0;
    /// The `index`th body that began, or that ended, to overlap `entity` in the
    /// last step, in the order its Contact2D counts them in; the null entity past
    /// the last, and for one that was gone as the step ended. A body needs no
    /// Contact2D for it.
    [[nodiscard]] virtual world::EntityHandle entered(world::EntityHandle entity,
                                                      std::uint32_t index) const noexcept = 0;
    [[nodiscard]] virtual world::EntityHandle exited(world::EntityHandle entity,
                                                     std::uint32_t index) const noexcept = 0;
    /// A circle of `radius` swept from the origin along `toward`: the first
    /// body it meets, as a ray's answer; one it starts inside is met
    /// `inside`, at its start, with no normal (start_solid).
    [[nodiscard]] virtual RayHit2D castCircle(double originX,
                                              double originY,
                                              float radius,
                                              float towardX,
                                              float towardY,
                                              std::uint64_t among) const noexcept = 0;
    /// Every body a circle of `radius` at the point overlaps, sensors
    /// included, each once and in entity order, into `into`.
    virtual void overlapCircle(
        double x, double y, float radius, std::uint64_t among, std::vector<world::EntityHandle>& into) const = 0;
    /// The same of any shape a body may have but tiles, turned as `from` is.
    /// One without a size meets nothing.
    [[nodiscard]] virtual RayHit2D castShape(const Probe2D& probe,
                                             const Pose2D& from,
                                             const std::array<float, 2>& toward,
                                             std::uint64_t among) const noexcept = 0;
    /// Every body that sweep meets, each once and where the shape first meets
    /// it, the nearest first, into `into`.
    virtual void castShapeEach(const Probe2D& probe,
                               const Pose2D& from,
                               const std::array<float, 2>& toward,
                               std::uint64_t among,
                               std::vector<RayHit2D>& into) const = 0;
    /// Every body along the ray of `castRay`, each once and where the ray first
    /// meets it, the nearest first, into `into`.
    virtual void castRayEach(double originX,
                             double originY,
                             float towardX,
                             float towardY,
                             std::uint64_t among,
                             std::vector<RayHit2D>& into) const = 0;
    /// Every body a shape overlaps where `at` puts it, as the circle's.
    virtual void overlapShape(const Probe2D& probe,
                              const Pose2D& at,
                              std::uint64_t among,
                              std::vector<world::EntityHandle>& into) const = 0;
    /// How many shapes the last of these questions had told it by the physics:
    /// each that an `Each` or an overlap found, and nought for the nearest of a
    /// ray or a sweep. A door charges its program by it.
    [[nodiscard]] virtual std::size_t toldLast() const noexcept = 0;
    /// How far from its origin any of the body of `entity` reaches, as the
    /// body was made: a tiles body's farthest solid cell from the map's
    /// top-left; nought for an entity without a body, or one the physics
    /// refused.
    [[nodiscard]] virtual double reach(world::EntityHandle entity) const noexcept = 0;
    /// Moves on whenever a body was made, made anew or taken away, and with it
    /// whenever a reach may have changed.
    [[nodiscard]] virtual std::uint64_t reachVersion() const noexcept = 0;
};

/// It is a part of the World's checkpoints too: what the solver carries from
/// one step to the next (contacts settled, who sleeps) is in no component, and
/// without it a restored World steps otherwise. Restored of another version of
/// the physics library, or in a World set up otherwise, its bodies are made
/// from their components.
class Physics2D final : public world_runtime::SystemContributor,
                        public Physics2DQueries,
                        public world_snapshot::StatePart {
public:
    /// Refuses settings out of range or tilemaps named twice, nought, or
    /// null (`invalid_settings`), a collision document that is not well
    /// formed (rawframe.physics's `invalid_document`), a processor that
    /// cannot run the build's kernels (`unsupported`), and a process with no
    /// room for another physics world (`capacity`). `helpers` help with each
    /// step, which gives the same bits however many do; they outlive it.
    [[nodiscard]] static result::Result<std::unique_ptr<Physics2D>> create(const Physics2DSettings& settings,
                                                                           const execution::Helpers& helpers = {});
    ~Physics2D() override;

    /// Contributes kStepSystem and those of what is attached. The registry must hold the physics
    /// components (componentLayouts()) at the engine's sizes.
    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;

    [[nodiscard]] Physics2DStatistics statistics() const noexcept;
    /// The physics world's state digest after the last step: equal on two
    /// machines exactly when every body is.
    [[nodiscard]] std::uint64_t digest() const noexcept;

    [[nodiscard]] RayHit2D
    castRay(double originX, double originY, float towardX, float towardY, std::uint64_t among) const noexcept override;
    [[nodiscard]] RayHit2D castRayAt(double originX,
                                     double originY,
                                     float towardX,
                                     float towardY,
                                     const physics::Moment& moment,
                                     std::uint64_t among) const noexcept override;
    [[nodiscard]] Pose2D
    poseAt(world::EntityHandle entity, const Pose2D& now, const physics::Moment& moment) const noexcept override;
    [[nodiscard]] world::EntityHandle entered(world::EntityHandle entity, std::uint32_t index) const noexcept override;
    [[nodiscard]] world::EntityHandle exited(world::EntityHandle entity, std::uint32_t index) const noexcept override;
    [[nodiscard]] RayHit2D castCircle(double originX,
                                      double originY,
                                      float radius,
                                      float towardX,
                                      float towardY,
                                      std::uint64_t among) const noexcept override;
    void overlapCircle(
        double x, double y, float radius, std::uint64_t among, std::vector<world::EntityHandle>& into) const override;
    [[nodiscard]] RayHit2D castShape(const Probe2D& probe,
                                     const Pose2D& from,
                                     const std::array<float, 2>& toward,
                                     std::uint64_t among) const noexcept override;
    void castShapeEach(const Probe2D& probe,
                       const Pose2D& from,
                       const std::array<float, 2>& toward,
                       std::uint64_t among,
                       std::vector<RayHit2D>& into) const override;
    void castRayEach(double originX,
                     double originY,
                     float towardX,
                     float towardY,
                     std::uint64_t among,
                     std::vector<RayHit2D>& into) const override;
    void overlapShape(const Probe2D& probe,
                      const Pose2D& at,
                      std::uint64_t among,
                      std::vector<world::EntityHandle>& into) const override;
    [[nodiscard]] std::size_t toldLast() const noexcept override;
    [[nodiscard]] double reach(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] std::uint64_t reachVersion() const noexcept override;

    [[nodiscard]] base::Bits128 partIdentity() const noexcept override;
    [[nodiscard]] std::string_view partName() const noexcept override;
    [[nodiscard]] result::Status capturePart(const world::World& world,
                                             world_snapshot::PartWriter& into) const override;
    [[nodiscard]] result::Result<bool> restorePart(const world::World& world,
                                                   world_snapshot::PartReader& from) override;

    struct State;
    explicit Physics2D(std::unique_ptr<State> state) noexcept;

private:
    std::unique_ptr<State> state_;
};

/// What the loaded game says about physics; provided by the participant
/// that loads a game.
class Physics2DPlan {
public:
    Physics2DPlan() = default;
    Physics2DPlan(const Physics2DPlan&) = delete;
    Physics2DPlan& operator=(const Physics2DPlan&) = delete;
    virtual ~Physics2DPlan() = default;

    /// None for a game without 2D physics.
    [[nodiscard]] virtual const std::optional<Physics2DSettings>& physics2d() const noexcept = 0;
    /// Where the game's scripts ask about bodies, from the physics made for
    /// it until that physics goes (null).
    virtual void attach(const Physics2DQueries* queries) noexcept = 0;
};

inline constexpr composition::Capability<Physics2DPlan> kPhysics2DPlan{"rawframe.physics2d.plan"};

} // namespace rawframe::physics2d
