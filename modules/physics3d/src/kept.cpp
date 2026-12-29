#include "kept.h"

#include "rawframe/physics3d/errors.h"

#include <algorithm>
#include <array>
#include <bit>
#include <set>
#include <string_view>
#include <vector>

namespace rawframe::physics3d {

namespace {

using world_snapshot::PartReader;
using world_snapshot::PartWriter;

/// What a body's record says besides its ids.
enum Said : std::uint8_t {
    kRefused = 1,
    kCharacter = 2,
    /// The component is no longer what the body was made of, or what the step
    /// left there: gameplay wrote since, and the next step has to see that.
    /// The old value follows.
    kBodyWritten = 4,
    kPoseWritten = 8,
    kVelocityWritten = 16,
    kMeshWritten = 32,
    kSaidMost = 63,
};
constexpr std::uint8_t kMadeWritten = 2;

/// Raised where a state is written otherwise: one of another layout is then of
/// another setup, and the components speak for themselves.
constexpr std::uint32_t kLayout = 2;

std::unexpected<result::Error> malformed(std::string_view why) {
    return result::fail(result::ErrorClass::DataLoss, kPhysics3DDomain, code(Physics3DError::BadState), why);
}

const schema::ComponentLayout& layoutOf(schema::ComponentTypeId id) {
    return *std::ranges::find(componentLayouts(), id, &schema::ComponentLayout::id);
}

/// A World's components of one type, by entity.
template <typename T> class Held {
public:
    explicit Held(const world::World& world) : world_(&world), id_(world.registry().find(T::kComponentTypeId)) {
    }
    [[nodiscard]] const T* of(world::EntityHandle entity) const {
        return id_.has_value() && !entity.isNull() ? static_cast<const T*>(world_->getErased(entity, *id_)) : nullptr;
    }
    [[nodiscard]] bool is(world::EntityHandle entity, const T& value) const {
        const T* const kHeld = of(entity);
        return kHeld != nullptr && same(*kHeld, value);
    }
    /// The value there, or the one written where that is another.
    [[nodiscard]] bool read(PartReader& from, world::EntityHandle entity, bool written, T& into) const {
        if (written) {
            return from.value(layoutOf(T::kComponentTypeId), &into);
        }
        const T* const kHeld = of(entity);
        if (kHeld != nullptr) {
            into = *kHeld;
        }
        return kHeld != nullptr;
    }

private:
    const world::World* world_;
    decltype(std::declval<const schema::SchemaRegistry&>().find(schema::ComponentTypeId{})) id_;
};

template <typename Id> void writeId(PartWriter& into, Id id) {
    into.u32(id.index1);
    into.u32(id.generation);
}

template <typename Id> [[nodiscard]] bool readId(PartReader& from, Id& id) {
    return from.u32(id.index1) && from.u32(id.generation);
}

bool same(const Align3D& left, const Align3D& right) noexcept {
    return sameSpring(left, right) && sameAim(left, right);
}

/// Words fed to a digest in one order everywhere.
class Words {
public:
    ~Words() = default;
    void u32(std::uint32_t value) {
        for (std::uint32_t index = 0; index < 4; ++index) {
            buffer_.push_back(static_cast<std::byte>((value >> (8U * index)) & 0xFFU));
        }
        if (buffer_.size() >= 65536) {
            flush();
        }
    }
    void u64(std::uint64_t value) {
        u32(static_cast<std::uint32_t>(value));
        u32(static_cast<std::uint32_t>(value >> 32U));
    }
    void f32(float value) {
        u32(std::bit_cast<std::uint32_t>(value));
    }
    void point(const m3Vec3& value) {
        f32(value.x);
        f32(value.y);
        f32(value.z);
    }
    [[nodiscard]] base::Sha256Digest finish() {
        flush();
        return digest_.finish();
    }

private:
    void flush() {
        digest_.update(buffer_);
        buffer_.clear();
    }
    base::Sha256 digest_;
    std::vector<std::byte> buffer_;
};

/// Whether a capsule is as long as the step leaves one: its component's
/// length, or a character's stance below that.
[[nodiscard]] bool longAsMade(const Mapped& entry) noexcept {
    return entry.made.shape != static_cast<std::uint8_t>(Shape::Capsule) || entry.halfHeight == entry.made.height ||
           (entry.character && entry.halfHeight > 0 && entry.halfHeight < entry.made.height);
}

/// Whether a body's shapes are of the kinds and the number its making gives
/// it: the step sets a capsule's length and asks a shape's owner without
/// looking again.
[[nodiscard]] bool shapedAsMade(const m3World* physics,
                                const Mapped& entry,
                                const PreparedMeshes& meshes,
                                const physics::CollisionFilters& filters) {
    const auto kIs = [physics](m3ShapeId shape, m3ShapeType type, bool sensor) {
        return m3Shape_GetType(physics, shape) == type && m3Shape_IsSensor(physics, shape) == sensor;
    };
    if (entry.made.shape == static_cast<std::uint8_t>(Shape::Mesh)) {
        const auto kFound = meshes.find(entry.mesh);
        if (kFound == meshes.end() || kFound->second->empty() || entry.trigger.index1 != 0) {
            return false;
        }
        const PreparedMesh& mesh = *kFound->second;
        std::vector<m3ShapeType> types(mesh.fields.size(), m3_heightFieldShape);
        types.insert(types.end(), mesh.pieces.size(), m3_meshShape);
        for (const PreparedMesh::Post& kPost : mesh.posts) {
            types.push_back(kPost.low.y == kPost.top.y ? m3_sphereShape : m3_capsuleShape);
        }
        if (types.size() != entry.pieces.size() + 1 || !kIs(entry.shape, types.front(), false)) {
            return false;
        }
        for (std::size_t index = 0; index < entry.pieces.size(); ++index) {
            if (!kIs(entry.pieces[index], types[index + 1], false)) {
                return false;
            }
        }
        return true;
    }
    const m3ShapeType kType = entry.made.shape == static_cast<std::uint8_t>(Shape::Sphere)    ? m3_sphereShape
                              : entry.made.shape == static_cast<std::uint8_t>(Shape::Capsule) ? m3_capsuleShape
                                                                                              : m3_hullShape;
    const bool kTwin =
        !entry.made.sensor && filters.filter(*filters.classIndex(entry.made.collisionClass)).triggerMask != 0;
    return entry.pieces.empty() && kIs(entry.shape, kType, entry.made.sensor) && (entry.trigger.index1 != 0) == kTwin &&
           (!kTwin || kIs(entry.trigger, kType, true));
}

/// The physics world a state is read into, destroyed unless it is given away.
struct Building {
    Kept kept;
    ~Building() {
        if (kept.physics != nullptr) {
            m3DestroyWorld(kept.physics);
        }
    }
};

} // namespace

base::Sha256Digest setupOf(const Physics3DSettings& settings, const PreparedMeshes& meshes) {
    Words words;
    words.u32(kLayout);
    words.f32(settings.gravityX);
    words.f32(settings.gravityY);
    words.f32(settings.gravityZ);
    words.u32(settings.sleeping ? 1 : 0);
    words.u64(settings.collision.classes.size());
    for (const physics::CollisionClass& kClass : settings.collision.classes) {
        words.u64(kClass.id);
    }
    words.u64(settings.collision.rules.size());
    for (const physics::CollisionPair& kRule : settings.collision.rules) {
        words.u64(kRule.first);
        words.u64(kRule.second);
        words.u32(static_cast<std::uint32_t>(kRule.rule));
    }
    words.u32(static_cast<std::uint32_t>(settings.collision.fallback));
    words.u64(meshes.size());
    for (const auto& [kId, kShared] : meshes) {
        const PreparedMesh& kMesh = *kShared;
        words.u64(kId);
        words.u64(kMesh.pieces.size());
        for (const PreparedMesh::Piece& kPiece : kMesh.pieces) {
            words.u64(kPiece.vertices.size());
            for (const m3Vec3& kVertex : kPiece.vertices) {
                words.point(kVertex);
            }
            words.u64(kPiece.indices.size());
            for (const std::uint16_t kIndex : kPiece.indices) {
                words.u32(kIndex);
            }
        }
        words.u64(kMesh.fields.size());
        for (const PreparedMesh::Field& kField : kMesh.fields) {
            words.u32(static_cast<std::uint32_t>(kField.columns));
            words.u32(static_cast<std::uint32_t>(kField.rows));
            words.f32(kField.cell);
            words.point(kField.at);
            for (const float kHeight : kField.heights) {
                words.f32(kHeight);
            }
            words.u64(kField.cells.size());
            for (const std::uint8_t kCell : kField.cells) {
                words.u32(kCell);
            }
        }
        words.u64(kMesh.posts.size());
        for (const PreparedMesh::Post& kPost : kMesh.posts) {
            words.point(kPost.low);
            words.point(kPost.top);
            words.f32(kPost.radius);
        }
    }
    return words.finish();
}

result::Status keep(const world::World& world,
                    const KeptView& kept,
                    const m3WorldDef& definition,
                    const base::Sha256Digest& setup,
                    PartWriter& into) {
    const m3Version kVersion = m3GetVersion();
    for (const int kNumber : {kVersion.major, kVersion.minor, kVersion.patch}) {
        into.u32(static_cast<std::uint32_t>(kNumber));
    }
    for (const std::int32_t kRoom : {definition.bodyCapacity,
                                     definition.shapeCapacity,
                                     definition.pairCapacity,
                                     definition.jointCapacity,
                                     definition.meshCapacity}) {
        into.u32(static_cast<std::uint32_t>(kRoom));
    }
    into.bytes(setup);
    into.u64(kept.lastTick);

    const Held<Body3D> kBodies{world};
    const Held<Pose3D> kPoses{world};
    const Held<Velocity3D> kVelocities{world};
    const Held<Mesh3D> kMeshes{world};
    std::map<world::EntityHandle, std::uint32_t> numbers;
    into.u32(static_cast<std::uint32_t>(kept.mapped.size()));
    for (const auto& [kEntity, kEntry] : kept.mapped) {
        numbers.emplace(kEntity, static_cast<std::uint32_t>(numbers.size()));
        const Mesh3D* const kMesh = kMeshes.of(kEntity);
        const bool kMeshThere = kEntry.made.shape != static_cast<std::uint8_t>(Shape::Mesh) ||
                                (kMesh != nullptr ? kMesh->mesh : 0) == kEntry.mesh;
        const auto kSaid = static_cast<std::uint8_t>(
            (kEntry.refused ? kRefused : 0) | (kEntry.character ? kCharacter : 0) |
            (kBodies.is(kEntity, kEntry.made) ? 0 : kBodyWritten) |
            (kPoses.is(kEntity, kEntry.pose) ? 0 : kPoseWritten) |
            (kVelocities.is(kEntity, kEntry.velocity) ? 0 : kVelocityWritten) | (kMeshThere ? 0 : kMeshWritten));
        into.entity(kEntity);
        into.u8(kSaid);
        into.f32(kEntry.halfHeight);
        for (const float kAlong : kEntry.air) {
            into.f32(kAlong);
        }
        if ((kSaid & kBodyWritten) != 0) {
            into.value(layoutOf(Body3D::kComponentTypeId), &kEntry.made);
        }
        if ((kSaid & kPoseWritten) != 0) {
            into.value(layoutOf(Pose3D::kComponentTypeId), &kEntry.pose);
        }
        if ((kSaid & kVelocityWritten) != 0) {
            into.value(layoutOf(Velocity3D::kComponentTypeId), &kEntry.velocity);
        }
        if ((kSaid & kMeshWritten) != 0) {
            into.u64(kEntry.mesh);
        }
        if (kEntry.refused) {
            continue;
        }
        writeId(into, kEntry.body);
        writeId(into, kEntry.shape);
        writeId(into, kEntry.trigger);
        into.u32(static_cast<std::uint32_t>(kEntry.pieces.size()));
        for (const m3ShapeId kPiece : kEntry.pieces) {
            writeId(into, kPiece);
        }
    }

    const Held<Joint3D> kJoints{world};
    into.u32(static_cast<std::uint32_t>(kept.joints.size()));
    for (const auto& [kEntity, kEntry] : kept.joints) {
        const bool kThere = kJoints.is(kEntity, kEntry.made);
        into.entity(kEntity);
        into.u8(static_cast<std::uint8_t>((kEntry.refused ? kRefused : 0) | (kThere ? 0 : kMadeWritten)));
        if (!kThere) {
            into.value(layoutOf(Joint3D::kComponentTypeId), &kEntry.made);
        }
        writeId(into, kEntry.joint);
        writeId(into, kEntry.a);
        writeId(into, kEntry.b);
    }

    const Held<Align3D> kAligns{world};
    into.u32(static_cast<std::uint32_t>(kept.aligned.size()));
    for (const auto& [kEntity, kEntry] : kept.aligned) {
        const Align3D* const kAlign = kAligns.of(kEntity);
        const bool kThere = kAlign != nullptr && same(*kAlign, kEntry.made);
        into.entity(kEntity);
        into.u8(static_cast<std::uint8_t>((kEntry.refused ? kRefused : 0) | (kThere ? 0 : kMadeWritten)));
        if (!kThere) {
            into.value(layoutOf(Align3D::kComponentTypeId), &kEntry.made);
        }
        writeId(into, kEntry.anchor);
        writeId(into, kEntry.joint);
        writeId(into, kEntry.body);
    }

    // Between bodies by their numbers above, since one may be gone.
    into.u32(static_cast<std::uint32_t>(kept.overlapping.size()));
    for (const auto& [kPair, kCount] : kept.overlapping) {
        into.u32(numbers.at(kPair.first));
        into.u32(numbers.at(kPair.second));
        into.u32(kCount);
    }

    for (const auto* const kMet : {&kept.overlaps.entered, &kept.overlaps.exited}) {
        into.u32(static_cast<std::uint32_t>(kMet->size()));
        for (const physics::StepOverlaps::Met& kEach : *kMet) {
            into.entity(kEach.told);
            into.entity(kEach.other);
        }
    }

    // As long as what is in the world: asked with no room, the library says how
    // long that is.
    std::int64_t size = 0;
    static_cast<void>(m3World_Snapshot(kept.physics, nullptr, 0, &size));
    into.u64(static_cast<std::uint64_t>(size));
    const std::span<std::byte> kRoom = into.room(static_cast<std::size_t>(size));
    std::int64_t written = 0;
    if (size <= 0 || m3World_Snapshot(kept.physics, kRoom.data(), size, &written) != m3_success || written != size) {
        return result::fail(result::ErrorClass::Internal,
                            kPhysics3DDomain,
                            code(Physics3DError::BadState),
                            "the physics library gave no snapshot of its world");
    }
    return {};
}

result::Result<std::optional<Kept>> takeBack(const world::World& world,
                                             const m3WorldDef& definition,
                                             const base::Sha256Digest& setup,
                                             const PreparedMeshes& meshes,
                                             const physics::CollisionFilters& filters,
                                             PartReader& from) {
    // Whose it is, before any of it is the library's to read.
    const m3Version kVersion = m3GetVersion();
    bool ours = true;
    for (const std::int32_t kWanted : {static_cast<std::int32_t>(kVersion.major),
                                       static_cast<std::int32_t>(kVersion.minor),
                                       static_cast<std::int32_t>(kVersion.patch),
                                       definition.bodyCapacity,
                                       definition.shapeCapacity,
                                       definition.pairCapacity,
                                       definition.jointCapacity,
                                       definition.meshCapacity}) {
        std::uint32_t number = 0;
        if (!from.u32(number)) {
            return malformed("a physics state is short");
        }
        ours = ours && number == static_cast<std::uint32_t>(kWanted);
    }
    std::span<const std::byte> named;
    if (!from.take(setup.size(), named)) {
        return malformed("a physics state is short");
    }
    if (!ours || !std::ranges::equal(named, setup)) {
        return std::optional<Kept>{};
    }

    Building building;
    Kept& kept = building.kept;
    std::uint32_t count = 0;
    if (!from.u64(kept.lastTick) || !from.u32(count)) {
        return malformed("a physics state is short");
    }
    const Held<Body3D> kBodies{world};
    const Held<Pose3D> kPoses{world};
    const Held<Velocity3D> kVelocities{world};
    const Held<Mesh3D> kMeshes{world};
    std::vector<world::EntityHandle> numbers;
    // Of entities gone before any that is there: let go at once.
    std::vector<m3BodyId> gone;
    world::EntityHandle before;
    for (std::uint32_t index = 0; index < count; ++index) {
        world::EntityHandle entity;
        std::uint8_t said = 0;
        Mapped entry;
        if (!from.key(entity, before) || !from.u8(said) || said > kSaidMost || !from.f32(entry.halfHeight) ||
            !from.f32(entry.air[0]) || !from.f32(entry.air[1]) || !from.f32(entry.air[2])) {
            return malformed("a body of a physics state is short, or out of its entities' order");
        }
        entry.refused = (said & kRefused) != 0;
        entry.character = (said & kCharacter) != 0;
        if (!kBodies.read(from, entity, (said & kBodyWritten) != 0, entry.made) ||
            !kPoses.read(from, entity, (said & kPoseWritten) != 0, entry.pose) ||
            !kVelocities.read(from, entity, (said & kVelocityWritten) != 0, entry.velocity)) {
            return malformed("a body of a physics state is of an entity without one, or is short");
        }
        if ((said & kMeshWritten) != 0) {
            if (!from.u64(entry.mesh)) {
                return malformed("a body of a physics state is short");
            }
        } else if (entry.made.shape == static_cast<std::uint8_t>(Shape::Mesh)) {
            const Mesh3D* const kMesh = kMeshes.of(entity);
            entry.mesh = kMesh != nullptr ? kMesh->mesh : 0;
        }
        const auto kMesh = meshes.find(entry.mesh);
        entry.upright = kMesh != meshes.end() && !kMesh->second->posts.empty();
        entry.reach = entry.made.shape != static_cast<std::uint8_t>(Shape::Mesh) ? reachOf(entry.made)
                      : kMesh != meshes.end()                                    ? kMesh->second->reach
                                                                                 : 0;
        if (!entry.refused) {
            std::uint32_t pieces = 0;
            if (!makeable(entry.made, entry.pose, entry.velocity) ||
                !filters.classIndex(entry.made.collisionClass).has_value() || !longAsMade(entry) ||
                !readId(from, entry.body) || !readId(from, entry.shape) || !readId(from, entry.trigger) ||
                !from.u32(pieces) || pieces > from.remaining() / 8) {
                return malformed("a body of a physics state is short, or none that can be made");
            }
            entry.pieces.resize(pieces);
            for (m3ShapeId& piece : entry.pieces) {
                if (!readId(from, piece)) {
                    return malformed("a body of a physics state is short");
                }
            }
        }
        numbers.push_back(entity);
        if (entity.isNull()) {
            if (!entry.refused) {
                gone.push_back(entry.body);
            }
            continue;
        }
        before = entity;
        kept.mapped.emplace(entity, std::move(entry));
    }

    const Held<Joint3D> kJoints{world};
    std::vector<m3JointId> goneJoints;
    if (!from.u32(count)) {
        return malformed("a physics state is short");
    }
    before = {};
    for (std::uint32_t index = 0; index < count; ++index) {
        world::EntityHandle entity;
        std::uint8_t said = 0;
        MappedJoint entry;
        if (!from.key(entity, before) || !from.u8(said) || said > (kRefused | kMadeWritten) ||
            !kJoints.read(from, entity, (said & kMadeWritten) != 0, entry.made) || !readId(from, entry.joint) ||
            !readId(from, entry.a) || !readId(from, entry.b)) {
            return malformed("a joint of a physics state is short, or out of its entities' order");
        }
        entry.refused = (said & kRefused) != 0;
        if (entity.isNull()) {
            goneJoints.push_back(entry.joint);
            continue;
        }
        before = entity;
        kept.joints.emplace(entity, entry);
    }

    const Held<Align3D> kAligns{world};
    if (!from.u32(count)) {
        return malformed("a physics state is short");
    }
    before = {};
    for (std::uint32_t index = 0; index < count; ++index) {
        world::EntityHandle entity;
        std::uint8_t said = 0;
        Aligned entry;
        if (!from.key(entity, before) || !from.u8(said) || said > (kRefused | kMadeWritten) ||
            !kAligns.read(from, entity, (said & kMadeWritten) != 0, entry.made) || !readId(from, entry.anchor) ||
            !readId(from, entry.joint) || !readId(from, entry.body)) {
            return malformed("a drive of a physics state is short, or out of its entities' order");
        }
        entry.refused = (said & kRefused) != 0;
        if (entity.isNull()) {
            if (!entry.refused) {
                goneJoints.push_back(entry.joint);
                gone.push_back(entry.anchor);
            }
            continue;
        }
        before = entity;
        kept.aligned.emplace(entity, entry);
    }

    if (!from.u32(count)) {
        return malformed("a physics state is short");
    }
    for (std::uint32_t index = 0; index < count; ++index) {
        std::uint32_t first = 0;
        std::uint32_t second = 0;
        std::uint32_t shapes = 0;
        if (!from.u32(first) || !from.u32(second) || !from.u32(shapes) || first >= second || second >= numbers.size() ||
            shapes == 0) {
            return malformed("an overlap of a physics state is short, or of no two of its bodies");
        }
        // One let go at once, below, takes its overlaps with it.
        if (!numbers[first].isNull()) {
            kept.overlapping.emplace(std::pair{numbers[first], numbers[second]}, shapes);
        } else if (!numbers[second].isNull()) {
            kept.departed.emplace_back(numbers[first], numbers[second]);
        }
    }

    for (auto* const kMet : {&kept.overlaps.entered, &kept.overlaps.exited}) {
        if (!from.u32(count)) {
            return malformed("a physics state is short");
        }
        for (std::uint32_t index = 0; index < count; ++index) {
            physics::StepOverlaps::Met each;
            if (!from.entity(each.told) || !from.entity(each.other)) {
                return malformed("an overlap of a physics state's last step is short, or of no entity");
            }
            // Nobody asks for one that is gone.
            if (each.told.isNull()) {
                continue;
            }
            if (!kMet->empty() && each.told < kMet->back().told) {
                return malformed("the overlaps of a physics state's last step are out of their entities' order");
            }
            kMet->push_back(each);
        }
    }

    std::uint64_t size = 0;
    std::span<const std::byte> snapshot;
    if (!from.u64(size) || size != from.remaining() || !from.take(static_cast<std::size_t>(size), snapshot)) {
        return malformed("a physics state is not its exact length");
    }
    if (m3CreateWorld(&definition, &kept.physics) != m3_success) {
        return result::fail(result::ErrorClass::ResourceExhausted,
                            kPhysics3DDomain,
                            code(Physics3DError::Capacity),
                            "no room for another physics world in this process, to restore into");
    }
    if (const m3Result kRead =
            m3World_Restore(kept.physics, snapshot.data(), static_cast<std::int64_t>(snapshot.size()));
        kRead == m3_errorVersion) {
        // Of a build that steps otherwise, such as one of another precision.
        return std::optional<Kept>{};
    } else if (kRead != m3_success) {
        return malformed("the physics library refuses its snapshot");
    }

    // Each of the library's is one of the step's, and the other way round.
    std::set<std::uint32_t> bodies;
    std::set<std::uint32_t> joints;
    const auto kBody = [&](m3BodyId body) {
        return m3Body_IsValid(kept.physics, body) && bodies.insert(body.index1).second;
    };
    const auto kJoint = [&](m3JointId joint) {
        return m3Joint_IsValid(kept.physics, joint) && joints.insert(joint.index1).second;
    };
    for (const auto& [kEntity, kEntry] : kept.mapped) {
        if (kEntry.refused) {
            continue;
        }
        if (!kBody(kEntry.body) ||
            m3Body_GetType(kept.physics, kEntry.body) != static_cast<m3BodyType>(kEntry.made.motion)) {
            return malformed("a physics state names a body its snapshot does not have as such");
        }
        const auto kOwned = [&, entity = kEntity](m3ShapeId shape) {
            return m3Shape_IsValid(kept.physics, shape) &&
                   sameBody(m3Shape_GetBody(kept.physics, shape), kEntry.body) &&
                   kept.owners.emplace(shape.index1, std::pair{shape.generation, entity}).second;
        };
        if (!kOwned(kEntry.shape) || (kEntry.trigger.index1 != 0 && !kOwned(kEntry.trigger)) ||
            !std::ranges::all_of(kEntry.pieces, kOwned)) {
            return malformed("a physics state names a shape its snapshot does not have on that body");
        }
        if (!shapedAsMade(kept.physics, kEntry, meshes, filters)) {
            return malformed("a physics state names other shapes than its body is made with");
        }
    }
    for (const auto& [kEntity, kEntry] : kept.joints) {
        if (!kEntry.refused && m3Joint_IsValid(kept.physics, kEntry.joint) && !kJoint(kEntry.joint)) {
            return malformed("a physics state names a joint twice");
        }
    }
    for (const auto& [kEntity, kEntry] : kept.aligned) {
        // The step takes a drive's body as one that is there.
        if (!kEntry.refused && (kEntry.body.index1 == 0 || !kBody(kEntry.anchor) ||
                                (m3Joint_IsValid(kept.physics, kEntry.joint) && !kJoint(kEntry.joint)))) {
            return malformed("a physics state names a drive's anchor its snapshot does not have");
        }
    }
    for (const m3JointId kGone : goneJoints) {
        if (m3Joint_IsValid(kept.physics, kGone) && !kJoint(kGone)) {
            return malformed("a physics state names a joint twice");
        }
    }
    if (!std::ranges::all_of(gone, kBody)) {
        return malformed("a physics state names a body its snapshot does not have as such");
    }
    if (static_cast<std::size_t>(m3World_GetBodies(kept.physics, nullptr, 0)) != bodies.size() ||
        static_cast<std::size_t>(m3World_GetJoints(kept.physics, nullptr, 0)) != joints.size()) {
        return malformed("a physics state's snapshot has a body or a joint that is no one's");
    }
    for (const m3JointId kGone : goneJoints) {
        if (m3Joint_IsValid(kept.physics, kGone)) {
            static_cast<void>(m3DestroyJoint(kept.physics, kGone));
        }
    }
    for (const m3BodyId kGone : gone) {
        static_cast<void>(m3DestroyBody(kept.physics, kGone));
    }
    // Those let go took their shapes with them. The world has room for more
    // than the step ever makes in it.
    const m3Counters kHolds = m3World_GetCounters(kept.physics);
    if (static_cast<std::size_t>(kHolds.shapeCount) != kept.owners.size()) {
        return malformed("a physics state's snapshot has a shape that is no one's");
    }
    if (kHolds.characterCount != 0 || kHolds.vehicleCount != 0 || kHolds.softBodyCount != 0) {
        return malformed("a physics state's snapshot has a character, a vehicle or a soft body of the library's own");
    }
    std::optional<Kept> made{std::move(kept)};
    kept.physics = nullptr;
    return made;
}

} // namespace rawframe::physics3d
