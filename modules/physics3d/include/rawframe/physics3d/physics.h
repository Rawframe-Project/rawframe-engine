#pragma once

// 3D physics in the World through Maul3D, whose types
// stay behind this module: physics2d's integration in three dimensions. One
// physics world per World, stepped once per tick by one system in the
// simulation phase, `rawframe.physics3d.step`:
//
//   1. bodies follow their entities, in entity order: an entity that gained
//      the three body components gets a body, one that lost them or is gone
//      loses it, and a changed Body3D makes the body again;
//   2. what gameplay wrote since the last step goes in: a Pose3D that is
//      not what the last step wrote is a teleport, which makes the body
//      again there, a Velocity3D likewise a new velocity, and an Impulse3D
//      is applied and cleared;
//   3. joints follow their entities as bodies do, and one whose body was
//      made again is made again with it;
//   4. every character (components.h) finds how far it can move along the
//      velocity gameplay wants and is given the velocity that takes it
//      there; then the world steps once, with the settings' substeps;
//   5. every Contact3D is written from the step's contact, hit, and overlap
//      streams, and every body's pose and velocity are written back;
//   6. every attached entity (components.h's Attach3D) is put at its
//      parent's pose and offset, parents before children.
//
// Gameplay systems that push bodies run before the step (`before
// rawframe.physics3d.step`); those that read where bodies went, after. The
// same components and the same writes give the same bits on every machine.

#include "rawframe/composition/participant.h"
#include "rawframe/execution/share.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/physics/collision.h"
#include "rawframe/physics/rewind.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/result/result.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/wind/wind.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_runtime/simulation.h"
#include "rawframe/world_snapshot/part.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace rawframe::physics3d {

/// A mesh, a ground or a stand as the physics takes it, private to the module.
struct PreparedMesh;

/// A mesh bodies may be made of: the identity a Mesh3D names it by, and its
/// triangles, shared with whatever else reads them; and the ground they were
/// made from where it is a terrain, which a body then collides as, the same
/// triangles for less memory. One of more than 254 cells a side is made of
/// several height fields, none of which may start past 10 km.
struct BodyMesh {
    std::uint64_t id = 0;
    std::shared_ptr<const mesh::Mesh> mesh;
    std::shared_ptr<const terrain::Ground> ground;
    /// What of it is solid (`solidOf`), all that a World needs: with it the
    /// mesh and the ground may be null, and Worlds share it. Without, each
    /// World makes its own.
    std::shared_ptr<const PreparedMesh> solid;
};

/// What of `mesh` is solid: of its ground where it has one, else of its
/// triangles; null for a mesh that is not valid.
[[nodiscard]] std::shared_ptr<const PreparedMesh> solidOf(const BodyMesh& mesh);

/// What of one thing in a stand stops others: a post from its foot at `at`,
/// meters from the body, up to `height`, with a round top; or a dome where it
/// is lower than its radius.
struct Trunk {
    std::array<float, 3> at{};
    float radius = 0;
    float height = 0;

    friend bool operator==(const Trunk&, const Trunk&) = default;
};

/// Trunks bodies may be made of, all in one static body: the identity a
/// Mesh3D names them by, no mesh's too, and each of them, none past 10 km.
/// They stand upright however the body is turned.
struct BodyStand {
    std::uint64_t id = 0;
    std::shared_ptr<const std::vector<Trunk>> trunks;
};

struct Physics3DSettings {
    /// Meters a second squared.
    float gravityX = 0;
    float gravityY = -10;
    float gravityZ = 0;
    /// Solver substeps per tick: accuracy, never catch-up.
    std::uint32_t substeps = 4;
    std::uint32_t bodyCapacity = 4096;
    std::uint32_t shapeCapacity = 4096;
    std::uint32_t jointCapacity = 1024;
    /// Mesh shapes at once. Maul3D takes at most 65,535 vertices and
    /// 65,535 triangles in one, so a larger mesh's body is made of several.
    /// A terrain is not a mesh here: its height fields count as shapes alone.
    std::uint32_t meshCapacity = 64;
    /// Every mesh a body may be made of, each identity once.
    std::vector<BodyMesh> meshes;
    /// Every stand a body may be made of, each identity once.
    std::vector<BodyStand> stands;
    /// Trunks in all of them together, some 6 KB each. There is room for
    /// each once beside `shapeCapacity`.
    std::uint32_t trunkCapacity = 65'536;
    bool sleeping = true;
    /// Ticks of every body's pose kept for casting back in time;
    /// nought keeps none.
    std::uint32_t historyTicks = 64;
    physics::CollisionDocument collision;
    /// The air that bodies with an AirDrag3D feel, as whoever gathers it left
    /// it before the step; none is air that stands.
    std::shared_ptr<const wind::Field> air;
};

struct Physics3DStatistics {
    std::uint64_t steps = 0;
    std::uint64_t bodiesMade = 0;
    std::uint64_t bodiesRemoved = 0;
    /// Bodies whose Body3D or Pose3D could not be made (a size that is not
    /// positive, a value that is not finite), or that found no room, until
    /// either changes. The log names the first eight.
    std::uint64_t bodiesRefused = 0;
    std::uint64_t teleports = 0;
    std::uint64_t velocitiesSet = 0;
    std::uint64_t impulses = 0;
    /// Kinematic targets carried out.
    std::uint64_t targets = 0;
    /// Constant forces applied (components.h's Force3D), one an entity a
    /// step, and align drives (Align3D) made and refused.
    std::uint64_t forcesApplied = 0;
    std::uint64_t alignsMade = 0;
    std::uint64_t alignsRefused = 0;
    /// Pushes of the air (components.h's AirDrag3D), one a body awake a step,
    /// and bodies the wind woke.
    std::uint64_t airPushes = 0;
    std::uint64_t airWoken = 0;
    /// Character moves made (components.h's Character3D), steps climbed,
    /// bodies pushed, carries by what a character stood on, and stances
    /// that could not grow yet.
    std::uint64_t characterMoves = 0;
    std::uint64_t stepsClimbed = 0;
    std::uint64_t characterPushes = 0;
    std::uint64_t charactersCarried = 0;
    std::uint64_t stancesWaiting = 0;
    /// Joints made, taken away with their entities, and refused (a body
    /// without one, values out of range), each once however long it waits.
    std::uint64_t jointsMade = 0;
    std::uint64_t jointsRemoved = 0;
    std::uint64_t jointsRefused = 0;
    /// Joints broken past their thresholds.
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

inline constexpr std::string_view kStepSystem = "rawframe.physics3d.step";
/// As a tick begins, the riders' poses are noted, and after its barrier who was
/// let out or got another seat in it is put there (physics/attachments.h).
inline constexpr std::string_view kAttachedBeginSystem = "rawframe.physics3d.attached_begin";
inline constexpr std::string_view kAttachedSettleSystem = "rawframe.physics3d.attached_settle";
/// While the World is edited, when nothing steps, the bodies follow their
/// entities all the same, unmoved by the physics, so what a ray meets is
/// what the author sees: a click in an editor's view picks it.
inline constexpr std::string_view kMirrorSystem = "rawframe.physics3d.mirror";

/// A static body's share of the static geometry: its entity, its
/// triangles' span of the indices, and the box its triangles fill.
struct StaticShape {
    world::EntityHandle entity;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::array<double, 3> low{};
    std::array<double, 3> high{};
};

/// The static bodies' shapes as triangles in World meters: the
/// surface other systems read the solid level from (the declared bake
/// input for navigation), which carries nothing of theirs. A box, a
/// cylinder's prism, and a mesh are their own triangles, wound outward; a
/// sphere and a capsule are their bounding boxes'. Sensors and bodies the
/// physics refused are left out; shapes are in entity order.
struct StaticGeometry {
    std::vector<std::array<double, 3>> vertices;
    std::vector<std::int32_t> indices;
    std::vector<StaticShape> shapes;
};

/// The static bodies' shapes and when they last changed, read only: what a
/// navmesh bakes from and what a client hears its walls as. Only from the
/// World's thread, between steps or from a system.
class StaticGeometrySource {
public:
    StaticGeometrySource() = default;
    StaticGeometrySource(const StaticGeometrySource&) = delete;
    StaticGeometrySource& operator=(const StaticGeometrySource&) = delete;
    virtual ~StaticGeometrySource() = default;

    /// A count that changes whenever a static body is made, made again, or
    /// removed: the static geometry is the same while it is.
    [[nodiscard]] virtual std::uint64_t staticRevision() const noexcept = 0;
    /// The static geometry as the last step left it, into `into`, its last
    /// contents replaced.
    virtual void staticGeometry(StaticGeometry& into) const = 0;
    /// How much of the way from `from` along `toward`, nought to one, a
    /// sphere of `radius` goes before a static solid stops it that collides
    /// with a body of the class `as`; nought where one holds it at the start.
    /// A class that is not nought is stopped by a mesh that is a sensor too,
    /// as the surface of a river is.
    [[nodiscard]] virtual float clearOf(const std::array<double, 3>& from,
                                        float radius,
                                        const std::array<float, 3>& toward,
                                        std::uint64_t as) const noexcept = 0;
};

/// Questions about where bodies are, answered from the last step, the
/// committed state. Only from the World's thread, between
/// steps or from a system.
class Physics3DQueries : public StaticGeometrySource {
public:
    Physics3DQueries() = default;

    /// The closest body along the ray from the origin to the origin plus
    /// `toward`, sensors included, of the collision class whose identity is
    /// `among` (a class the settings do not declare meets nothing), or of any
    /// for physics::kEveryClass.
    [[nodiscard]] virtual RayHit3D castRay(double originX,
                                           double originY,
                                           double originZ,
                                           float towardX,
                                           float towardY,
                                           float towardZ,
                                           std::uint64_t among) const noexcept = 0;
    /// The same ray against every body where it was at an earlier moment: on
    /// its way between two poses, and at the earlier of them if its entity
    /// jumped meanwhile (world::Jumps). The moment is clamped into the kept
    /// history, and never past the last step; a body without a trail back
    /// to it is tried where it is and its hit marked discontinuous, and one
    /// the moment's gate keeps is tried where it is. Nothing moves.
    [[nodiscard]] virtual RayHit3D castRayAt(double originX,
                                             double originY,
                                             double originZ,
                                             float towardX,
                                             float towardY,
                                             float towardZ,
                                             const physics::Moment& moment,
                                             std::uint64_t among) const noexcept = 0;
    /// Where `entity`, which is at `now`, was shown to the moment's viewer. One
    /// who rides (Attach3D) is in their seat of now, in what carries them where
    /// that was then; a body is where a ray cast back meets it. The viewer
    /// themselves, unless they ride, and what is not known are at `now`.
    [[nodiscard]] virtual Pose3D
    poseAt(world::EntityHandle entity, const Pose3D& now, const physics::Moment& moment) const noexcept = 0;
    /// The `index`th body that began, or that ended, to overlap `entity` in the
    /// last step, in the order its Contact3D counts them in; the null entity past
    /// the last, and for one that was gone as the step ended. A body needs no
    /// Contact3D for it.
    [[nodiscard]] virtual world::EntityHandle entered(world::EntityHandle entity,
                                                      std::uint32_t index) const noexcept = 0;
    [[nodiscard]] virtual world::EntityHandle exited(world::EntityHandle entity,
                                                     std::uint32_t index) const noexcept = 0;
    /// A sphere of `radius` swept from the origin along `toward`: the first
    /// body it meets, as a ray's answer; one it starts inside is met
    /// `inside`, at its start, with no normal (start_solid).
    [[nodiscard]] virtual RayHit3D castSphere(double originX,
                                              double originY,
                                              double originZ,
                                              float radius,
                                              float towardX,
                                              float towardY,
                                              float towardZ,
                                              std::uint64_t among) const noexcept = 0;
    /// Every body a sphere of `radius` at the point overlaps, sensors
    /// included, each once and in entity order, into `into`.
    virtual void overlapSphere(double x,
                               double y,
                               double z,
                               float radius,
                               std::uint64_t among,
                               std::vector<world::EntityHandle>& into) const = 0;
    /// The same of any shape a body may have but a mesh, turned as `from` is.
    /// One without a size meets nothing.
    [[nodiscard]] virtual RayHit3D castShape(const Probe3D& probe,
                                             const Pose3D& from,
                                             const std::array<float, 3>& toward,
                                             std::uint64_t among) const noexcept = 0;
    /// Every body that sweep meets, each once and where the shape first meets
    /// it, the nearest first, into `into`.
    virtual void castShapeEach(const Probe3D& probe,
                               const Pose3D& from,
                               const std::array<float, 3>& toward,
                               std::uint64_t among,
                               std::vector<RayHit3D>& into) const = 0;
    /// Every body along the ray of `castRay`, each once and where the ray first
    /// meets it, the nearest first, into `into`.
    virtual void castRayEach(double originX,
                             double originY,
                             double originZ,
                             float towardX,
                             float towardY,
                             float towardZ,
                             std::uint64_t among,
                             std::vector<RayHit3D>& into) const = 0;
    /// Every body a shape overlaps where `at` puts it, as the sphere's.
    virtual void overlapShape(const Probe3D& probe,
                              const Pose3D& at,
                              std::uint64_t among,
                              std::vector<world::EntityHandle>& into) const = 0;
    /// How many shapes the last of these questions had told it by the physics:
    /// each that an `Each` or an overlap found, and nought for the nearest of a
    /// ray or a sweep. A door charges its program by it.
    [[nodiscard]] virtual std::size_t toldLast() const noexcept = 0;
    /// How far from its origin any of the body of `entity` reaches, as the
    /// body was made; nought for an entity without a body, or one the
    /// physics refused.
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
class Physics3D final : public world_runtime::SystemContributor,
                        public Physics3DQueries,
                        public world_snapshot::StatePart {
public:
    /// Refuses settings out of range or meshes named twice or not valid
    /// (`invalid_settings`), a collision document that is not well formed
    /// (rawframe.physics's `invalid_document`), a processor that cannot run
    /// the build's kernels (`unsupported`), and a process with no room for
    /// another physics world (`capacity`; Maul3D keeps 64). `helpers` share the
    /// meshes among them and help with each step, which gives the same bits
    /// however many do; they outlive it.
    [[nodiscard]] static result::Result<std::unique_ptr<Physics3D>> create(const Physics3DSettings& settings,
                                                                           const execution::Helpers& helpers = {});
    ~Physics3D() override;

    /// Contributes kStepSystem, kMirrorSystem after it, and those of what
    /// is attached. The registry must hold the engine's physics components at the engine's sizes.
    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;

    [[nodiscard]] Physics3DStatistics statistics() const noexcept;
    /// The physics world's state digest after the last step: equal on two
    /// machines exactly when every body is.
    [[nodiscard]] std::uint64_t digest() const noexcept;

    [[nodiscard]] RayHit3D castRay(double originX,
                                   double originY,
                                   double originZ,
                                   float towardX,
                                   float towardY,
                                   float towardZ,
                                   std::uint64_t among) const noexcept override;
    [[nodiscard]] RayHit3D castRayAt(double originX,
                                     double originY,
                                     double originZ,
                                     float towardX,
                                     float towardY,
                                     float towardZ,
                                     const physics::Moment& moment,
                                     std::uint64_t among) const noexcept override;
    [[nodiscard]] Pose3D
    poseAt(world::EntityHandle entity, const Pose3D& now, const physics::Moment& moment) const noexcept override;
    [[nodiscard]] world::EntityHandle entered(world::EntityHandle entity, std::uint32_t index) const noexcept override;
    [[nodiscard]] world::EntityHandle exited(world::EntityHandle entity, std::uint32_t index) const noexcept override;
    [[nodiscard]] RayHit3D castSphere(double originX,
                                      double originY,
                                      double originZ,
                                      float radius,
                                      float towardX,
                                      float towardY,
                                      float towardZ,
                                      std::uint64_t among) const noexcept override;
    void overlapSphere(double x,
                       double y,
                       double z,
                       float radius,
                       std::uint64_t among,
                       std::vector<world::EntityHandle>& into) const override;
    [[nodiscard]] RayHit3D castShape(const Probe3D& probe,
                                     const Pose3D& from,
                                     const std::array<float, 3>& toward,
                                     std::uint64_t among) const noexcept override;
    void castShapeEach(const Probe3D& probe,
                       const Pose3D& from,
                       const std::array<float, 3>& toward,
                       std::uint64_t among,
                       std::vector<RayHit3D>& into) const override;
    void castRayEach(double originX,
                     double originY,
                     double originZ,
                     float towardX,
                     float towardY,
                     float towardZ,
                     std::uint64_t among,
                     std::vector<RayHit3D>& into) const override;
    void overlapShape(const Probe3D& probe,
                      const Pose3D& at,
                      std::uint64_t among,
                      std::vector<world::EntityHandle>& into) const override;
    [[nodiscard]] std::size_t toldLast() const noexcept override;
    [[nodiscard]] std::uint64_t staticRevision() const noexcept override;
    void staticGeometry(StaticGeometry& into) const override;
    [[nodiscard]] float clearOf(const std::array<double, 3>& from,
                                float radius,
                                const std::array<float, 3>& toward,
                                std::uint64_t as) const noexcept override;
    [[nodiscard]] double reach(world::EntityHandle entity) const noexcept override;
    [[nodiscard]] std::uint64_t reachVersion() const noexcept override;

    [[nodiscard]] base::Bits128 partIdentity() const noexcept override;
    [[nodiscard]] std::string_view partName() const noexcept override;
    [[nodiscard]] result::Status capturePart(const world::World& world,
                                             world_snapshot::PartWriter& into) const override;
    [[nodiscard]] result::Result<bool> restorePart(const world::World& world,
                                                   world_snapshot::PartReader& from) override;

    struct State;
    explicit Physics3D(std::unique_ptr<State> state) noexcept;

private:
    std::unique_ptr<State> state_;
};

/// What the loaded game says about 3D physics; provided by the participant
/// that loads a game.
class Physics3DPlan {
public:
    Physics3DPlan() = default;
    Physics3DPlan(const Physics3DPlan&) = delete;
    Physics3DPlan& operator=(const Physics3DPlan&) = delete;
    virtual ~Physics3DPlan() = default;

    /// None for a game without 3D physics.
    [[nodiscard]] virtual const std::optional<Physics3DSettings>& physics3d() const noexcept = 0;
    /// Where the game's scripts ask about bodies, from the physics made for
    /// it until that physics goes (null).
    virtual void attach(const Physics3DQueries* queries) noexcept = 0;
};

inline constexpr composition::Capability<Physics3DPlan> kPhysics3DPlan{"rawframe.physics3d.plan"};

} // namespace rawframe::physics3d
