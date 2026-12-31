// The physics' part of a checkpoint: a World restored steps on by the same
// bits as the one it was taken of, and one set up otherwise starts from the
// bodies' components.

#include "busy.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <span>

using namespace rawframe;
using namespace rawframe::physics3d_busy;

namespace {

/// The parts left aside.
std::vector<std::string_view> restore(std::span<const std::byte> taken, Busy& into) {
    world_snapshot::StatePart* const kPart = into.physics.get();
    auto facts = world_snapshot::restore(taken, projection(), {}, {}, into.world, std::span{&kPart, 1});
    RAWFRAME_EXPECT(facts.has_value());
    into.tick = facts.has_value() ? facts->tick : world::TickIndex{};
    return facts.has_value() ? facts->leftAside : std::vector<std::string_view>{};
}

} // namespace

RAWFRAME_TEST(ARestoredWorldStepsAsTheOneItWasTakenOf) {
    Busy first;
    first.fill();
    const std::vector<std::byte> kTaken = first.capture();
    Busy second;
    RAWFRAME_EXPECT(restore(kTaken, second).empty());
    // What was just restored is what was taken, the library's bytes and all.
    RAWFRAME_EXPECT(second.capture() == kTaken);
    first.run(1);
    second.run(1);
    RAWFRAME_EXPECT(second.capture() == first.capture());
    first.run(120);
    second.run(120);
    RAWFRAME_EXPECT(second.physics->digest() == first.physics->digest() && second.capture() == first.capture());

    // Who went into what in the last step, which no component holds whole.
    Busy entered;
    const world::EntityHandle kZone = entered.body({.motion = static_cast<std::uint8_t>(Motion::Static),
                                                    .shape = static_cast<std::uint8_t>(Shape::Box),
                                                    .sensor = true,
                                                    .width = 2,
                                                    .height = 2,
                                                    .depth = 2},
                                                   {});
    const world::EntityHandle kIn =
        entered.body({.motion = static_cast<std::uint8_t>(Motion::Dynamic), .width = 0.25F, .density = 1}, {});
    entered.run(1);
    Busy again;
    RAWFRAME_EXPECT(restore(entered.capture(), again).empty() && again.capture() == entered.capture());
    RAWFRAME_EXPECT(entered.physics->entered(kZone, 0) == kIn && again.physics->entered(kZone, 0) == kIn);

    // Another gravity: the state is left aside, and every body made anew.
    Physics3DSettings light = settings();
    light.gravityY = -2;
    Busy third{light};
    RAWFRAME_EXPECT(restore(kTaken, third) == std::vector<std::string_view>{"rawframe.physics3d"});
    third.run(1);
    RAWFRAME_EXPECT(third.physics->statistics().bodiesMade == 25 && third.physics->statistics().bodiesRefused == 0);
}

RAWFRAME_TEST(ARestoredWorldLetsGoOfTheFirstBody) {
    // Gone since the step, with nothing before it to take its turn after, out
    // of a sensor, and with a joint to one that is there, whose room another
    // waits for.
    Physics3DSettings narrow = settings();
    narrow.jointCapacity = 1;
    Busy first{narrow};
    const Body3D kBall{.motion = static_cast<std::uint8_t>(Motion::Dynamic), .width = 0.5F, .density = 1};
    const world::EntityHandle kGone = first.body(kBall, {});
    const world::EntityHandle kThere = first.body(kBall, {.x = 2});
    const world::EntityHandle kFar = first.body(kBall, {.x = 4});
    const world::EntityHandle kZone =
        first.body({.motion = static_cast<std::uint8_t>(Motion::Static), .sensor = true, .width = 0.8F}, {});
    const world::EntityHandle kWaiting = *first.world.create();
    first.give(*first.world.create(), Joint3D{.a = kGone, .b = kThere, .anchorBX = -2});
    first.run(5);
    first.give(kWaiting, Joint3D{.a = kThere, .b = kFar, .anchorBX = -2});
    first.run(1);
    must(first.world.destroy(kGone).has_value());
    Busy second{narrow};
    RAWFRAME_EXPECT(restore(first.capture(), second).empty());
    first.run(1);
    second.run(1);
    RAWFRAME_EXPECT(first.world.get(kZone, *first.schema->key<Contact3D>())->exited == 1);
    RAWFRAME_EXPECT(second.capture() == first.capture());
    first.run(1);
    second.run(1);
    RAWFRAME_EXPECT(second.capture() == first.capture() && first.physics->statistics().jointsMade == 2);
}

RAWFRAME_TEST(ARestoredWorldMakesAWheelWhenTheOneThatRanDoes) {
    // Its axle lies along the strut until the ball has turned by a quarter.
    Busy first;
    first.mayRefuse = true;
    const Body3D kBall{.motion = static_cast<std::uint8_t>(Motion::Dynamic), .width = 0.5F, .density = 1};
    const world::EntityHandle kStrut = first.body(kBall, {});
    const world::EntityHandle kWheel = first.body(kBall, {.x = 2});
    first.world.get(kWheel, *first.schema->key<Velocity3D>())->angularZ = 1.5F;
    first.give(*first.world.create(),
               Joint3D{.a = kStrut,
                       .b = kWheel,
                       .axisAX = 1,
                       .axisBX = 1,
                       .kind = static_cast<std::uint8_t>(physics::JointKind::Wheel)});
    first.run(30);
    Busy second;
    second.mayRefuse = true;
    RAWFRAME_EXPECT(restore(first.capture(), second).empty() && first.physics->statistics().jointsMade == 0);
    first.run(60);
    second.run(60);
    RAWFRAME_EXPECT(second.capture() == first.capture() && first.physics->statistics().jointsMade == 1);
}

RAWFRAME_TEST(AStateOfAnotherBodyThanItsComponentMakesIsRefused) {
    // One character, of a class that triggers, so with two shapes.
    Busy first;
    const world::EntityHandle kHeroEntity = first.hero({});
    first.run(3);
    const std::vector<std::byte> kTaken = first.capture();
    const world_snapshot::PartWriter::Places kPlaces = {{kHeroEntity, 1}};
    world_snapshot::PartWriter writer{kPlaces};
    must(first.physics->capturePart(first.world, writer).has_value());
    // The second shape's id, past the library's and the setup's names and what
    // the body's record begins with.
    const std::span<std::byte> kTwin = std::span{writer.data()}.subspan(76 + 41, 8);
    RAWFRAME_EXPECT(!std::ranges::all_of(kTwin, [](std::byte each) {
        return each == std::byte{0};
    }));
    const auto kTakes = [&](const auto& change) {
        Busy into;
        must(world_snapshot::restore(kTaken, projection(), {}, {}, into.world).has_value());
        const std::array<world::EntityHandle, 1> kHandles = {into.world.archetypes().back()->entities().front()};
        change(*into.world.get(kHandles[0], *into.schema->key<Body3D>()));
        world_snapshot::PartReader reader{writer.data(), kHandles};
        return into.physics->restorePart(into.world, reader).has_value();
    };
    RAWFRAME_EXPECT(kTakes([](Body3D&) {}));
    // Another kind of shape, and one shape too many for a class that does not
    // trigger.
    RAWFRAME_EXPECT(!kTakes([](Body3D& body) {
        body.shape = static_cast<std::uint8_t>(Shape::Box);
        body.depth = 1;
    }));
    const auto kPlain = [](Body3D& body) {
        body.collisionClass = 1;
    };
    RAWFRAME_EXPECT(!kTakes(kPlain));
    // Nor is one that the state does not name, or a class that the collision
    // document does not have.
    std::ranges::fill(kTwin, std::byte{0});
    RAWFRAME_EXPECT(!kTakes(kPlain));
    RAWFRAME_EXPECT(!kTakes([](Body3D& body) {
        body.collisionClass = 99;
    }));
}
