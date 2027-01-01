#pragma once

// A World whose 3D physics carries as much as it can from one step to the
// next, shared by the test of its part in a checkpoint and the fuzz target: a
// heap that settles, a joint, a drive, a zone things are in, air on a ball, a
// character over what its class triggers with, a body of many shapes, and,
// since the last step, a body destroyed, one written and one taken away.

#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_snapshot/checkpoint.h"

#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::physics3d_busy {

using namespace physics3d;
using physics::Motion;

inline void must(bool held) {
    if (!held) {
        std::abort();
    }
}

inline std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add<Body3D>()
        .add<Pose3D>()
        .add<Velocity3D>()
        .add<Impulse3D>()
        .add<Target3D>()
        .add<Contact3D>()
        .add<Character3D>()
        .add<Pressed3D>()
        .add<Mesh3D>()
        .add<Joint3D>()
        .add<Attach3D>()
        .add<Force3D>()
        .add<Align3D>()
        .add<AirDrag3D>();
    return *builder.freeze();
}

/// Every component of the physics, as a game's checkpoints keep them.
inline world_snapshot::SnapshotProjection projection() {
    using world_snapshot::FieldKind;
    world_snapshot::SnapshotProjection made;
    for (const schema::ComponentLayout& kLayout : componentLayouts()) {
        world_snapshot::SnapshotComponent component{.id = kLayout.id, .size = kLayout.size, .fields = {}};
        for (const schema::ComponentField& kField : kLayout.fields) {
            if (kField.name.ends_with(".generation")) {
                continue;
            }
            FieldKind kind = FieldKind::Entity;
            if (!kField.name.ends_with(".slot")) {
                switch (kField.type) {
                case schema::FieldType::U8:
                    kind = FieldKind::U8;
                    break;
                case schema::FieldType::I8:
                    kind = FieldKind::I8;
                    break;
                case schema::FieldType::Bool:
                    kind = FieldKind::Bool;
                    break;
                case schema::FieldType::U32:
                    kind = FieldKind::U32;
                    break;
                case schema::FieldType::U64:
                    kind = FieldKind::U64;
                    break;
                case schema::FieldType::F32:
                    kind = FieldKind::F32;
                    break;
                case schema::FieldType::F64:
                    kind = FieldKind::F64;
                    break;
                }
            }
            component.fields.push_back({kField.offset, kind});
        }
        made.components.push_back(std::move(component));
    }
    return made;
}

/// Two collision classes that trigger with each other.
constexpr std::uint64_t kHero = 2;
constexpr std::uint64_t kGem = 3;
/// A piece of ground, and a post beside a dome.
constexpr std::uint64_t kLand = 5;
constexpr std::uint64_t kWood = 6;

inline Physics3DSettings settings() {
    terrain::Ground land{.terrain = {.columns = 3, .rows = 3}};
    land.terrain.heights.assign(9, 0);
    return {.bodyCapacity = 64,
            .shapeCapacity = 64,
            .jointCapacity = 8,
            .meshCapacity = 1,
            .meshes = {{.id = kLand,
                        .mesh = std::make_shared<const mesh::Mesh>(*terrain::meshOf(land)),
                        .ground = std::make_shared<const terrain::Ground>(land)}},
            .stands = {{.id = kWood,
                        .trunks = std::make_shared<const std::vector<Trunk>>(std::vector<Trunk>{
                            {.radius = 0.5F, .height = 3}, {.at = {4, 0, 0}, .radius = 2, .height = 1}})}},
            .historyTicks = 4,
            .collision = {
                .classes = {{.id = 1, .name = "plain"}, {.id = kHero, .name = "hero"}, {.id = kGem, .name = "gem"}},
                .rules = {{.first = kHero, .second = kGem, .rule = physics::CollisionRule::Trigger}}}};
}

struct Busy {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<Physics3D> physics;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;
    /// Whether the library may refuse a body or a joint here: one that cannot
    /// be made yet and is tried again each step, or of values at random.
    bool mayRefuse = false;

    explicit Busy(const Physics3DSettings& with = settings()) : physics(*Physics3D::create(with)) {
        std::vector<world::SystemDeclaration> declarations;
        must(physics->declareSystems(*schema, declarations).has_value());
        schedule.emplace(*world::Schedule::compile(declarations, *schema));
    }

    void run(int ticks) {
        for (int index = 0; index < ticks; ++index) {
            must(schedule->runTick(world, tick, *world::TickRate::of(60)).has_value());
        }
        // Nor does it ask the library for what that refuses, whatever it was
        // restored from.
        must(mayRefuse || physics->statistics().callsRefused == 0);
    }

    template <typename T> void give(world::EntityHandle entity, const T& value) {
        must(world.insert(entity, *schema->key<T>(), value).has_value());
    }

    world::EntityHandle body(const Body3D& body, const Pose3D& pose) {
        const world::EntityHandle kEntity = *world.create();
        give(kEntity, body);
        give(kEntity, pose);
        give(kEntity, Velocity3D{});
        give(kEntity, Contact3D{});
        return kEntity;
    }

    world::EntityHandle hero(const Pose3D& pose) {
        const world::EntityHandle kEntity = body({.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                  .shape = static_cast<std::uint8_t>(Shape::Capsule),
                                                  .collisionClass = kHero,
                                                  .width = 0.3F,
                                                  .height = 0.5F},
                                                 pose);
        give(kEntity, Character3D{});
        return kEntity;
    }

    /// A second and a half of it, and then what a tick's other systems do
    /// after the physics.
    void fill() {
        constexpr Body3D kCrate{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                                .shape = static_cast<std::uint8_t>(Shape::Box),
                                .width = 0.5F,
                                .height = 0.5F,
                                .depth = 0.5F,
                                .density = 1,
                                .friction = 0.6F};
        constexpr Body3D kBall{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                               .shape = static_cast<std::uint8_t>(Shape::Sphere),
                               .width = 0.25F,
                               .density = 0.1F,
                               .friction = 0.3F,
                               .restitution = 0.5F};
        body({.motion = static_cast<std::uint8_t>(Motion::Static),
              .shape = static_cast<std::uint8_t>(Shape::Box),
              .width = 20,
              .height = 0.5F,
              .depth = 20,
              .friction = 0.6F},
             {.y = -0.5});
        // Its slot stays empty, so a restored World numbers all others anew.
        must(world.destroy(*world.create()).has_value());
        const world::EntityHandle kPassing = body(kBall, {.x = 6, .y = 0.25});
        std::vector<world::EntityHandle> heap;
        for (int index = 0; index < 16; ++index) {
            heap.push_back(
                body(kCrate, {.x = (index % 3) * 0.7, .y = 0.6 + ((index / 3) * 1.1), .z = (index % 2) * 0.45}));
        }
        const world::EntityHandle kPost =
            body({.motion = static_cast<std::uint8_t>(Motion::Static), .width = 0.2F}, {.x = -5, .y = 3});
        const world::EntityHandle kSwung = body(kCrate, {.x = -4, .y = 3});
        const world::EntityHandle kHinge = *world.create();
        give(kHinge, Joint3D{.a = kPost, .b = kSwung, .anchorBX = -1});
        const world::EntityHandle kHeld = body(kBall, {.x = -8, .y = 1});
        give(kHeld, Align3D{.x = -8, .y = 2, .hertz = 2, .dampingRatio = 0.5F, .maxForce = 50, .maxTorque = 50});
        const world::EntityHandle kBlown = body(kBall, {.x = 5, .y = 4});
        give(kBlown, AirDrag3D{.area = 0.2F});
        body({.motion = static_cast<std::uint8_t>(Motion::Static),
              .shape = static_cast<std::uint8_t>(Shape::Box),
              .sensor = true,
              .width = 2,
              .height = 2,
              .depth = 2},
             {});
        // One who walks, over a gem it triggers with.
        body({.motion = static_cast<std::uint8_t>(Motion::Static),
              .shape = static_cast<std::uint8_t>(Shape::Box),
              .collisionClass = kGem,
              .width = 0.25F,
              .height = 0.25F,
              .depth = 0.25F},
             {.x = 9, .y = 0.25});
        hero({.x = 9, .y = 1});
        for (const std::uint64_t kOf : {kLand, kWood}) {
            const world::EntityHandle kEntity = body(
                {.motion = static_cast<std::uint8_t>(Motion::Static), .shape = static_cast<std::uint8_t>(Shape::Mesh)},
                {.x = 30, .z = kOf == kWood ? 10.0 : 0.0});
            give(kEntity, Mesh3D{.mesh = kOf});
        }
        run(90);
        must(world.destroy(kPassing).has_value());
        world.get(heap[3], *schema->key<Velocity3D>())->y = 4;
        must(world.remove(heap[5], *schema->key<Body3D>()).has_value());
    }

    [[nodiscard]] std::vector<std::byte> capture() {
        world_snapshot::StatePart* const kPart = physics.get();
        auto made = world_snapshot::capture(world,
                                            projection(),
                                            {.tick = tick,
                                             .rate = *world::TickRate::of(60),
                                             .identity = {},
                                             .limits = {},
                                             .parts = std::span{&kPart, 1}});
        must(made.has_value());
        return std::move(*made);
    }
};

} // namespace rawframe::physics3d_busy
