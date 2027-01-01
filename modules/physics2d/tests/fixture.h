#pragma once

// What the 2D physics' tests share: a World with it, ticked, and the bodies
// most of them are about.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/physics/ground.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics2d/physics.h"
#include "rawframe/test/test.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"

#include <memory>
#include <optional>
#include <vector>

namespace rawframe::physics2d_fixture {

using namespace physics2d;
using physics::Motion;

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
        .add<Joint2D>()
        .add<Attach2D>()
        .add<Tiles2D>()
        .add<Force2D>()
        .add<Align2D>()
        .add<AirDrag2D>();
    return *builder.freeze();
}

/// A World with physics, ticked at 60 Hz.
struct Scene {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<Physics2D> physics;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;

    explicit Scene(const Physics2DSettings& settings = {}) {
        physics = *Physics2D::create(settings);
        std::vector<world::SystemDeclaration> declarations;
        RAWFRAME_EXPECT(physics->declareSystems(*schema, declarations).has_value());
        schedule.emplace(*world::Schedule::compile(declarations, *schema));
    }

    /// Whether the scene means the library to refuse something, as a joint
    /// of a kind it does not have. In any other a refused call is a fault.
    bool meansRefusals = false;
    ~Scene() {
        RAWFRAME_EXPECT((physics->statistics().callsRefused > 0) == meansRefusals);
    }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    world::EntityHandle body(const Body2D& body, const Pose2D& pose, const Velocity2D& velocity = {}) {
        const world::EntityHandle kEntity = *world.create();
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Body2D>(), body).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Pose2D>(), pose).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Velocity2D>(), velocity).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Impulse2D>(), Impulse2D{}).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Contact2D>(), Contact2D{}).has_value());
        return kEntity;
    }

    world::EntityHandle character(const Pose2D& pose, float snap = 0) {
        return character(pose, Character2D{.groundNormal = 0.7F, .snap = snap});
    }

    world::EntityHandle character(const Pose2D& pose, const Character2D& controlled) {
        const world::EntityHandle kEntity = body(Body2D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                        .shape = static_cast<std::uint8_t>(Shape::Capsule),
                                                        .fixedRotation = true,
                                                        .width = 0.3F,
                                                        .height = 0.4F},
                                                 pose);
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Character2D>(), controlled).has_value());
        return kEntity;
    }

    /// A platformer's gameplay for one tick: run at `run` meters a second,
    /// and fall under gravity unless on ground.
    void walk(world::EntityHandle entity, float run) {
        Velocity2D& wanted = velocity(entity);
        const bool kGrounded = character(entity).ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
        wanted = Velocity2D{.x = run, .y = kGrounded ? 0 : wanted.y - (20.0F / 60)};
        this->run(1);
    }

    /// A tiles body naming tilemap `tilemap`, with its map's top-left at
    /// the origin.
    world::EntityHandle tiles(std::uint64_t tilemap, const Body2D& made) {
        const world::EntityHandle kEntity = body(made, {});
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Tiles2D>(), Tiles2D{.tilemap = tilemap}).has_value());
        return kEntity;
    }

    Character2D& character(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Character2D>());
    }

    void run(int ticks, const diagnostics::Emitter& emitter = {}) {
        for (int index = 0; index < ticks; ++index) {
            RAWFRAME_EXPECT(schedule->runTick(world, tick, *world::TickRate::of(60), emitter).has_value());
        }
    }

    Pose2D& pose(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Pose2D>());
    }
    Velocity2D& velocity(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Velocity2D>());
    }
    Contact2D& contact(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Contact2D>());
    }
};

inline constexpr Body2D kGround{.motion = static_cast<std::uint8_t>(Motion::Static),
                                .shape = static_cast<std::uint8_t>(Shape::Box),
                                .width = 10,
                                .height = 0.5F,
                                .friction = 0.6F};

inline constexpr Body2D kCrate{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                               .shape = static_cast<std::uint8_t>(Shape::Box),
                               .width = 0.5F,
                               .height = 0.5F,
                               .density = 1,
                               .friction = 0.6F};

inline constexpr Body2D kBall{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                              .shape = static_cast<std::uint8_t>(Shape::Circle),
                              .width = 0.25F,
                              .density = 1,
                              .friction = 0.3F,
                              .restitution = 0.5F};

} // namespace rawframe::physics2d_fixture
