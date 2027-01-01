#pragma once

// A World whose 2D physics carries as much as it can from one step to the
// next, shared by the test of its part in a checkpoint and the fuzz target: a
// heap that settles, a joint, a drive, a zone things are in, air on a ball, a
// character over what its class triggers with, a body of many shapes, and,
// since the last step, a body destroyed, one written and one taken away.

#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world_snapshot/checkpoint.h"

#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::physics2d_busy {

using namespace physics2d;
using physics::Motion;

inline void must(bool held) {
    if (!held) {
        std::abort();
    }
}

inline std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add<Body2D>()
        .add<Pose2D>()
        .add<Velocity2D>()
        .add<Impulse2D>()
        .add<Target2D>()
        .add<Contact2D>()
        .add<Character2D>()
        .add<Pressed2D>()
        .add<Tiles2D>()
        .add<Joint2D>()
        .add<Attach2D>()
        .add<Force2D>()
        .add<Align2D>()
        .add<AirDrag2D>();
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
/// Two runs of solid tiles.
constexpr std::uint64_t kLevel = 5;

inline Physics2DSettings settings() {
    const auto kMap =
        tilemap::parseTilemap("tilemap 1\ntileset 00000000000000b2 1 1\ncell 1\nsolid 0\ngrid 3 1\ntiles\n0 . 0\n");
    must(kMap.has_value());
    return {.bodyCapacity = 64,
            .shapeCapacity = 64,
            .jointCapacity = 8,
            .historyTicks = 4,
            .tilemaps = {{.id = kLevel, .map = std::make_shared<const tilemap::Tilemap>(*kMap)}},
            .collision = {
                .classes = {{.id = 1, .name = "plain"}, {.id = kHero, .name = "hero"}, {.id = kGem, .name = "gem"}},
                .rules = {{.first = kHero, .second = kGem, .rule = physics::CollisionRule::Trigger}}}};
}

struct Busy {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<Physics2D> physics;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;
    /// Whether the library may refuse a body or a joint here: one that cannot
    /// be made yet and is tried again each step, or of values at random.
    bool mayRefuse = false;

    explicit Busy(const Physics2DSettings& with = settings(), const execution::Helpers& helpers = {})
        : physics(*Physics2D::create(with, helpers)) {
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

    world::EntityHandle body(const Body2D& body, const Pose2D& pose) {
        const world::EntityHandle kEntity = *world.create();
        give(kEntity, body);
        give(kEntity, pose);
        give(kEntity, Velocity2D{});
        give(kEntity, Contact2D{});
        return kEntity;
    }

    world::EntityHandle hero(const Pose2D& pose) {
        const world::EntityHandle kEntity = body({.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                  .shape = static_cast<std::uint8_t>(Shape::Capsule),
                                                  .collisionClass = kHero,
                                                  .width = 0.3F,
                                                  .height = 0.5F},
                                                 pose);
        give(kEntity, Character2D{});
        return kEntity;
    }

    /// A second and a half of it, and then what a tick's other systems do
    /// after the physics.
    void fill() {
        constexpr Body2D kCrate{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                                .shape = static_cast<std::uint8_t>(Shape::Box),
                                .width = 0.5F,
                                .height = 0.5F,
                                .density = 1,
                                .friction = 0.6F};
        constexpr Body2D kBall{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                               .shape = static_cast<std::uint8_t>(Shape::Circle),
                               .width = 0.25F,
                               .density = 0.1F,
                               .friction = 0.3F,
                               .restitution = 0.5F};
        body({.motion = static_cast<std::uint8_t>(Motion::Static),
              .shape = static_cast<std::uint8_t>(Shape::Box),
              .width = 20,
              .height = 0.5F,
              .friction = 0.6F},
             {.y = -0.5});
        // Its slot stays empty, so a restored World numbers all others anew.
        must(world.destroy(*world.create()).has_value());
        const world::EntityHandle kPassing = body(kBall, {.x = 6, .y = 0.25});
        std::vector<world::EntityHandle> heap;
        for (int index = 0; index < 16; ++index) {
            heap.push_back(body(kCrate, {.x = (index % 3) * 0.7, .y = 0.6 + ((index / 3) * 1.1)}));
        }
        const world::EntityHandle kPost =
            body({.motion = static_cast<std::uint8_t>(Motion::Static), .width = 0.2F}, {.x = -5, .y = 3});
        const world::EntityHandle kSwung = body(kCrate, {.x = -4, .y = 3});
        const world::EntityHandle kHinge = *world.create();
        give(kHinge, Joint2D{.a = kPost, .b = kSwung, .anchorBX = -1});
        const world::EntityHandle kHeld = body(kBall, {.x = -8, .y = 1});
        give(kHeld, Align2D{.x = -8, .y = 2, .hertz = 2, .dampingRatio = 0.5F, .maxForce = 50, .maxTorque = 50});
        const world::EntityHandle kBlown = body(kBall, {.x = 5, .y = 4});
        give(kBlown, AirDrag2D{.area = 0.2F});
        body({.motion = static_cast<std::uint8_t>(Motion::Static),
              .shape = static_cast<std::uint8_t>(Shape::Box),
              .sensor = true,
              .width = 2,
              .height = 2},
             {});
        // One who walks, over a gem it triggers with.
        body({.motion = static_cast<std::uint8_t>(Motion::Static),
              .shape = static_cast<std::uint8_t>(Shape::Box),
              .collisionClass = kGem,
              .width = 0.25F,
              .height = 0.25F},
             {.x = 9, .y = 0.25});
        hero({.x = 9, .y = 1});
        const world::EntityHandle kTiles = body(
            {.motion = static_cast<std::uint8_t>(Motion::Static), .shape = static_cast<std::uint8_t>(Shape::Tiles)},
            {.x = 30});
        give(kTiles, Tiles2D{.tilemap = kLevel});
        run(90);
        must(world.destroy(kPassing).has_value());
        world.get(heap[3], *schema->key<Velocity2D>())->y = 4;
        must(world.remove(heap[5], *schema->key<Body2D>()).has_value());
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

} // namespace rawframe::physics2d_busy
