#include "rawframe/physics3d/physics.h"

#include "bodies.h"
#include "casts.h"
#include "characters.h"
#include "contacts.h"
#include "drives.h"
#include "geometry.h"
#include "joints.h"
#include "kept.h"
#include "meshes.h"
#include "probes.h"
#include "rawframe/execution/step_workers.h"
#include "rawframe/physics/attachments.h"
#include "rawframe/physics/filters.h"
#include "rawframe/physics/joint_refusals.h"
#include "rawframe/physics/rewind.h"
#include "rawframe/physics/step_overlaps.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/errors.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/query.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <maul3d/maul3d.h>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>

namespace rawframe::physics3d {

namespace {

/// The awake bodies from which workers help with a step. Timed on an Apple M5
/// Pro with crates that touch one another: by 64 they cost 5 microseconds, by 96
/// they save 10.
constexpr std::size_t kLeastAwake = 96;

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, Physics3DError error, std::string_view why) {
    return result::fail(errorClass, kPhysics3DDomain, code(error), why);
}

constexpr diagnostics::EventIdentity kBodyRefused{"physics3d", "body_refused"};
constexpr diagnostics::EventIdentity kJointRefused{"physics3d", "joint_refused"};
/// The refused bodies the log names; those after are only counted.
constexpr std::uint64_t kRefusalsTold = 8;

/// Why a body was refused: for room, or for what it is, which the body has to
/// change and no setting does.
std::string_view reasonOf(m3Result outcome) noexcept {
    return outcome == m3_errorCapacity ? "it needs more bodies, shapes or meshes than the World has room for"
                                       : "its shape, mesh, class, mass, pose or velocity is none a body can have";
}

} // namespace

struct Physics3D::State {
    Physics3DSettings settings;
    /// The collision document as Maul3D's filter bits.
    physics::CollisionFilters filters;
    /// Entity pairs overlapping now, lower entity first, and through how
    /// many pairs of shapes: an overlap begins and ends for the entities when
    /// the count leaves and returns to nought.
    std::map<std::pair<world::EntityHandle, world::EntityHandle>, std::uint32_t> overlapping;
    /// The pairs that overlapped until a body of theirs was removed, since the
    /// last report.
    std::vector<std::pair<world::EntityHandle, world::EntityHandle>> departed;
    /// What began and ended to overlap in the last step.
    physics::StepOverlaps lastMet;
    /// The last tick stepped.
    std::uint64_t lastTick = 0;
    bool stepped = false;
    mutable std::uint64_t raysRewound = 0;
    mutable std::uint64_t rewindsClamped = 0;
    mutable std::vector<m3CastHit> rayHits;
    mutable std::vector<m3ShapeId> overlapShapes;
    mutable std::vector<std::pair<world::EntityHandle, std::uint32_t>> met;
    /// How many shapes the last question had told it (`toldLast`).
    mutable std::size_t told = 0;
    m3World* physics = nullptr;
    Physics3DStatistics statistics;
    /// The bodies refused and not yet told of, and why.
    std::vector<std::pair<world::EntityHandle, std::string_view>> untold;
    std::map<world::EntityHandle, Mapped> mapped;
    /// Counts the bodies made, made anew and taken away.
    std::uint64_t reachVersion = 0;
    std::optional<world::Query<world::Read<Body3D>, world::Change<Pose3D>, world::Change<Velocity3D>>> bodies;
    std::optional<schema::ComponentRuntimeId> impulse;
    std::optional<schema::ComponentRuntimeId> target;
    std::optional<schema::ComponentRuntimeId> contact;
    std::optional<schema::ComponentRuntimeId> character;
    std::optional<schema::ComponentRuntimeId> jumps;
    std::optional<schema::ComponentRuntimeId> meshShape;
    PreparedMeshes meshes;
    /// What the physics world was made with, and what a snapshot of it is
    /// taken under (`setupOf`), worked out when first asked.
    m3WorldDef madeAs{};
    /// Who helps with a step; outlives the physics.
    std::unique_ptr<execution::StepWorkers> workers;
    mutable std::optional<base::Sha256Digest> setup;
    std::optional<world::Query<world::Write<Joint3D>>> jointQuery;
    physics::Attachments<Attach3D, Pose3D, Body3D> attachments;
    std::optional<Drives> drives;
    std::map<world::EntityHandle, MappedJoint> joints;
    physics::JointRefusals jointRefusals;
    std::vector<std::pair<world::EntityHandle, Joint3D*>> jointRows;
    /// Whose each live shape is, by its index; the generation tells a
    /// reused index from the shape an event names.
    ShapeOwners owners;
    std::vector<m3ContactData> touching;
    std::vector<schema::ComponentRuntimeId> reads;
    std::vector<schema::ComponentRuntimeId> writes;
    std::unique_ptr<world::System> system;
    std::unique_ptr<world::System> mirrorSystem;
    std::vector<Row> rows;
    /// Changes whenever a static body is made or removed.
    std::uint64_t staticRevision = 0;

    ~State() {
        if (physics != nullptr) {
            m3DestroyWorld(physics);
        }
    }

    [[nodiscard]] bool make(const Row& row, Mapped& into) {
        const Body3D& body = *row.body;
        into.made = body;
        into.pose = *row.pose;
        into.velocity = *row.velocity;
        ++reachVersion;
        into.body = {};
        into.shape = {};
        into.trigger = {};
        into.pieces.clear();
        into.mesh = meshOf(row);
        into.reach = reachOf(body);
        into.kept.since.reset();
        into.character = row.character != nullptr;
        into.halfHeight = halfHeightOf(row);
        into.riding = {};
        const auto kClass = filters.classIndex(body.collisionClass);
        const PreparedMesh* kMesh = nullptr;
        if (body.shape == static_cast<std::uint8_t>(Shape::Mesh)) {
            const auto kFound = meshes.find(into.mesh);
            kMesh = kFound != meshes.end() && !kFound->second->empty() ? kFound->second.get() : nullptr;
            into.reach = kMesh != nullptr ? kMesh->reach : 0;
        }
        into.refused = false;
        if (!makeable(body, *row.pose, *row.velocity) || !kClass.has_value() ||
            (body.shape == static_cast<std::uint8_t>(Shape::Mesh) && kMesh == nullptr)) {
            return refuseBody(row.entity, into, reasonOf(m3_errorInvalid));
        }
        m3BodyDef definition = m3DefaultBodyDef();
        definition.type = body.motion;
        definition.position = m3Pos3{row.pose->x, row.pose->y, row.pose->z};
        // What stands in a stand is upright, as it is drawn.
        into.upright = kMesh != nullptr && !kMesh->posts.empty();
        definition.rotation = into.upright ? m3Quat{0, 0, 0, 1} : rotationOf(*row.pose);
        definition.linearVelocity = m3Vec3{row.velocity->x, row.velocity->y, row.velocity->z};
        definition.angularVelocity = m3Vec3{row.velocity->angularX, row.velocity->angularY, row.velocity->angularZ};
        definition.linearDamping = body.linearDamping;
        definition.angularDamping = body.angularDamping;
        definition.enableBullet = body.bullet;
        definition.dominance = body.dominance;
        if (body.fixedRotation) {
            definition.motionLocks.angularX = true;
            definition.motionLocks.angularY = true;
            definition.motionLocks.angularZ = true;
        }
        m3BodyId kBody{};
        if (const m3Result kOutcome = m3CreateBody(physics, &definition, &kBody); kOutcome != m3_success) {
            return refuseBody(row.entity, into, reasonOf(kOutcome));
        }
        if (body.motion == static_cast<std::uint8_t>(physics::Motion::Static)) {
            ++staticRevision;
        }
        m3ShapeDef shape = m3DefaultShapeDef();
        // Maul3D wants every shape to have a density: nought is taken as
        // a kilogram a cubic meter, which a body that is not dynamic never
        // feels.
        shape.density = body.density > 0 ? body.density : 1;
        shape.friction = body.friction;
        shape.restitution = body.restitution;
        shape.isSensor = body.sensor;
        shape.enableHitEvents = !body.sensor;
        const physics::ClassFilter& filter = filters.filter(*kClass);
        shape.categoryBits =
            body.sensor ? physics::CollisionFilters::sensorBit(*kClass) : physics::CollisionFilters::solidBit(*kClass);
        shape.maskBits = body.sensor ? filter.sensorMask : filter.solidMask;
        if (into.character) {
            shape.maskBits &= ~physics::kCharacterQuery;
        }
        if (body.motion == static_cast<std::uint8_t>(physics::Motion::Static) && !body.sensor) {
            shape.maskBits |= physics::kStill;
        }
        // The shape made, or the null shape where Maul3D refused it, and why.
        m3Result result = m3_success;
        const auto kShape = [&](const m3ShapeDef& definitionOf) {
            m3ShapeId made{};
            result = m3_errorInvalid;
            switch (static_cast<Shape>(body.shape)) {
            case Shape::Sphere: {
                const m3Sphere kSphere{.center = {0, 0, 0}, .radius = body.width};
                result = m3CreateSphereShape(physics, kBody, &definitionOf, &kSphere, &made);
                break;
            }
            case Shape::Box:
                result =
                    m3CreateBoxShape(physics, kBody, &definitionOf, m3Vec3{body.width, body.height, body.depth}, &made);
                break;
            case Shape::Capsule: {
                const m3Capsule kCapsule{
                    .point1 = {0, -into.halfHeight, 0}, .point2 = {0, into.halfHeight, 0}, .radius = body.width};
                result = m3CreateCapsuleShape(physics, kBody, &definitionOf, &kCapsule, &made);
                break;
            }
            case Shape::Cylinder: {
                const m3Cylinder kCylinder{
                    .point1 = {0, -body.height, 0}, .point2 = {0, body.height, 0}, .radius = body.width};
                result = m3CreateCylinderShape(physics, kBody, &definitionOf, &kCylinder, kCylinderSides, &made);
                break;
            }
            case Shape::Mesh:
                break;
            }
            return result == m3_success ? made : m3ShapeId{};
        };
        if (kMesh != nullptr) {
            // Maul3D's sensors have an inside, which a mesh has not: one that
            // is a sensor is asked and touches nothing.
            if (body.sensor) {
                shape.isSensor = false;
                shape.maskBits = physics::kStill;
            }
            return makeMesh(row.entity, *kMesh, kBody, shape, into);
        }
        const m3ShapeId kMade = kShape(shape);
        m3ShapeId twin{};
        if (kMade.index1 != 0 && !body.sensor && filter.triggerMask != 0) {
            m3ShapeDef sensor = shape;
            sensor.isSensor = true;
            sensor.enableHitEvents = false;
            // Sensors weigh: the least density adds next to nothing.
            sensor.density = kTwinDensity;
            sensor.categoryBits = physics::CollisionFilters::sensorBit(*kClass);
            sensor.maskBits = filter.triggerMask;
            twin = kShape(sensor);
        }
        if (kMade.index1 == 0 || (!body.sensor && filter.triggerMask != 0 && twin.index1 == 0)) {
            // A body made a moment ago, with nothing joined to it yet.
            static_cast<void>(m3DestroyBody(physics, kBody));
            return refuseBody(row.entity, into, reasonOf(result));
        }
        into.body = kBody;
        into.shape = kMade;
        into.trigger = twin;
        owners[kMade.index1] = {kMade.generation, row.entity};
        if (twin.index1 != 0) {
            owners[twin.index1] = {twin.generation, row.entity};
        }
        ++statistics.bodiesMade;
        return true;
    }

    /// Leaves the body unmade until what it is made from changes.
    bool refuseBody(world::EntityHandle entity, Mapped& into, std::string_view why) {
        into.refused = true;
        if (++statistics.bodiesRefused <= kRefusalsTold) {
            untold.emplace_back(entity, why);
        }
        return false;
    }

    /// Says which bodies and joints were refused.
    void tell(const diagnostics::Emitter& emitter) {
        for (const auto& [kEntity, kWhy] : untold) {
            emitter.log(
                diagnostics::Severity::Warning,
                kBodyRefused,
                "a 3D body could not be made, and everything passes through it",
                {diagnostics::field("entity", std::uint64_t{kEntity.slot}), diagnostics::field("reason", kWhy)});
        }
        untold.clear();
        jointRefusals.tell(emitter, kJointRefused);
    }

    /// A mesh body's shapes, one a height field, one a piece and one a
    /// trunk, each in their order: which one was met says which it is. A mesh
    /// never triggers: it has no twin.
    [[nodiscard]] bool makeMesh(world::EntityHandle entity,
                                const PreparedMesh& prepared,
                                m3BodyId body,
                                const m3ShapeDef& shape,
                                Mapped& into) {
        std::vector<m3ShapeId> made;
        m3Result outcome = m3_success;
        for (const PreparedMesh::Field& kField : prepared.fields) {
            if (outcome != m3_success) {
                break;
            }
            m3ShapeDef placed = shape;
            placed.localPosition = kField.at;
            outcome = m3CreateHeightFieldShape(physics,
                                               body,
                                               &placed,
                                               kField.heights.data(),
                                               kField.columns,
                                               kField.rows,
                                               kField.cell,
                                               &made.emplace_back());
            if (outcome == m3_success && !kField.cells.empty()) {
                m3HeightFieldShape_SetMaterials(physics, made.back(), nullptr, 0, kField.cells.data());
            }
        }
        for (const PreparedMesh::Piece& kPiece : prepared.pieces) {
            if (outcome != m3_success) {
                break;
            }
            outcome = m3CreateMeshShape(physics,
                                        body,
                                        &shape,
                                        kPiece.vertices.data(),
                                        static_cast<std::int32_t>(kPiece.vertices.size()),
                                        kPiece.indices.data(),
                                        static_cast<std::int32_t>(kPiece.indices.size() / 3),
                                        &made.emplace_back());
        }
        for (const PreparedMesh::Post& kPost : prepared.posts) {
            if (outcome != m3_success) {
                break;
            }
            if (kPost.low.y == kPost.top.y) {
                const m3Sphere kDome{.center = kPost.top, .radius = kPost.radius};
                outcome = m3CreateSphereShape(physics, body, &shape, &kDome, &made.emplace_back());
            } else {
                const m3Capsule kUpright{.point1 = kPost.low, .point2 = kPost.top, .radius = kPost.radius};
                outcome = m3CreateCapsuleShape(physics, body, &shape, &kUpright, &made.emplace_back());
            }
        }
        if (outcome != m3_success) {
            // A body made a moment ago, with nothing joined to it yet.
            static_cast<void>(m3DestroyBody(physics, body));
            return refuseBody(entity, into, reasonOf(outcome));
        }
        into.body = body;
        into.shape = made.front();
        into.pieces.assign(made.begin() + 1, made.end());
        for (const m3ShapeId kMade : made) {
            owners[kMade.index1] = {kMade.generation, entity};
        }
        ++statistics.bodiesMade;
        return true;
    }

    /// The entity whose body a shape is, or the null entity for a shape
    /// already gone.
    [[nodiscard]] world::EntityHandle ownerOf(m3ShapeId shape) const {
        return shapeOwner(owners, shape);
    }

    /// Every Contact3D of a body, from this step's event streams and what
    /// touches and overlaps now, all in Maul3D's canonical order.
    void report(world::World& world) {
        reportContacts(world,
                       ContactReport{.physics = physics,
                                     .rows = &rows,
                                     .owners = &owners,
                                     .contact = *contact,
                                     .overlapping = &overlapping,
                                     .departed = &departed,
                                     .met = &lastMet,
                                     .touching = &touching,
                                     .statistics = &statistics});
    }

    /// The solids a character of `body` meets: its class's, never a
    /// character's.
    [[nodiscard]] m3QueryFilter characterFilter(const Body3D& body) const {
        return m3QueryFilter{.categoryBits = physics::kCharacterQuery,
                             .maskBits =
                                 filters.filter(*filters.classIndex(body.collisionClass)).solidMask & physics::kSolids};
    }

    /// A character's move this tick, as the velocity its kinematic body
    /// steps with, after its stance changes as far as it may; one that is
    /// not a made kinematic capsule stays Airborne and moves as its body
    /// would.
    void moveCharacter(const Row& row, Mapped& entry, float seconds) {
        Character3D& controlled = *row.character;
        const bool kWasGrounded = controlled.ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
        controlled.ground = static_cast<std::uint8_t>(physics::Ground::Airborne);
        controlled.groundNormalX = 0;
        controlled.groundNormalY = 0;
        controlled.groundNormalZ = 0;
        entry.riding = {};
        const Body3D& body = entry.made;
        if (entry.refused || body.motion != static_cast<std::uint8_t>(physics::Motion::Kinematic) ||
            body.shape != static_cast<std::uint8_t>(Shape::Capsule) || body.sensor ||
            !finite(controlled.groundNormal) || !finite(controlled.snap) || !finite(controlled.stepHeight) ||
            !finite(controlled.mass) || !finite(controlled.pushRatio) || !finite(controlled.stance) || !(seconds > 0)) {
            return;
        }
        CharacterShape shape{.radius = body.width, .halfHeight = entry.halfHeight, .filter = characterFilter(body)};
        m3Pos3 from = m3Body_GetPosition(physics, entry.body);

        // The stance it wants, its feet where they are: smaller at once,
        // taller once there is room.
        const float kWanted =
            controlled.stance > 0 && controlled.stance < body.height ? controlled.stance : body.height;
        if (kWanted != entry.halfHeight) {
            CharacterShape resized = shape;
            resized.halfHeight = kWanted;
            const m3Pos3 kThere{
                from.x, from.y + static_cast<double>(kWanted) - static_cast<double>(entry.halfHeight), from.z};
            if (kWanted < entry.halfHeight || characterFits(physics, resized, kThere)) {
                const m3Capsule kCapsule{.point1 = {0, -kWanted, 0}, .point2 = {0, kWanted, 0}, .radius = body.width};
                // A capsule of the body's own radius and a height under
                // its own, which Maul3D took when the body was made.
                static_cast<void>(m3Shape_SetCapsule(physics, entry.shape, &kCapsule));
                if (entry.trigger.index1 != 0) {
                    static_cast<void>(m3Shape_SetCapsule(physics, entry.trigger, &kCapsule));
                }
                m3Body_SetTransform(physics, entry.body, kThere, m3Body_GetRotation(physics, entry.body));
                entry.halfHeight = kWanted;
                shape = resized;
                from = kThere;
            } else {
                ++statistics.stancesWaiting;
            }
        }
        controlled.stanceHeight = entry.halfHeight;

        const m3Vec3 kWish = m3Body_GetLinearVelocity(physics, entry.body);
        const CharacterMove kMove =
            physics3d::moveCharacter(physics,
                                     shape,
                                     from,
                                     m3Vec3{kWish.x * seconds, kWish.y * seconds, kWish.z * seconds},
                                     controlled,
                                     kWasGrounded,
                                     seconds);
        // A step's climb is made at once, so no rise is left in the velocity
        // gameplay reads back.
        if (kMove.lift != 0) {
            m3Body_SetTransform(physics,
                                entry.body,
                                m3Pos3{from.x, from.y + static_cast<double>(kMove.lift), from.z},
                                m3Body_GetRotation(physics, entry.body));
        }
        m3Body_SetLinearVelocity(physics,
                                 entry.body,
                                 m3Vec3{kMove.translation.x / seconds,
                                        (kMove.translation.y - kMove.lift) / seconds,
                                        kMove.translation.z / seconds});
        m3Body_SetAngularVelocity(physics, entry.body, m3Vec3{0, 0, 0});
        for (std::int32_t index = 0; index < kMove.pushCount; ++index) {
            const CharacterPush& push = kMove.pushes[static_cast<std::size_t>(index)];
            m3Body_ApplyLinearImpulseAtPoint(physics, push.body, push.impulse, push.point);
            ++statistics.characterPushes;
        }
        statistics.stepsClimbed += kMove.climbed ? 1 : 0;
        controlled.ground = static_cast<std::uint8_t>(kMove.ground);
        controlled.groundNormalX = kMove.normal.x;
        controlled.groundNormalY = kMove.normal.y;
        controlled.groundNormalZ = kMove.normal.z;
        if (kMove.ground == physics::Ground::Grounded) {
            const m3BodyId kUnder = m3Shape_GetBody(physics, kMove.groundShape);
            if (m3Body_GetType(physics, kUnder) != m3_staticBody) {
                entry.riding = kUnder;
                entry.ridden = m3Pos3{from.x + static_cast<double>(kMove.translation.x),
                                      from.y + static_cast<double>(kMove.translation.y),
                                      from.z + static_cast<double>(kMove.translation.z)};
                entry.ridingAt = m3Body_GetLocalPoint(physics, kUnder, entry.ridden);
            }
        }
        ++statistics.characterMoves;
    }

    /// 4b. Characters carried with what they stood on as the step moved
    /// it, in entity order, each swept as its own move is.
    void carryCharacters() {
        for (const Row& row : rows) {
            if (row.character == nullptr) {
                continue;
            }
            Mapped& entry = mapped.find(row.entity)->second;
            if (entry.refused || entry.riding.index1 == 0 || !m3Body_IsValid(physics, entry.riding)) {
                continue;
            }
            const m3Pos3 kNow = m3Body_GetWorldPoint(physics, entry.riding, entry.ridingAt);
            const m3Vec3 kBy{static_cast<float>(kNow.x - entry.ridden.x),
                             static_cast<float>(kNow.y - entry.ridden.y),
                             static_cast<float>(kNow.z - entry.ridden.z)};
            if (kBy.x == 0 && kBy.y == 0 && kBy.z == 0) {
                continue;
            }
            const CharacterShape kShape{
                .radius = entry.made.width, .halfHeight = entry.halfHeight, .filter = characterFilter(entry.made)};
            const m3Pos3 kAt = m3Body_GetPosition(physics, entry.body);
            const m3Vec3 kSwept = sweepCharacter(physics, kShape, kAt, kBy, entry.riding);
            m3Body_SetTransform(physics,
                                entry.body,
                                m3Pos3{kAt.x + static_cast<double>(kSwept.x),
                                       kAt.y + static_cast<double>(kSwept.y),
                                       kAt.z + static_cast<double>(kSwept.z)},
                                m3Body_GetRotation(physics, entry.body));
            ++statistics.charactersCarried;
        }
    }

    void remove(world::EntityHandle entity, Mapped& entry) {
        if (!entry.refused) {
            if (entry.made.motion == static_cast<std::uint8_t>(physics::Motion::Static)) {
                ++staticRevision;
            }
            owners.erase(entry.shape.index1);
            owners.erase(entry.trigger.index1);
            for (const m3ShapeId kPiece : entry.pieces) {
                owners.erase(kPiece.index1);
            }
            // Every made body is live until here: only this destroys one.
            static_cast<void>(m3DestroyBody(physics, entry.body));
            ++statistics.bodiesRemoved;
        }
        // Gone with its shapes: the library tells no end that names them, so the
        // next report does.
        std::erase_if(overlapping, [&](const auto& pair) {
            const auto& [kOne, kOther] = pair.first;
            if (kOne != entity && kOther != entity) {
                return false;
            }
            departed.push_back(pair.first);
            return true;
        });
    }

    /// The body an entity has now, or the null body.
    [[nodiscard]] m3BodyId bodyOf(world::EntityHandle entity) const {
        const auto kFound = entity.isNull() ? mapped.end() : mapped.find(entity);
        return kFound == mapped.end() || kFound->second.refused ? m3BodyId{} : kFound->second.body;
    }

    /// 3. Joints follow their entities: what is gone first, then what is
    /// new, changed, or between a body made again.
    void followJoints(world::World& world) {
        jointRows.clear();
        jointQuery->forEach(world, [this](world::EntityHandle entity, Joint3D& joint) {
            jointRows.emplace_back(entity, &joint);
        });
        std::ranges::sort(jointRows, {}, &std::pair<world::EntityHandle, Joint3D*>::first);
        for (auto entry = joints.begin(); entry != joints.end();) {
            if (std::ranges::binary_search(
                    jointRows, entry->first, {}, &std::pair<world::EntityHandle, Joint3D*>::first)) {
                ++entry;
                continue;
            }
            if (m3Joint_IsValid(physics, entry->second.joint)) {
                static_cast<void>(m3DestroyJoint(physics, entry->second.joint));
            }
            ++statistics.jointsRemoved;
            entry = joints.erase(entry);
        }
        // Those refused are tried again in every step that has room: a joint may
        // have gone, or its bodies stand as it needs them. In the order of the
        // entities, among the new ones, until one finds no room.
        bool room = static_cast<std::size_t>(m3World_GetJoints(physics, nullptr, 0)) < settings.jointCapacity;
        for (const auto& [kEntity, kJoint] : jointRows) {
            const auto [kEntry, kNew] = joints.try_emplace(kEntity);
            MappedJoint& entry = kEntry->second;
            const m3BodyId kA = bodyOf(kJoint->a);
            const m3BodyId kB = bodyOf(kJoint->b);
            // A joint whose body was made again went with the body.
            const bool kAsItWas = !kNew && same(entry.made, *kJoint) && sameBody(entry.a, kA) && sameBody(entry.b, kB);
            if (kAsItWas && (entry.refused ? !room || kJoint->broken : m3Joint_IsValid(physics, entry.joint))) {
                continue;
            }
            const bool kTriedBefore = kAsItWas && entry.refused;
            if (!entry.refused && m3Joint_IsValid(physics, entry.joint)) {
                static_cast<void>(m3DestroyJoint(physics, entry.joint));
            }
            entry = MappedJoint{.joint = {}, .made = *kJoint, .a = kA, .b = kB, .refused = true};
            // Broken, it waits for gameplay to mend it.
            if (kJoint->broken) {
                continue;
            }
            if (kA.index1 != 0 && kB.index1 != 0) {
                const auto kMade = makeJoint(physics, *kJoint, kA, kB);
                entry.joint = kMade.value_or(m3JointId{});
                entry.refused = !kMade.has_value();
                room = room && (kMade.has_value() || !kMade.error().noRoom);
                if (entry.refused && !kTriedBefore) {
                    jointRefusals.add(kEntity, kJoint->kind, kMade.error());
                }
            }
            if (!entry.refused && (kJoint->breakForce > 0 || kJoint->breakTorque > 0)) {
                m3Joint_SetBreakLimits(physics, entry.joint, kJoint->breakForce, kJoint->breakTorque);
            }
            statistics.jointsMade += entry.refused ? 0 : 1;
            statistics.jointsRefused += entry.refused && !kTriedBefore ? 1 : 0;
        }
    }

    /// The joints the step broke: each written `broken`, and kept unmade.
    void breakJoints() {
        const m3JointEvents kEvents = m3World_GetJointEvents(physics);
        for (std::int32_t index = 0; index < kEvents.breakCount; ++index) {
            const m3JointId kBroken = kEvents.breakEvents[index].jointId;
            for (auto& [kEntity, entry] : joints) {
                if (entry.refused || entry.joint.index1 != kBroken.index1 ||
                    entry.joint.generation != kBroken.generation) {
                    continue;
                }
                const auto kRow =
                    std::ranges::lower_bound(jointRows, kEntity, {}, &std::pair<world::EntityHandle, Joint3D*>::first);
                kRow->second->broken = true;
                entry.made.broken = true;
                entry.joint = {};
                entry.refused = true;
                ++statistics.jointsBroken;
                break;
            }
        }
    }

    /// A tick's length.
    static float secondsOf(world::TickRate rate) noexcept {
        return static_cast<float>(static_cast<double>(rate.seconds) / static_cast<double>(rate.ticks));
    }

    result::Status step(world::World& world, world::TickRate rate, world::TickIndex tick) {
        // What Maul3D steps. At another rate it would stand still and say nothing.
        if (!(secondsOf(rate) >= M3_MIN_STEP && secondsOf(rate) <= M3_STEP_LIMIT)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics3DError::InvalidSettings,
                          "physics step: a tick of 0.1 milliseconds to 10 seconds");
        }
        follow(world, true);
        followJoints(world);
        drives->apply(world, physics, mapped, settings.air.get(), secondsOf(rate), statistics);
        stepFollowed(world, rate, tick);
        return {};
    }

    /// The bodies made to follow their entities while the World is edited
    /// and nothing steps (kMirrorSystem): where the step ran this
    /// tick, nothing more.
    void mirror(world::World& world, world::TickIndex tick) {
        if (stepped && lastTick == tick.value) {
            return;
        }
        follow(world, false);
    }

    /// 1-3. The bodies follow their entities; `simulated`, with what
    /// gameplay asked of them since the last step, impulses and targets.
    void follow(world::World& world, bool simulated) {
        rows.clear();
        bodies->forEach(world,
                        [this](world::EntityHandle entity,
                               const Body3D& body,
                               world::Cell<Pose3D> pose,
                               world::Cell<Velocity3D> velocity) {
                            rows.push_back(Row{.entity = entity, .body = &body, .pose = pose, .velocity = velocity});
                        });
        for (Row& row : rows) {
            row.character = static_cast<Character3D*>(world.writeErased(row.entity, *character));
            row.mesh = static_cast<const Mesh3D*>(world.getErased(row.entity, *meshShape));
        }
        std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
            return left.entity < right.entity;
        });

        // 1. Bodies follow their entities, in entity order: first what is
        // gone, then what is new or remade.
        auto next = rows.begin();
        for (auto entry = mapped.begin(); entry != mapped.end();) {
            next = std::lower_bound(next, rows.end(), entry->first, [](const Row& row, world::EntityHandle key) {
                return row.entity < key;
            });
            if (next != rows.end() && next->entity == entry->first) {
                ++entry;
                continue;
            }
            remove(entry->first, entry->second);
            entry = mapped.erase(entry);
            ++reachVersion;
        }
        for (const Row& row : rows) {
            const auto [kEntry, kNew] = mapped.try_emplace(row.entity);
            Mapped& entry = kEntry->second;
            // A character's stance written from outside the step (a state
            // put back) makes it again at that stance.
            if (kNew || !same(entry.made, *row.body) || entry.character != (row.character != nullptr) ||
                entry.mesh != meshOf(row) ||
                (!entry.refused && entry.character && halfHeightOf(row) != entry.halfHeight)) {
                if (!kNew) {
                    remove(row.entity, entry);
                }
                if (!make(row, entry)) {
                    continue;
                }
            } else if (entry.refused) {
                // Refused until its Body3D changes, or its pose or velocity
                // does and so might now be makeable.
                if (same(entry.pose, *row.pose) && same(entry.velocity, *row.velocity)) {
                    continue;
                }
                if (!make(row, entry)) {
                    continue;
                }
            } else {
                // 2. What gameplay wrote since the last step.
                if (!same(entry.pose, *row.pose)) {
                    // The same body elsewhere: where it was before still
                    // counts for who saw it there.
                    const std::optional<std::uint64_t> kSince = entry.kept.since;
                    remove(row.entity, entry);
                    ++statistics.teleports;
                    if (!make(row, entry)) {
                        continue;
                    }
                    entry.kept.since = kSince;
                }
                if (!same(entry.velocity, *row.velocity)) {
                    const Velocity3D& velocity = *row.velocity;
                    if (finite(velocity.x) && finite(velocity.y) && finite(velocity.z) && finite(velocity.angularX) &&
                        finite(velocity.angularY) && finite(velocity.angularZ)) {
                        m3Body_SetLinearVelocity(physics, entry.body, m3Vec3{velocity.x, velocity.y, velocity.z});
                        m3Body_SetAngularVelocity(
                            physics, entry.body, m3Vec3{velocity.angularX, velocity.angularY, velocity.angularZ});
                        ++statistics.velocitiesSet;
                    }
                }
            }
            if (simulated && impulse) {
                // Read first: one at nought is left at rest.
                const auto* const kImpulse = static_cast<const Impulse3D*>(world.getErased(row.entity, *impulse));
                if (kImpulse != nullptr && !same(*kImpulse, Impulse3D{})) {
                    if (finite(kImpulse->x) && finite(kImpulse->y) && finite(kImpulse->z) &&
                        finite(kImpulse->angularX) && finite(kImpulse->angularY) && finite(kImpulse->angularZ)) {
                        m3Body_ApplyLinearImpulse(physics, entry.body, m3Vec3{kImpulse->x, kImpulse->y, kImpulse->z});
                        m3Body_ApplyAngularImpulse(
                            physics, entry.body, m3Vec3{kImpulse->angularX, kImpulse->angularY, kImpulse->angularZ});
                        ++statistics.impulses;
                    }
                    *static_cast<Impulse3D*>(world.writeErased(row.entity, *impulse)) = Impulse3D{};
                }
            }
            if (simulated && target) {
                const auto* const kTarget = static_cast<const Target3D*>(world.getErased(row.entity, *target));
                if (kTarget != nullptr && kTarget->set) {
                    const Pose3D kGoal{.x = kTarget->x,
                                       .y = kTarget->y,
                                       .z = kTarget->z,
                                       .qx = kTarget->qx,
                                       .qy = kTarget->qy,
                                       .qz = kTarget->qz,
                                       .qw = kTarget->qw};
                    if (entry.made.motion == static_cast<std::uint8_t>(physics::Motion::Kinematic) &&
                        std::isfinite(kGoal.x) && std::isfinite(kGoal.y) && std::isfinite(kGoal.z) &&
                        finite(kGoal.qx) && finite(kGoal.qy) && finite(kGoal.qz) && finite(kGoal.qw)) {
                        // A target too far to reach in one step is refused:
                        // only those carried out are counted.
                        if (m3Body_SetTargetTransform(
                                physics, entry.body, m3Pos3{kGoal.x, kGoal.y, kGoal.z}, rotationOf(kGoal)) ==
                            m3_success) {
                            ++statistics.targets;
                        }
                    }
                    static_cast<Target3D*>(world.writeErased(row.entity, *target))->set = false;
                }
            }
        }
    }

    void stepFollowed(world::World& world, world::TickRate rate, world::TickIndex tick) {
        // 4. Characters find their moves, in entity order and each against
        // the world as the last step left it; then one step of the tick's
        // length.
        const float kSeconds = secondsOf(rate);
        for (const Row& row : rows) {
            if (row.character != nullptr) {
                moveCharacter(row, mapped.find(row.entity)->second, kSeconds);
            }
        }
        // The tick's length and the substeps were checked.
        if (workers->any()) {
            workers->begin(static_cast<std::size_t>(m3World_GetCounters(physics).awakeCount));
        }
        static_cast<void>(m3World_Step(physics, kSeconds, static_cast<std::int32_t>(settings.substeps)));
        ++statistics.steps;
        carryCharacters();

        report(world);
        breakJoints();

        // 5. Every body's pose and velocity back into the World, where the
        // step changed them: one at rest is not handed out to be written.
        for (const Row& row : rows) {
            Mapped& entry = mapped.find(row.entity)->second;
            if (entry.refused) {
                continue;
            }
            const m3Transform kTransform = m3Body_GetTransform(physics, entry.body);
            const m3Vec3 kLinear = m3Body_GetLinearVelocity(physics, entry.body);
            const m3Vec3 kAngular = m3Body_GetAngularVelocity(physics, entry.body);
            const Pose3D kStands{.x = kTransform.p.x,
                                 .y = kTransform.p.y,
                                 .z = kTransform.p.z,
                                 .qx = kTransform.q.x,
                                 .qy = kTransform.q.y,
                                 .qz = kTransform.q.z,
                                 .qw = kTransform.q.w};
            if (!entry.upright) {
                entry.pose = kStands;
            }
            entry.velocity = Velocity3D{.x = kLinear.x,
                                        .y = kLinear.y,
                                        .z = kLinear.z,
                                        .angularX = kAngular.x,
                                        .angularY = kAngular.y,
                                        .angularZ = kAngular.z};
            row.pose.set(entry.pose);
            row.velocity.set(entry.velocity);
            if (settings.historyTicks != 0) {
                const auto* const kJumps =
                    jumps ? static_cast<const world::Jumps*>(std::as_const(world).getErased(row.entity, *jumps))
                          : nullptr;
                entry.kept.tell(tick.value, kStands, kJumps != nullptr ? kJumps->count : 0, settings.historyTicks);
            }
        }

        // 6. Attached entities follow their parents where they now are.
        attachments.follow(world, statistics.attachmentsRefused);
        lastTick = tick.value;
        stepped = true;
    }

    /// The game's material of the triangle or cell a cast met, by its place in
    /// `shape` of a mesh body; nought for any other body.
    [[nodiscard]] std::uint64_t
    materialOf(world::EntityHandle entity, m3ShapeId shape, std::int32_t element) const noexcept {
        const auto kEntry = element >= 0 ? mapped.find(entity) : mapped.end();
        if (kEntry == mapped.end() || kEntry->second.made.shape != static_cast<std::uint8_t>(Shape::Mesh)) {
            return 0;
        }
        const auto kMesh = meshes.find(kEntry->second.mesh);
        if (kMesh == meshes.end()) {
            return 0;
        }
        if (sameShape(shape, kEntry->second.shape)) {
            return kMesh->second->materialOf(0, element);
        }
        const auto kPiece = std::ranges::find_if(kEntry->second.pieces, [&shape](m3ShapeId piece) {
            return sameShape(shape, piece);
        });
        return kMesh->second->materialOf(static_cast<std::size_t>(kPiece - kEntry->second.pieces.begin()) + 1, element);
    }

    /// Every hit `ask` finds, one a shape, the nearest first; good until the next.
    template <typename Ask> [[nodiscard]] std::span<const m3CastHit> everyHit(Ask ask) const {
        rayHits.resize(std::max<std::size_t>(rayHits.size(), 16));
        std::int32_t total = ask(std::span{rayHits});
        if (static_cast<std::size_t>(total) > rayHits.size()) {
            rayHits.resize(static_cast<std::size_t>(total));
            total = ask(std::span{rayHits});
        }
        told = static_cast<std::size_t>(total);
        return std::span{rayHits}.first(std::min(told, rayHits.size()));
    }
    [[nodiscard]] std::span<const m3CastHit> everyHit(m3Pos3 from, m3Vec3 toward, m3QueryFilter filter) const {
        return everyHit([&](std::span<m3CastHit> into) {
            return m3World_CastRayAll(
                physics, from, toward, filter, into.data(), static_cast<std::int32_t>(into.size()));
        });
    }

    /// The bodies of `hits`, which come the nearest first, but for `without`: into
    /// `met`, each with its first hit's place and in their order. One of several
    /// shapes, or with a sensor twin, is met at the first.
    void bodiesMet(std::span<const m3CastHit> hits, world::EntityHandle without) const {
        met.clear();
        for (std::size_t at = 0; at < hits.size(); ++at) {
            const world::EntityHandle kOwner = ownerOf(hits[at].shapeId);
            if (!kOwner.isNull() && kOwner != without) {
                met.emplace_back(kOwner, static_cast<std::uint32_t>(at));
            }
        }
        std::ranges::sort(met);
        met.erase(std::ranges::unique(met, {}, &std::pair<world::EntityHandle, std::uint32_t>::first).begin(),
                  met.end());
        std::ranges::sort(met, {}, &std::pair<world::EntityHandle, std::uint32_t>::second);
    }

    /// What `ask` finds of the class `among`, with the bodies in `met`.
    template <typename Ask>
    [[nodiscard]] std::span<const m3CastHit>
    everyBody(std::uint64_t among, world::EntityHandle without, Ask ask) const {
        told = 0;
        met.clear();
        const auto kFilter = amongFilter(among);
        if (!kFilter.has_value()) {
            return {};
        }
        const std::span<const m3CastHit> kHits = everyHit([&](std::span<m3CastHit> into) {
            return ask(*kFilter, into);
        });
        bodiesMet(kHits, without);
        return kHits;
    }

    /// `met` of `hits`, as a script reads them, into `into`.
    void tellMet(std::span<const m3CastHit> hits, std::vector<RayHit3D>& into) const {
        into.clear();
        for (const auto& [kEntity, kAt] : met) {
            into.push_back(hitOf(castResult(true, hits[kAt])));
        }
    }

    /// A cast's closest hit as the answer a script reads.
    [[nodiscard]] RayHit3D hitOf(const CastResult& result) const {
        if (!result.hit) {
            return RayHit3D{};
        }
        const world::EntityHandle kOwner = ownerOf(result.shapeId);
        return RayHit3D{.hit = true,
                        .inside = result.normal.x == 0 && result.normal.y == 0 && result.normal.z == 0,
                        .entity = kOwner,
                        .x = result.point.x,
                        .y = result.point.y,
                        .z = result.point.z,
                        .normalX = result.normal.x,
                        .normalY = result.normal.y,
                        .normalZ = result.normal.z,
                        .fraction = result.fraction,
                        .material = materialOf(kOwner, result.shapeId, result.element)};
    }

    /// The query filter that sees the shapes of the class `among`, or all.
    [[nodiscard]] std::optional<m3QueryFilter> amongFilter(std::uint64_t among) const noexcept {
        m3QueryFilter filter{~std::uint64_t{0}, ~std::uint64_t{0}};
        if (among == physics::kEveryClass) {
            return filter;
        }
        const auto kClass = filters.classIndex(among);
        if (!kClass.has_value()) {
            return std::nullopt;
        }
        filter.maskBits = physics::CollisionFilters::solidBit(*kClass) | physics::CollisionFilters::sensorBit(*kClass);
        return filter;
    }
};

namespace {

class Step final : public world::System {
public:
    explicit Step(Physics3D::State& state) noexcept : state_(&state) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        auto stepped = state_->step(context.world, context.rate, context.tick);
        state_->tell(context.emitter);
        return stepped;
    }

private:
    Physics3D::State* state_;
};

class Mirror final : public world::System {
public:
    explicit Mirror(Physics3D::State& state) noexcept : state_(&state) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        state_->mirror(context.world, context.tick);
        state_->tell(context.emitter);
        return {};
    }

private:
    Physics3D::State* state_;
};

} // namespace

Physics3D::Physics3D(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Physics3D::~Physics3D() = default;

result::Result<std::unique_ptr<Physics3D>> Physics3D::create(const Physics3DSettings& settings,
                                                             const execution::Helpers& helpers) {
    constexpr std::uint32_t kMost = 1U << 20U;
    if (settings.historyTicks > 1024) {
        return refuse(result::ErrorClass::InvalidArgument,
                      Physics3DError::InvalidSettings,
                      "physics settings: at most 1024 ticks of history");
    }
    if (physics::compensationHistoryBytes(settings.bodyCapacity, settings.historyTicks, sizeof(Pose3D)) >
        physics::kMaximumCompensationHistoryBytes) {
        return refuse(result::ErrorClass::InvalidArgument,
                      Physics3DError::InvalidSettings,
                      "physics settings: the history of every body's pose is past 64 MiB; keep fewer ticks or bodies");
    }
    if (!std::isfinite(settings.gravityX) || !std::isfinite(settings.gravityY) || !std::isfinite(settings.gravityZ) ||
        settings.substeps == 0 || settings.substeps > 64 || settings.bodyCapacity == 0 ||
        settings.bodyCapacity > kMost || settings.shapeCapacity == 0 || settings.shapeCapacity > kMost ||
        settings.jointCapacity == 0 || settings.jointCapacity > kMost || settings.trunkCapacity > kMost ||
        settings.meshCapacity == 0 || settings.meshCapacity > kMost) {
        return refuse(result::ErrorClass::InvalidArgument,
                      Physics3DError::InvalidSettings,
                      "physics settings: finite gravity, 1 to 64 substeps, and capacities of 1 to 2^20");
    }
    if (!m3IsCpuBackendSupported()) {
        return refuse(result::ErrorClass::Unsupported,
                      Physics3DError::Unsupported,
                      "this processor cannot run the physics build's kernels");
    }
    auto state = std::make_unique<State>();
    state->settings = settings;
    RAWFRAME_TRY_ASSIGN(state->filters, physics::CollisionFilters::make(settings.collision));
    // Each checked and made ready by itself; what is not sound is left none.
    std::vector<std::shared_ptr<const PreparedMesh>> prepared(settings.meshes.size());
    RAWFRAME_TRY(execution::share(helpers, prepared.size(), [&](std::size_t at) -> result::Status {
        const BodyMesh& kEach = settings.meshes[at];
        prepared[at] = kEach.solid != nullptr ? kEach.solid : solidOf(kEach);
        return {};
    }));
    for (std::size_t at = 0; at < prepared.size(); ++at) {
        const std::uint64_t kId = settings.meshes[at].id;
        // Nought is a Mesh3D's name for none.
        if (kId == 0 || prepared[at] == nullptr || state->meshes.contains(kId)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics3DError::InvalidSettings,
                          "physics settings: every mesh valid, each identity once and not nought");
        }
        const PreparedMesh& kMade = *state->meshes.emplace(kId, std::move(prepared[at])).first->second;
        if (std::ranges::any_of(kMade.fields, [](const PreparedMesh::Field& field) {
                return field.at.x > M3_LOCAL_LIMIT || field.at.z > M3_LOCAL_LIMIT;
            })) {
            return refuse(
                result::ErrorClass::InvalidArgument,
                Physics3DError::InvalidSettings,
                "physics settings: a ground past 254 cells a side needs a height field that starts past 10 km");
        }
    }
    std::size_t trunks = 0;
    for (const BodyStand& kStand : settings.stands) {
        if (kStand.id == 0 || kStand.trunks == nullptr || state->meshes.contains(kStand.id)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics3DError::InvalidSettings,
                          "physics settings: every stand's identity once, no mesh's, and not nought");
        }
        trunks += kStand.trunks->size();
        if (trunks > settings.trunkCapacity) {
            return refuse(result::ErrorClass::ResourceExhausted,
                          Physics3DError::Capacity,
                          "the stands have more solid plants than a World holds: " +
                              std::to_string(settings.trunkCapacity));
        }
        std::optional<PreparedMesh> made = prepare(std::span<const Trunk>{*kStand.trunks});
        if (!made.has_value()) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics3DError::InvalidSettings,
                          "physics settings: a solid plant has a size, and stands within 10 km of its stand's entity");
        }
        state->meshes.emplace(kStand.id, std::make_shared<const PreparedMesh>(*std::move(made)));
    }
    m3WorldDef definition = m3DefaultWorldDef();
    definition.gravity = m3Vec3{settings.gravityX, settings.gravityY, settings.gravityZ};
    definition.bodyCapacity = static_cast<std::int32_t>(settings.bodyCapacity);
    definition.shapeCapacity = static_cast<std::int32_t>(settings.shapeCapacity + trunks);
    // As many as without the trunks, which never pair with one another.
    definition.pairCapacity = static_cast<std::int32_t>(settings.shapeCapacity * 8);
    definition.jointCapacity = static_cast<std::int32_t>(settings.jointCapacity);
    definition.meshCapacity = static_cast<std::int32_t>(settings.meshCapacity);
    definition.enableSleep = settings.sleeping;
    // Every hit is told, however slow: Contact3D says how hard.
    definition.hitEventThreshold = 0;
    state->workers = std::make_unique<execution::StepWorkers>(helpers, kLeastAwake);
    if (state->workers->any()) {
        definition.enqueueTask = &execution::StepWorkers::enqueue;
        definition.finishTask = &execution::StepWorkers::finish;
        definition.userTaskContext = state->workers.get();
    }
    state->madeAs = definition;
    if (const m3Result kMade = m3CreateWorld(&definition, &state->physics); kMade == m3_errorCapacity) {
        // Maul3D answers the same for capacities whose snapshot could pass
        // 2 GiB, well inside the 2^20 each the settings allow on their own,
        // and for an allocator that refused the world; both are named.
        return refuse(result::ErrorClass::ResourceExhausted,
                      Physics3DError::Capacity,
                      "no physics world of these capacities: past what one world can hold, or no memory for it");
    } else if (kMade != m3_success) {
        return refuse(result::ErrorClass::ResourceExhausted,
                      Physics3DError::Capacity,
                      "no room for another physics world in this process");
    }
    return std::make_unique<Physics3D>(std::move(state));
}

result::Status Physics3D::declareSystems(const schema::SchemaRegistry& registry,
                                         std::vector<world::SystemDeclaration>& systems) noexcept {
    State& state = *state_;
    for (const schema::ComponentLayout& layout : componentLayouts()) {
        const auto kId = registry.find(layout.id);
        if (!kId.has_value() || registry.descriptor(*kId).size != layout.size || !registry.descriptor(*kId).plainData) {
            return refuse(result::ErrorClass::InvalidArgument,
                          Physics3DError::InvalidSettings,
                          "the World does not hold the engine's physics components");
        }
    }
    RAWFRAME_TRY_ASSIGN(
        state.bodies,
        (world::Query<world::Read<Body3D>, world::Change<Pose3D>, world::Change<Velocity3D>>::resolve(registry)));
    RAWFRAME_TRY_ASSIGN(state.impulse, registry.find(Impulse3D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.target, registry.find(Target3D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.contact, registry.find(Contact3D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.character, registry.find(Character3D::kComponentTypeId));
    // Only a game that says its jumps has the component.
    if (const auto kJumps = registry.find(world::Jumps::kComponentTypeId); kJumps.has_value()) {
        state.jumps = *kJumps;
    }
    RAWFRAME_TRY_ASSIGN(state.meshShape, registry.find(Mesh3D::kComponentTypeId));
    RAWFRAME_TRY_ASSIGN(state.jointQuery, (world::Query<world::Write<Joint3D>>::resolve(registry)));
    state.reads = state.bodies->reads();
    state.reads.push_back(*state.meshShape);
    RAWFRAME_TRY(state.attachments.resolve(registry, state.settings.historyTicks));
    const std::vector<schema::ComponentRuntimeId> kAttachReads = state.attachments.reads();
    state.reads.insert(state.reads.end(), kAttachReads.begin(), kAttachReads.end());
    RAWFRAME_TRY_ASSIGN(state.drives, Drives::resolve(registry));
    const std::vector<schema::ComponentRuntimeId> kDriveReads = state.drives->reads();
    state.reads.insert(state.reads.end(), kDriveReads.begin(), kDriveReads.end());
    if (state.jumps) {
        state.reads.push_back(*state.jumps);
    }
    state.writes = state.bodies->writes();
    state.writes.push_back(*state.impulse);
    state.writes.push_back(*state.target);
    state.writes.push_back(*state.contact);
    state.writes.push_back(*state.character);
    const std::vector<schema::ComponentRuntimeId> kJointWrites = state.jointQuery->writes();
    state.writes.insert(state.writes.end(), kJointWrites.begin(), kJointWrites.end());
    state.system = std::make_unique<Step>(state);
    systems.push_back(world::SystemDeclaration{.identity = kStepSystem,
                                               .phase = world::Phase::Simulation,
                                               .reads = state.reads,
                                               .writes = state.writes,
                                               .system = state.system.get()});
    state.mirrorSystem = std::make_unique<Mirror>(state);
    systems.push_back(world::SystemDeclaration{.identity = kMirrorSystem,
                                               .phase = world::Phase::PostSimulation,
                                               .reads = state.reads,
                                               .writes = state.writes,
                                               .editing = true,
                                               .system = state.mirrorSystem.get()});
    state.attachments.declareSystems(kAttachedBeginSystem, kAttachedSettleSystem, systems);
    return {};
}

RayHit3D Physics3D::castRay(double originX,
                            double originY,
                            double originZ,
                            float towardX,
                            float towardY,
                            float towardZ,
                            std::uint64_t among) const noexcept {
    const auto kFilter = state_->amongFilter(among);
    if (!kFilter.has_value()) {
        return RayHit3D{};
    }
    // A ray never starts inside what it meets: Maul3D rays pass out of it.
    RayHit3D hit = state_->hitOf(
        closestRay(state_->physics, m3Pos3{originX, originY, originZ}, m3Vec3{towardX, towardY, towardZ}, *kFilter));
    hit.inside = false;
    return hit;
}

RayHit3D Physics3D::castSphere(double originX,
                               double originY,
                               double originZ,
                               float radius,
                               float towardX,
                               float towardY,
                               float towardZ,
                               std::uint64_t among) const noexcept {
    return castShape({.width = radius}, {.x = originX, .y = originY, .z = originZ}, {towardX, towardY, towardZ}, among);
}

namespace {

/// Every hit of a shape swept, with the bodies in the state's `met`.
std::span<const m3CastHit> sweptBy(const Physics3D::State& state,
                                   const Probe3D& probe,
                                   const Pose3D& from,
                                   const std::array<float, 3>& toward,
                                   std::uint64_t among) {
    return state.everyBody(among, probe.without, [&](m3QueryFilter filter, std::span<m3CastHit> room) {
        return castAll({.world = state.physics, .probe = probe, .at = from, .filter = filter},
                       m3Vec3{toward[0], toward[1], toward[2]},
                       room);
    });
}

} // namespace

RayHit3D Physics3D::castShape(const Probe3D& probe,
                              const Pose3D& from,
                              const std::array<float, 3>& toward,
                              std::uint64_t among) const noexcept {
    // The physics leaves out by class, not by body.
    if (!probe.without.isNull()) {
        const std::span<const m3CastHit> kHits = sweptBy(*state_, probe, from, toward, among);
        return state_->met.empty() ? RayHit3D{} : state_->hitOf(castResult(true, kHits[state_->met.front().second]));
    }
    state_->told = 0;
    const auto kFilter = state_->amongFilter(among);
    if (!kFilter.has_value()) {
        return RayHit3D{};
    }
    m3CastHit at{};
    const bool kHit = castClosest({.world = state_->physics, .probe = probe, .at = from, .filter = *kFilter},
                                  m3Vec3{toward[0], toward[1], toward[2]},
                                  at);
    return state_->hitOf(castResult(kHit, at));
}

void Physics3D::castShapeEach(const Probe3D& probe,
                              const Pose3D& from,
                              const std::array<float, 3>& toward,
                              std::uint64_t among,
                              std::vector<RayHit3D>& into) const {
    const std::span<const m3CastHit> kHits = sweptBy(*state_, probe, from, toward, among);
    state_->tellMet(kHits, into);
}

void Physics3D::castRayEach(double originX,
                            double originY,
                            double originZ,
                            float towardX,
                            float towardY,
                            float towardZ,
                            std::uint64_t among,
                            std::vector<RayHit3D>& into) const {
    const std::span<const m3CastHit> kHits =
        state_->everyBody(among, {}, [&](m3QueryFilter filter, std::span<m3CastHit> room) {
            return m3World_CastRayAll(state_->physics,
                                      m3Pos3{originX, originY, originZ},
                                      m3Vec3{towardX, towardY, towardZ},
                                      filter,
                                      room.data(),
                                      static_cast<std::int32_t>(room.size()));
        });
    state_->tellMet(kHits, into);
}

float Physics3D::clearOf(const std::array<double, 3>& from,
                         float radius,
                         const std::array<float, 3>& toward,
                         std::uint64_t as) const noexcept {
    const auto kClass = state_->filters.classIndex(as);
    if (!kClass.has_value() || !(radius > 0) || !std::isfinite(radius)) {
        return 1;
    }
    // The solids its class collides with, and for a class of the game's own
    // what is only asked too: of static shapes no other sensor meets the query.
    const std::uint64_t kSolids = state_->filters.filter(*kClass).solidMask & physics::kSolids;
    const m3QueryFilter kFilter{physics::kStill, kSolids | (as != 0 ? kSolids << physics::kSensorBits : 0)};
    m3CastHit at{};
    const bool kHit = m3World_CastSphereClosest(state_->physics,
                                                m3Pos3{from[0], from[1], from[2]},
                                                radius,
                                                m3Vec3{toward[0], toward[1], toward[2]},
                                                kFilter,
                                                &at);
    return kHit ? at.fraction : 1;
}

void Physics3D::overlapSphere(
    double x, double y, double z, float radius, std::uint64_t among, std::vector<world::EntityHandle>& into) const {
    overlapShape({.width = radius}, {.x = x, .y = y, .z = z}, among, into);
}

std::size_t Physics3D::toldLast() const noexcept {
    return state_->told;
}

void Physics3D::overlapShape(const Probe3D& probe,
                             const Pose3D& at,
                             std::uint64_t among,
                             std::vector<world::EntityHandle>& into) const {
    into.clear();
    state_->told = 0;
    const auto kFilter = state_->amongFilter(among);
    if (!kFilter.has_value()) {
        return;
    }
    const ProbeQuery kQuery{.world = state_->physics, .probe = probe, .at = at, .filter = *kFilter};
    std::vector<m3ShapeId>& shapes = state_->overlapShapes;
    shapes.resize(std::max<std::size_t>(shapes.size(), 16));
    std::int32_t total = overlapAll(kQuery, shapes);
    if (static_cast<std::size_t>(total) > shapes.size()) {
        shapes.resize(static_cast<std::size_t>(total));
        total = overlapAll(kQuery, shapes);
    }
    state_->told = static_cast<std::size_t>(total);
    for (std::int32_t index = 0; index < total; ++index) {
        const world::EntityHandle kOwner = state_->ownerOf(shapes[static_cast<std::size_t>(index)]);
        if (!kOwner.isNull() && kOwner != probe.without) {
            into.push_back(kOwner);
        }
    }
    // A body met through its sensor twin too is told once.
    std::ranges::sort(into);
    into.erase(std::unique(into.begin(), into.end()), into.end());
}

std::uint64_t Physics3D::staticRevision() const noexcept {
    return state_->staticRevision;
}

std::uint64_t Physics3D::reachVersion() const noexcept {
    return state_->reachVersion;
}

double Physics3D::reach(world::EntityHandle entity) const noexcept {
    const auto kFound = state_->mapped.find(entity);
    return kFound != state_->mapped.end() && !kFound->second.refused ? kFound->second.reach : 0;
}

void Physics3D::staticGeometry(StaticGeometry& into) const {
    into.vertices.clear();
    into.indices.clear();
    into.shapes.clear();
    appendStatic(state_->mapped, state_->meshes, into);
}

RayHit3D Physics3D::castRayAt(double originX,
                              double originY,
                              double originZ,
                              float towardX,
                              float towardY,
                              float towardZ,
                              const physics::Moment& moment,
                              std::uint64_t among) const noexcept {
    const State& state = *state_;
    const std::uint32_t kKept = state.settings.historyTicks;
    if (!state.stepped || kKept == 0) {
        return castRay(originX, originY, originZ, towardX, towardY, towardZ, among);
    }
    const auto kFilter = state.amongFilter(among);
    if (!kFilter.has_value()) {
        return RayHit3D{};
    }
    ++state.raysRewound;
    const physics::Between kBetween = physics::between(moment, state.lastTick, kKept);
    state.rewindsClamped += kBetween.clamped ? 1 : 0;
    const Turned kOrigin{originX, originY, originZ};
    const Turned kToward{towardX, towardY, towardZ};

    RayHit3D closest;
    for (const auto& [entity, entry] : state.mapped) {
        if (entry.refused || (among != physics::kEveryClass && entry.made.collisionClass != among)) {
            continue;
        }
        const m3Transform kNow = m3Body_GetTransform(state.physics, entry.body);
        const auto kThen = physics::poseThen(entry.kept, entity, moment, kBetween, state.lastTick);
        const m3Transform then = kThen.pose.has_value() ? transformOf(*kThen.pose) : kNow;
        if (!passesNear(kOrigin, kToward, Turned{then.p.x, then.p.y, then.p.z}, entry.reach)) {
            continue;
        }
        // The ray in the body's frame then is the ray in its frame now; the
        // world's ray is asked, and only this body's shape is looked for.
        const Turned kFrom = toWorld(kNow, toLocal(then, kOrigin));
        const Turned kAcross = turn(kNow.q, turn(then.q, kToward, true), false);
        const m3Pos3 kStart{kFrom.x, kFrom.y, kFrom.z};
        const m3Vec3 kDirection{
            static_cast<float>(kAcross.x), static_cast<float>(kAcross.y), static_cast<float>(kAcross.z)};
        const std::span<const m3CastHit> kHits = state.everyHit(kStart, kDirection, *kFilter);
        const auto kHit = std::ranges::find_if(kHits, [&entry](const m3CastHit& hit) {
            return sameShape(hit.shapeId, entry.shape) ||
                   (entry.trigger.index1 != 0 && sameShape(hit.shapeId, entry.trigger)) ||
                   std::ranges::any_of(entry.pieces, [&hit](m3ShapeId piece) {
                       return sameShape(hit.shapeId, piece);
                   });
        });
        if (kHit == kHits.end() || (closest.hit && kHit->fraction >= closest.fraction)) {
            continue;
        }
        const Turned kPoint = toWorld(then, toLocal(kNow, Turned{kHit->point.x, kHit->point.y, kHit->point.z}));
        const Turned kNormal =
            turn(then.q, turn(kNow.q, Turned{kHit->normal.x, kHit->normal.y, kHit->normal.z}, true), false);
        closest = RayHit3D{.hit = true,
                           .discontinuous = kThen.discontinuous,
                           .entity = entity,
                           .x = kPoint.x,
                           .y = kPoint.y,
                           .z = kPoint.z,
                           .normalX = static_cast<float>(kNormal.x),
                           .normalY = static_cast<float>(kNormal.y),
                           .normalZ = static_cast<float>(kNormal.z),
                           .fraction = kHit->fraction,
                           .material = state.materialOf(entity, kHit->shapeId, kHit->element)};
    }
    return closest;
}

world::EntityHandle Physics3D::entered(world::EntityHandle entity, std::uint32_t index) const noexcept {
    return physics::StepOverlaps::at(state_->lastMet.entered, entity, index);
}

world::EntityHandle Physics3D::exited(world::EntityHandle entity, std::uint32_t index) const noexcept {
    return physics::StepOverlaps::at(state_->lastMet.exited, entity, index);
}

Pose3D Physics3D::poseAt(world::EntityHandle entity, const Pose3D& now, const physics::Moment& moment) const noexcept {
    const State& state = *state_;
    return state.attachments.poseAt(entity, now, moment, [&state](world::EntityHandle each) {
        const auto kEntry = state.mapped.find(each);
        return kEntry == state.mapped.end() || kEntry->second.refused ? nullptr : &kEntry->second.kept;
    });
}

Physics3DStatistics Physics3D::statistics() const noexcept {
    Physics3DStatistics statistics = state_->statistics;
    statistics.raysRewound = state_->raysRewound;
    statistics.rewindsClamped = state_->rewindsClamped;
    statistics.callsRefused = m3World_GetCounters(state_->physics).misuseCount;
    return statistics;
}

base::Bits128 Physics3D::partIdentity() const noexcept {
    return base::parseBits128Hex("8d1f6b0c95e24a37b1c4d27f3e60a859").value;
}

std::string_view Physics3D::partName() const noexcept {
    return "rawframe.physics3d";
}

result::Status Physics3D::capturePart(const world::World& world, world_snapshot::PartWriter& into) const {
    const State& kState = *state_;
    // Nothing the components do not say, before the first step.
    if (!kState.stepped) {
        return {};
    }
    if (!kState.setup.has_value()) {
        kState.setup = setupOf(kState.settings, kState.meshes);
    }
    return keep(world,
                KeptView{.physics = kState.physics,
                         .mapped = kState.mapped,
                         .joints = kState.joints,
                         .aligned = kState.drives->aligned(),
                         .overlapping = kState.overlapping,
                         .overlaps = kState.lastMet,
                         .lastTick = kState.lastTick},
                kState.madeAs,
                *kState.setup,
                into);
}

result::Result<bool> Physics3D::restorePart(const world::World& world, world_snapshot::PartReader& from) {
    State& state = *state_;
    if (!state.setup.has_value()) {
        state.setup = setupOf(state.settings, state.meshes);
    }
    RAWFRAME_TRY_ASSIGN(std::optional<Kept> kept,
                        takeBack(world, state.madeAs, *state.setup, state.meshes, state.filters, from));
    if (!kept.has_value()) {
        return false;
    }
    m3DestroyWorld(state.physics);
    state.physics = kept->physics;
    state.mapped = std::move(kept->mapped);
    state.joints = std::move(kept->joints);
    state.drives->restore(std::move(kept->aligned));
    state.overlapping = std::move(kept->overlapping);
    state.departed = std::move(kept->departed);
    state.owners = std::move(kept->owners);
    state.lastMet = std::move(kept->overlaps);
    state.lastTick = kept->lastTick;
    state.stepped = true;
    ++state.reachVersion;
    ++state.staticRevision;
    return true;
}

std::uint64_t Physics3D::digest() const noexcept {
    return m3World_Hash(state_->physics);
}

} // namespace rawframe::physics3d
