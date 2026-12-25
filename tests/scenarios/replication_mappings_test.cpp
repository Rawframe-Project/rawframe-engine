// The mappings a connection holds, over loopback: a join in view of many
// entities is declared over several publishes within the count a publish
// declares, and a mass removal retired within the mapping budget; while a
// retirement waits, its entity is sent nothing, named by nothing, and
// declared anew only once it went.
//
// What was declared together retires as one run of IDs, a few bytes
// whatever its length, so a removal that reaches the budget here is
// scattered: every other prop, each its own run.

#include "replication_scenario.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <random>
#include <span>
#include <vector>

using namespace rawframe;
using namespace rawframe::scenario;

namespace {

/// Interest within 10, held to 12.
world_replication::InterestSettings nearby() {
    return world_replication::InterestSettings{
        .position = Position::kComponentTypeId,
        .axes = {{offsetof(Position, x), WireKind::F32}, {offsetof(Position, y), WireKind::F32}},
        .radius = 10,
        .leaveRadius = 12};
}

/// Room for one retirement frame of about two dozen scattered runs.
constexpr std::size_t kBudget = 64;

struct Reaches final : world_replication::InterestReach {
    std::map<world::EntityHandle, double> held;
    std::uint64_t set = 0;

    double reach(world::EntityHandle entity) const noexcept override {
        const auto kFound = held.find(entity);
        return kFound != held.end() ? kFound->second : 0;
    }
    std::uint64_t version() const noexcept override {
        return set;
    }
};

struct Districts final : world_replication::StreamedUnits {
    std::vector<world_replication::StreamedUnit> held;
    std::uint64_t set = 0;

    std::span<const world_replication::StreamedUnit> units() const noexcept override {
        return held;
    }
    std::uint64_t version() const noexcept override {
        return set;
    }
};

/// What the server of a random World under interest sends in it. Things far
/// out of reach rest there, or with `restless` move in every tick: so many
/// that a connection asks about everything each time, and not only about what
/// may have come nearer or gone farther.
std::uint64_t sentIn(std::uint32_t seed, bool restless) {
    std::mt19937 random{seed};
    const auto kUpTo = [&random](std::size_t most) {
        return static_cast<std::uint32_t>(random() % most);
    };
    // Far out a position is as coarse as a sixteenth.
    const float kMiddle = seed % 5 == 0 ? 1.0e6F : 0.0F;
    const auto kSomewhere = [&] {
        return Position{kMiddle + (static_cast<float>(kUpTo(8000)) / 100) - 40,
                        (static_cast<float>(kUpTo(8000)) / 100) - 40};
    };
    Reaches reaches;
    Districts districts;
    std::uint64_t digest = 14695981039346656037U;
    const double kRadius = 10 + kUpTo(20);
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(kUpTo(60)),
                       .datagramLossPerMillion = kUpTo(150'000),
                       .seed = seed},
                      {.statePeriod = 1 + kUpTo(3),
                       .stateBytesPerPublish = 200 + kUpTo(1500),
                       .mappingBytesPerPublish = kBudget + kUpTo(100),
                       .mappingsPerPublish = 5 + kUpTo(200),
                       .maximumMapped = 20 + kUpTo(400),
                       .digest = &digest,
                       .interest = world_replication::InterestSettings{.position = Position::kComponentTypeId,
                                                                       .axes = {{offsetof(Position, x), WireKind::F32},
                                                                                {offsetof(Position, y), WireKind::F32}},
                                                                       .radius = kRadius,
                                                                       .leaveRadius = kRadius * 1.2},
                       .units = seed % 3 == 0 ? &districts : nullptr,
                       .reach = seed % 2 == 0 ? &reaches : nullptr}};
    world::World& world = scenario.serverWorld;
    const auto kPosition = *scenario.schema->key<Position>();
    std::vector<world::EntityHandle> afar;
    for (int index = 0; index < 400; ++index) {
        afar.push_back(*world.create());
        static_cast<void>(world.insert(afar.back(), kPosition, Position{kMiddle + 5000, static_cast<float>(index)}));
    }
    std::vector<world::EntityHandle> things;
    std::vector<world::EntityHandle> gone;
    const auto kMake = [&] {
        things.push_back(*world.create());
        if (kUpTo(10) != 0) {
            static_cast<void>(world.insert(things.back(), kPosition, kSomewhere()));
        }
        if (kUpTo(3) == 0) {
            const world::EntityHandle kTarget = things[kUpTo(things.size())];
            static_cast<void>(world.insert(things.back(), *scenario.schema->key<Aim>(), Aim{.target = kTarget}));
        }
    };
    const std::uint32_t kThings = 100 + kUpTo(300);
    while (things.size() < kThings) {
        kMake();
    }
    for (int step = 0; step < 150; ++step) {
        // Most ticks nothing but the player moves.
        for (std::uint32_t change = kUpTo(4) == 0 ? kUpTo(8) : 0; change > 0 && !things.empty(); --change) {
            const std::uint32_t kPick = kUpTo(things.size());
            const world::EntityHandle kThing = things[kPick];
            switch (kUpTo(8)) {
            case 0:
                kMake();
                break;
            case 1:
                static_cast<void>(world.destroy(kThing));
                things.erase(things.begin() + kPick);
                gone.push_back(kThing);
                break;
            case 2:
                static_cast<void>(world.remove(kThing, kPosition));
                break;
            case 3:
            case 4:
                static_cast<void>(world.insert(kThing, kPosition, kSomewhere()));
                break;
            case 5:
                // Now and then all of the World, or more than can be squared.
                reaches.held[kThing] = kUpTo(12) != 0  ? kUpTo(25)
                                       : kUpTo(2) == 0 ? 1.0e200
                                                       : std::numeric_limits<double>::infinity();
                ++reaches.set;
                break;
            case 6:
                static_cast<void>(
                    world.insert(kThing, kPosition, Position{0, std::numeric_limits<float>::quiet_NaN()}));
                break;
            default:
                if (kUpTo(4) != 0) {
                    break;
                }
                districts.held.assign(1 + kUpTo(3), {});
                for (std::size_t at = 0; at < things.size(); at += 1 + kUpTo(12)) {
                    districts.held[kUpTo(districts.held.size())].entities.push_back(things[at]);
                }
                // Some still name what went.
                for (std::size_t at = 0; at < gone.size(); at += 1 + kUpTo(6)) {
                    districts.held[kUpTo(districts.held.size())].entities.push_back(gone[at]);
                }
                ++districts.set;
            }
        }
        // The player steps, is moved far, or is for a while in no place.
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        const Position* const kAt = kPlayer.isNull() ? nullptr : world.get(kPlayer, kPosition);
        if (!kPlayer.isNull()) {
            switch (kAt == nullptr || std::isnan(kAt->x) ? kUpTo(4) : kUpTo(60)) {
            case 0:
                static_cast<void>(world.insert(kPlayer, kPosition, kSomewhere()));
                break;
            case 1:
                static_cast<void>(world.remove(kPlayer, kPosition));
                break;
            case 2:
                static_cast<void>(
                    world.insert(kPlayer, kPosition, Position{std::numeric_limits<float>::quiet_NaN(), 0}));
                break;
            default:
                break;
            }
        }
        for (const world::EntityHandle kFar : restless ? std::span{afar} : std::span<world::EntityHandle>{}) {
            world.get(kFar, kPosition)->x += 1;
        }
        scenario.step(Steer{static_cast<float>(kUpTo(3)) * 0.4F, 0.1F});
    }
    return digest;
}

} // namespace

RAWFRAME_TEST(AJoinDeclaresItsEntitiesWithinTheCountAPublishDeclares) {
    // A hundred props in view and a dozen declarations a publish: the join
    // declares them over several publishes, none of which tells the client
    // to make more than a dozen, and the client ends up mirroring every one.
    Scenario scenario{{}, {.mappingsPerPublish = 12}};
    const auto kPosition = *scenario.schema->key<Position>();
    for (int index = 0; index < 100; ++index) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(kProp, kPosition, Position{static_cast<float>(index), 0}).has_value());
    }
    int declaring = 0;
    for (int step = 0; step < 60; ++step) {
        const std::size_t kBefore = scenario.clientWorld.entityCount();
        scenario.step(Steer{});
        const std::size_t kMade = scenario.clientWorld.entityCount() - kBefore;
        RAWFRAME_EXPECT(kMade <= 12);
        declaring += kMade > 0 ? 1 : 0;
    }
    RAWFRAME_EXPECT(declaring >= 8);
    RAWFRAME_EXPECT(scenario.mirrored() == 101);
    RAWFRAME_EXPECT(scenario.othersAt().size() == 100);
}

RAWFRAME_TEST(AMassRemovalRetiresItsMappingsWithinTheMappingBudget) {
    // Two hundred props mirrored, then every other one destroyed in one
    // tick: their retirements go over several publishes, none of which
    // sends the connection more mapping bytes than the budget, and the
    // client ends up holding its player, the hundred left and a turret.
    // The turret aims at the last prop destroyed, whose retirement waits
    // longest: from the removal on, the client sees it aim at nothing, not
    // at the prop it still holds.
    Scenario scenario{{}, {.mappingBytesPerPublish = kBudget}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kAim = *scenario.schema->key<Aim>();
    std::vector<world::EntityHandle> props;
    for (int index = 0; index < 200; ++index) {
        props.push_back(*scenario.serverWorld.create());
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(props.back(), kPosition, Position{static_cast<float>(index), 0}).has_value());
    }
    const world::EntityHandle kTurret = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kTurret, kPosition, Position{-1, 0}).has_value());
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kTurret, kAim, Aim{.target = props[198], .range = 5}).has_value());
    const auto kAimed = [&] {
        world::EntityHandle target;
        auto query = world::Query<world::Read<Aim>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&target](world::EntityHandle, const Aim& aim) {
            target = aim.target;
        });
        return target;
    };
    for (int step = 0; step < 120 && (scenario.mirrored() != 202 || kAimed().isNull()); ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 202);
    RAWFRAME_EXPECT(!kAimed().isNull());
    for (std::size_t index = 0; index < props.size(); index += 2) {
        RAWFRAME_EXPECT(scenario.serverWorld.destroy(props[index]).has_value());
    }
    int retiring = 0;
    for (int step = 0; step < 60; ++step) {
        const std::uint64_t kBefore = scenario.serverTransport->statistics().streamBytesSent;
        scenario.step(Steer{});
        const std::uint64_t kSent = scenario.serverTransport->statistics().streamBytesSent - kBefore;
        RAWFRAME_EXPECT(kSent <= kBudget);
        retiring += kSent > 0 ? 1 : 0;
        if (step == 1) {
            RAWFRAME_EXPECT(scenario.mirrored() > 102);
            RAWFRAME_EXPECT(kAimed().isNull());
        }
    }
    RAWFRAME_EXPECT(retiring >= 3);
    RAWFRAME_EXPECT(scenario.mirrored() == 102);
    RAWFRAME_EXPECT(kAimed().isNull());
}

RAWFRAME_TEST(WhatComesBackWhileItsRetirementWaitsIsDeclaredOnceItWent) {
    // Two hundred props near the player, every other one on either side of
    // it. The player steps away from one side and straight back: most of
    // that side's props are still retiring when they are in interest
    // again, and each is declared anew only once its retirement went, so
    // the client never holds one twice and ends up mirroring each once.
    // Whether retired or still retiring, each counts as seen until it left
    // alone.
    Scenario scenario{{}, {.mappingBytesPerPublish = kBudget, .interest = nearby()}};
    const auto kPosition = *scenario.schema->key<Position>();
    std::vector<world::EntityHandle> leaving;
    for (int index = 0; index < 200; ++index) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(kProp, kPosition, Position{index % 2 == 0 ? 5.0F : -5.0F, 0}).has_value());
        if (index % 2 == 0) {
            leaving.push_back(kProp);
        }
    }
    const auto kPlaceAt = [&](float x, int steps) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        if (!kPlayer.isNull()) {
            *scenario.serverWorld.get(kPlayer, kPosition) = Position{x, 0};
        }
        for (int step = 0; step < steps; ++step) {
            scenario.step(Steer{});
            RAWFRAME_EXPECT(scenario.mirrored() <= 201);
        }
    };
    kPlaceAt(0, 60);
    kPlaceAt(0, 60);
    RAWFRAME_EXPECT(scenario.othersAt().size() == 200);
    const std::uint64_t kInView = scenario.tick.value - 1;
    kPlaceAt(-10, 2);
    RAWFRAME_EXPECT(scenario.mirrored() > 101);
    for (const world::EntityHandle kProp : leaving) {
        RAWFRAME_EXPECT(scenario.server->sentSince(1, kProp, kInView).has_value());
        RAWFRAME_EXPECT(!scenario.server->sentSince(1, kProp, scenario.tick.value).has_value());
    }
    kPlaceAt(0, 120);
    RAWFRAME_EXPECT(!scenario.client->ended());
    RAWFRAME_EXPECT(scenario.othersAt().size() == 200);
    RAWFRAME_EXPECT(scenario.server->statistics().interestLeft == 100);
}

RAWFRAME_TEST(AnEntityNamedByARetiringMappingIsNoEntityToTheServer) {
    // A player aims at a prop, naming it by the client's mapping for it,
    // and then steps away from the hundred props on that side at once.
    // While the prop's retirement waits the client still holds it and
    // keeps aiming at it, but the server reads that as aiming at nothing,
    // as it would once retired: what a client names is never an entity
    // out of its interest.
    Scenario scenario{{}, {.mappingBytesPerPublish = kBudget, .interest = nearby(), .aiming = true}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kAim = *scenario.schema->key<Aim>();
    // The last prop on the far side is retired last, and stands furthest
    // along.
    world::EntityHandle last;
    for (int index = 0; index < 200; ++index) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        const float kX = index % 2 == 0 ? 5 + (static_cast<float>(index) / 1000) : -5.0F;
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kPosition, Position{kX, 0}).has_value());
        last = index % 2 == 0 ? kProp : last;
    }
    const auto kMirrorOfLast = [&] {
        world::EntityHandle found;
        float furthest = 0;
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity != scenario.client->owned() && position.x > furthest) {
                furthest = position.x;
                found = entity;
            }
        });
        return found;
    };
    const auto kAimedAt = [&] {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        const Aim* const kAimed = kPlayer.isNull() ? nullptr : scenario.serverWorld.get(kPlayer, kAim);
        return kAimed != nullptr ? kAimed->target : world::EntityHandle{};
    };
    const auto kPlaceAt = [&](float x, int steps) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        if (!kPlayer.isNull()) {
            *scenario.serverWorld.get(kPlayer, kPosition) = Position{x, 0};
        }
        for (int step = 0; step < steps; ++step) {
            scenario.step(Aim{.target = kMirrorOfLast(), .range = 1});
        }
    };
    kPlaceAt(0, 120);
    RAWFRAME_EXPECT(scenario.othersAt().size() == 200);
    RAWFRAME_EXPECT(kAimedAt() == last);
    const world::EntityHandle kMirror = kMirrorOfLast();
    kPlaceAt(-10, 2);
    RAWFRAME_EXPECT(scenario.clientWorld.alive(kMirror));
    RAWFRAME_EXPECT(kMirrorOfLast() == kMirror);
    RAWFRAME_EXPECT(kAimedAt().isNull());
}

RAWFRAME_TEST(AnAcknowledgementOfWhatWasNotDeclaredInTurnStrikes) {
    // A client acknowledges each declaration whole and in turn. One that
    // claims more, every ID at once or a declaration a second time, is
    // struck, and the server walks nothing for it.
    Scenario scenario{{}};
    const auto kPosition = *scenario.schema->key<Position>();
    for (int index = 0; index < 100; ++index) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(kProp, kPosition, Position{static_cast<float>(index), 0}).has_value());
    }
    for (int step = 0; step < 60; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 101 && scenario.server->statistics().strikes == 0);
    const std::uint64_t kEpoch =
        scenario.client->accept().has_value() ? scenario.client->accept()->replicationEpoch : 0;
    const auto kAcknowledge = [&](std::uint32_t first, std::uint32_t count) {
        std::array<std::byte, 32> bytes{};
        network::Writer writer{bytes};
        RAWFRAME_EXPECT(
            world_replication::encodeMappingDeclaration(
                writer,
                {.replicationEpoch = kEpoch, .run = {.first = world_replication::NetEntityId{first}, .count = count}})
                .has_value());
        static_cast<void>(scenario.clientSessions->sendFrame(
            network::ConnectionId{1}, network::ControlFrame::MappingAck, writer.written()));
        for (int step = 0; step < 5; ++step) {
            scenario.step(Steer{});
        }
    };
    kAcknowledge(1, 4'000'000'000U);
    RAWFRAME_EXPECT(scenario.server->statistics().strikes == 1);
    kAcknowledge(1, 101);
    RAWFRAME_EXPECT(scenario.server->statistics().strikes == 2);
    RAWFRAME_EXPECT(scenario.firstPlayerPosition() != nullptr && scenario.mirrored() == 101);
}

RAWFRAME_TEST(AServerMayRetireTheLastIdThereIs) {
    // Beside a prop that is shown between its states and a player shown between
    // its ticks, whose values both stay.
    Scenario scenario{{}, {.predicting = true, .interpolating = true, .blending = true}};
    const world::EntityHandle kProp = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, *scenario.schema->key<Position>(), Position{7, 0}).has_value());
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.clientWorld.entityCount() == 2 && scenario.client->accept().has_value());
    const std::uint64_t kEpoch = scenario.client->accept()->replicationEpoch;
    const world_replication::MappingRun kLast{
        .first = world_replication::NetEntityId{std::numeric_limits<std::uint32_t>::max()}, .count = 1};
    std::array<std::byte, 32> bytes{};
    network::Writer declaration{bytes};
    RAWFRAME_EXPECT(world_replication::encodeMappingDeclaration(declaration, {.replicationEpoch = kEpoch, .run = kLast})
                        .has_value());
    static_cast<void>(scenario.serverSessions->sendFrame(
        network::ConnectionId{1}, network::ControlFrame::MappingDeclare, declaration.written()));
    scenario.step(Steer{});
    RAWFRAME_EXPECT(scenario.clientWorld.entityCount() == 3);
    network::Writer retirement{bytes};
    RAWFRAME_EXPECT(
        world_replication::encodeMappingRetirement(retirement, {.replicationEpoch = kEpoch, .runs = {kLast}})
            .has_value());
    static_cast<void>(scenario.serverSessions->sendFrame(
        network::ConnectionId{1}, network::ControlFrame::MappingRetire, retirement.written()));
    scenario.step(Steer{});
    RAWFRAME_EXPECT(scenario.clientWorld.entityCount() == 2 && scenario.client->admitted());
    RAWFRAME_EXPECT(scenario.othersAt() == std::vector<float>{7});
}

RAWFRAME_TEST(WhatIsNotAskedAgainWouldHaveAnsweredTheSame) {
    // A connection asks of a thing at rest only once its player has come far
    // enough to change the answer. Every byte is what it is when it asks about
    // everything in every publish.
    for (std::uint32_t seed = 1; seed <= 60; ++seed) {
        const std::uint64_t kSent = sentIn(seed, false);
        if (kSent != sentIn(seed, true)) {
            std::printf("  in World %u\n", seed);
            RAWFRAME_EXPECT(false);
        }
    }
}
