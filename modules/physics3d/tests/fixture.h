#pragma once

// What the 3D physics' tests share: a World with it, ticked, and the bodies
// most of them are about.

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/physics/ground.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/test/test.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"

#include <memory>
#include <optional>
#include <vector>

namespace rawframe::physics3d_fixture {

using namespace physics3d;
using physics::Motion;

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
        .add<world::Jumps>()
        .add<Force3D>()
        .add<Align3D>()
        .add<AirDrag3D>();
    return *builder.freeze();
}

/// A World with 3D physics, ticked at 60 Hz.
struct Scene {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<Physics3D> physics;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;

    explicit Scene(const Physics3DSettings& settings = {}, const execution::Helpers& helpers = {}) {
        physics = *Physics3D::create(settings, helpers);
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

    world::EntityHandle body(const Body3D& body, const Pose3D& pose, const Velocity3D& velocity = {}) {
        const world::EntityHandle kEntity = *world.create();
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Body3D>(), body).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Pose3D>(), pose).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Velocity3D>(), velocity).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Impulse3D>(), Impulse3D{}).has_value());
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Contact3D>(), Contact3D{}).has_value());
        return kEntity;
    }

    world::EntityHandle character(const Pose3D& pose, float snap = 0) {
        return character(pose, Character3D{.groundNormal = 0.7F, .snap = snap});
    }

    world::EntityHandle character(const Pose3D& pose, const Character3D& controlled) {
        const world::EntityHandle kEntity = body(Body3D{.motion = static_cast<std::uint8_t>(Motion::Kinematic),
                                                        .shape = static_cast<std::uint8_t>(Shape::Capsule),
                                                        .fixedRotation = true,
                                                        .width = 0.3F,
                                                        .height = 0.4F},
                                                 pose);
        RAWFRAME_EXPECT(world.insert(kEntity, *schema->key<Character3D>(), controlled).has_value());
        return kEntity;
    }

    /// A platformer's gameplay for one tick: run at `run` meters a second
    /// along x, and fall under gravity unless on ground.
    void walk(world::EntityHandle entity, float run) {
        Velocity3D& wanted = velocity(entity);
        const bool kGrounded = characterOf(entity).ground == static_cast<std::uint8_t>(physics::Ground::Grounded);
        wanted = Velocity3D{.x = run, .y = kGrounded ? 0 : wanted.y - (20.0F / 60)};
        this->run(1);
    }

    Character3D& characterOf(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Character3D>());
    }

    void run(int ticks, const diagnostics::Emitter& emitter = {}) {
        for (int index = 0; index < ticks; ++index) {
            RAWFRAME_EXPECT(schedule->runTick(world, tick, *world::TickRate::of(60), emitter).has_value());
        }
    }

    Pose3D& pose(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Pose3D>());
    }
    Velocity3D& velocity(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Velocity3D>());
    }
    Impulse3D& impulse(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Impulse3D>());
    }
    Contact3D& contact(world::EntityHandle entity) {
        return *world.get(entity, *schema->key<Contact3D>());
    }
};

inline constexpr Body3D kGround{.motion = static_cast<std::uint8_t>(Motion::Static),
                                .shape = static_cast<std::uint8_t>(Shape::Box),
                                .width = 10,
                                .height = 0.5F,
                                .depth = 10,
                                .friction = 0.6F};

inline constexpr Body3D kCrate{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                               .shape = static_cast<std::uint8_t>(Shape::Box),
                               .width = 0.5F,
                               .height = 0.5F,
                               .depth = 0.5F,
                               .density = 1,
                               .friction = 0.6F};

inline constexpr Body3D kBall{.motion = static_cast<std::uint8_t>(Motion::Dynamic),
                              .shape = static_cast<std::uint8_t>(Shape::Sphere),
                              .width = 0.25F,
                              .density = 1,
                              .friction = 0.3F,
                              .restitution = 0.2F};

} // namespace rawframe::physics3d_fixture
