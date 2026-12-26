// A server World and a client World over loopback: the client is admitted,
// gets a player, mirrors every replicated entity, drives its player with
// input, and sees exactly the server's committed values, late but never wrong,
// through loss and reordering, and only what is in its interest.

#include "rawframe/world/column_query.h"
#include "rawframe/world_replication/input_clock.h"
#include "replication_scenario.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <span>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scenario;

RAWFRAME_TEST(AClientMirrorsTheServerAndDrivesItsPlayer) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    // Three things in the World besides players.
    const auto kPosition = *scenario.schema->key<Position>();
    std::vector<world::EntityHandle> props;
    for (int index = 0; index < 3; ++index) {
        props.push_back(*scenario.serverWorld.create());
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(props.back(), kPosition, Position{static_cast<float>(index * 10), 0})
                .has_value());
    }
    for (int step = 0; step < 40; ++step) {
        scenario.step(Steer{1, 0.5F});
    }
    const std::uint64_t kSentBefore = scenario.server->statistics().recordsSent;
    const std::uint64_t kLookedBefore = scenario.server->statistics().valuesLookedAt;
    for (int step = 0; step < 20; ++step) {
        scenario.step(Steer{1, 0.5F});
    }
    RAWFRAME_EXPECT(scenario.client->admitted());
    RAWFRAME_EXPECT(scenario.mirrored() == 4);
    const world::EntityHandle kOwned = scenario.client->owned();
    RAWFRAME_EXPECT(!kOwned.isNull());
    const Position* mirror = scenario.clientWorld.get(kOwned, kPosition);
    RAWFRAME_EXPECT(mirror != nullptr && mirror->x > 10);
    // The mirror is exactly what the server committed at the tick it says.
    const auto kCommitted = scenario.history.find(scenario.client->serverTick());
    RAWFRAME_EXPECT(kCommitted != scenario.history.end() && mirror != nullptr && kCommitted->second.x == mirror->x &&
                    kCommitted->second.y == mirror->y);
    // Pacing puts the client's input ahead of consumption within a few ticks
    // of admission, and from then on every tick consumes a real command.
    RAWFRAME_EXPECT(scenario.server->statistics().inputsConsumed > 40);
    // Props that never move are sent until acknowledged, then left out,
    // and not looked at again: in the last twenty ticks only the
    // moving player was sent, and only the player's two values looked at.
    RAWFRAME_EXPECT(scenario.server->statistics().recordsHeld >= 3);
    const std::uint64_t kSentSince = scenario.server->statistics().recordsSent - kSentBefore;
    RAWFRAME_EXPECT(kSentSince >= 10 && kSentSince <= 20);
    RAWFRAME_EXPECT(scenario.server->statistics().valuesLookedAt - kLookedBefore <= 40);
    // Its one connection, counted alone, is the whole: its player,
    // the four entities it is told of, and every record and window.
    const auto kEach = scenario.server->connectionTraffic();
    const auto kTotals = scenario.server->statistics();
    RAWFRAME_EXPECT(kEach.size() == 1 && kEach[0].mapped == 4 && !kEach[0].player.isNull());
    RAWFRAME_EXPECT(!kEach.empty() && kEach[0].recordsSent == kTotals.recordsSent &&
                    kEach[0].stateBytes == kTotals.stateBytes && kEach[0].stateDatagrams == kTotals.stateDatagrams &&
                    kEach[0].inputWindows == kTotals.inputWindows && kEach[0].inputBytes == kTotals.inputBytes &&
                    kEach[0].divergences == 0);

    // What a picture shows in their stead is gone before the client foresees a
    // tick and before it hears: these rest, so nobody would send them again.
    const std::vector<float> kStand = scenario.othersAt();
    const auto kShowElsewhere = [&] {
        const Position kElsewhere{.x = 77, .y = 7};
        auto shown = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        std::vector<world::EntityHandle> all;
        shown->forEach(scenario.clientWorld, [&all](world::EntityHandle entity, const Position&) {
            all.push_back(entity);
        });
        for (const world::EntityHandle kShown : all) {
            scenario.client->instead().show(
                scenario.clientWorld, kShown, kPosition.id, std::as_bytes(std::span{&kElsewhere, 1}));
        }
        return scenario.othersAt() == std::vector<float>(3, 77);
    };
    const Steer kStill{};
    RAWFRAME_EXPECT(kStand == (std::vector<float>{0, 10, 20}) && kShowElsewhere());
    RAWFRAME_EXPECT(scenario.client->submitInput(std::as_bytes(std::span{&kStill, 1})).has_value());
    RAWFRAME_EXPECT(scenario.othersAt() == kStand && kShowElsewhere());
    scenario.client->pump();
    RAWFRAME_EXPECT(scenario.othersAt() == kStand);

    // A prop destroyed on the server is retired on the client.
    RAWFRAME_EXPECT(scenario.serverWorld.destroy(props[1]).has_value());
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 3);

    // One made later enters, and one made as another is destroyed, in its
    // slot, takes its place: what a connection holds follows what came and
    // went since its last turn.
    const world::EntityHandle kLater = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kLater, kPosition, Position{40, 0}).has_value());
    RAWFRAME_EXPECT(scenario.serverWorld.destroy(props[2]).has_value());
    const world::EntityHandle kInstead = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(kInstead.slot == props[2].slot);
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kInstead, kPosition, Position{50, 0}).has_value());
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 4);
    std::vector<float> places;
    auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
    query->forEach(scenario.clientWorld, [&places](world::EntityHandle, const Position& at) {
        places.push_back(at.x);
    });
    RAWFRAME_EXPECT(std::ranges::contains(places, 40.0F) && std::ranges::contains(places, 50.0F) &&
                    !std::ranges::contains(places, 20.0F));

    // Two gone in one turn are both retired, the rest kept.
    RAWFRAME_EXPECT(scenario.serverWorld.destroy(props[0]).has_value());
    RAWFRAME_EXPECT(scenario.serverWorld.destroy(kLater).has_value());
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 2);
    places.clear();
    query->forEach(scenario.clientWorld, [&places](world::EntityHandle, const Position& at) {
        places.push_back(at.x);
    });
    RAWFRAME_EXPECT(std::ranges::contains(places, 50.0F) && !std::ranges::contains(places, 40.0F) &&
                    !std::ranges::contains(places, 0.0F));
}

RAWFRAME_TEST(AComponentKeptToItsHolderReachesNoOtherConnection) {
    // The input is replicated, so the
    // client hears its own; kept to its holder, another entity's is never
    // sent, though the entity and its other values are, where without
    // `own` it is.
    for (const bool kKept : {true, false}) {
        Scenario scenario{
            {.latency = MonotonicDuration::fromMilliseconds(20)},
            {.own = kKept ? std::vector{Steer::kComponentTypeId} : std::vector<schema::ComponentTypeId>{}}};
        const auto kPosition = *scenario.schema->key<Position>();
        const auto kSteer = *scenario.schema->key<Steer>();
        const world::EntityHandle kAnother = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kAnother, kPosition, Position{5, 0}).has_value() &&
                        scenario.serverWorld.insert(kAnother, kSteer, Steer{0.25F, 0.75F}).has_value());
        for (int step = 0; step < 60; ++step) {
            scenario.step(Steer{1, 0.5F});
        }
        RAWFRAME_EXPECT(scenario.client->admitted() && scenario.mirrored() == 2);
        const Steer* own = scenario.clientWorld.get(scenario.client->owned(), kSteer);
        RAWFRAME_EXPECT(own != nullptr && own->dx == 1 && own->dy == 0.5F);
        std::size_t others = 0;
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity == scenario.client->owned()) {
                return;
            }
            ++others;
            const Steer* heard = scenario.clientWorld.get(entity, kSteer);
            // Its position is heard either way, moving as it steers.
            RAWFRAME_EXPECT(position.x > 5);
            RAWFRAME_EXPECT(kKept ? heard == nullptr : heard != nullptr && heard->dx == 0.25F && heard->dy == 0.75F);
        });
        RAWFRAME_EXPECT(others == 1);
    }
}

RAWFRAME_TEST(AComponentTakenOffIsGoneFromTheClient) {
    // Over a link that loses, shown as it arrives, between states, and a tick
    // late: another's input component, and the player's own predicted place.
    for (int shown = 0; shown < 4; ++shown) {
        // Once more with another that goes out of sight meanwhile.
        const bool kHides = shown == 3;
        Scenario scenario{
            {.latency = MonotonicDuration::fromMilliseconds(20), .datagramLossPerMillion = 200'000, .seed = 3},
            {.predicting = true,
             .interest =
                 kHides ? std::optional{world_replication::InterestSettings{
                              .position = Position::kComponentTypeId,
                              .axes = {{offsetof(Position, x), WireKind::F32}, {offsetof(Position, y), WireKind::F32}},
                              .radius = 1000,
                              .leaveRadius = 1200}}
                        : std::nullopt,
             .interpolating = shown == 1,
             .blending = shown == 2,
             .shownBetween = {Position::kComponentTypeId, Steer::kComponentTypeId}}};
        const auto kPosition = *scenario.schema->key<Position>();
        const auto kSteer = *scenario.schema->key<Steer>();
        world::World& server = scenario.serverWorld;
        const world::EntityHandle kAnother = *server.create();
        const world::EntityHandle kNever = *server.create();
        for (const world::EntityHandle kEach : {kAnother, kNever}) {
            RAWFRAME_EXPECT(server.insert(kEach, kPosition, Position{5, 0}).has_value() &&
                            server.insert(kEach, kSteer, Steer{}).has_value());
        }
        const auto kRun = [&](int steps) {
            for (int step = 0; step < steps; ++step) {
                scenario.step(Steer{1, 0});
            }
        };
        // Of the others, how many are there and how many have the component.
        const auto kOthers = [&] {
            std::pair<int, int> found;
            auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
            query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position&) {
                if (entity != scenario.client->owned()) {
                    ++found.first;
                    found.second += scenario.clientWorld.get(entity, kSteer) != nullptr ? 1 : 0;
                }
            });
            return found;
        };
        // Taken off before the client is there: it never had it.
        kRun(1);
        RAWFRAME_EXPECT(!scenario.client->admitted() && server.remove(kNever, kSteer).has_value());
        kRun(80);
        RAWFRAME_EXPECT(kOthers() == (std::pair{2, 1}));
        if (kHides) {
            server.get(kAnother, kPosition)->x = 100'000;
            kRun(30);
            RAWFRAME_EXPECT(kOthers() == (std::pair{1, 0}) && server.remove(kAnother, kSteer).has_value());
            server.get(kAnother, kPosition)->x = 5;
            kRun(30);
            RAWFRAME_EXPECT(kOthers() == (std::pair{2, 0}));
            continue;
        }
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        RAWFRAME_EXPECT(server.remove(kAnother, kSteer).has_value() && server.remove(kPlayer, kPosition).has_value());
        kRun(60);
        const auto kMine = [&] {
            return scenario.clientWorld.get(scenario.client->owned(), kPosition);
        };
        RAWFRAME_EXPECT(kOthers() == (std::pair{2, 0}) && !scenario.client->owned().isNull() && kMine() == nullptr);
        // What is predicted without it agrees with the server.
        const std::uint64_t kRollbacks = scenario.client->predictionStatistics().rollbacks;
        const std::uint64_t kConfirmed = scenario.client->predictionStatistics().confirmed;
        kRun(30);
        RAWFRAME_EXPECT(scenario.client->predictionStatistics().rollbacks == kRollbacks &&
                        scenario.client->predictionStatistics().confirmed > kConfirmed + 10);
        // Given back, both are there again, the player's ahead of the server's.
        RAWFRAME_EXPECT(server.insert(kAnother, kSteer, Steer{}).has_value() &&
                        server.insert(kPlayer, kPosition, Position{50, 0}).has_value());
        kRun(60);
        RAWFRAME_EXPECT(kOthers() == (std::pair{2, 1}) && kMine() != nullptr && kMine()->x > 100 &&
                        kMine()->x > server.get(kPlayer, kPosition)->x);
        // One that swaps the only component it has for another, and back: it is
        // the same entity all along, with one of them at a time.
        const world::EntityHandle kSwaps = *server.create();
        RAWFRAME_EXPECT(server.insert(kSwaps, kPosition, Position{5, 0}).has_value());
        kRun(60);
        RAWFRAME_EXPECT(kOthers() == (std::pair{3, 1}));
        RAWFRAME_EXPECT(server.remove(kSwaps, kPosition).has_value() &&
                        server.insert(kSwaps, kSteer, Steer{}).has_value());
        kRun(60);
        RAWFRAME_EXPECT(kOthers() == (std::pair{2, 1}));
        RAWFRAME_EXPECT(server.remove(kSwaps, kSteer).has_value() &&
                        server.insert(kSwaps, kPosition, Position{5, 0}).has_value());
        kRun(60);
        RAWFRAME_EXPECT(kOthers() == (std::pair{3, 1}));
    }
}

RAWFRAME_TEST(AConnectionAdmittedAfterTheStoppingNoticeIsToldToo) {
    // The stopping notice, asked for each iteration a server drains:
    // a connection a tick admits after the first asking hears it
    // from the next, and play goes on.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    scenario.server->noticeStopping();
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{1, 0});
    }
    RAWFRAME_EXPECT(scenario.client->admitted() && !scenario.client->serverStopping());
    scenario.server->noticeStopping();
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{1, 0});
    }
    RAWFRAME_EXPECT(scenario.client->serverStopping() && scenario.client->admitted() &&
                    scenario.server->connections() == 1);
}

RAWFRAME_TEST(ATerminatedPlayerIsToldWhyAndLeaves) {
    // The reason arrives on the engine's lane, the player
    // leaves the server's World at once, and the client ends its session.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{1, 0});
    }
    const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
    RAWFRAME_EXPECT(scenario.client->admitted() && !kPlayer.isNull() && scenario.mirrored() == 1);
    RAWFRAME_EXPECT(scenario.server->terminate(
        scenario.serverWorld, kPlayer, {.reason = network::TerminationReason::Game, .note = "out of bounds"}));
    RAWFRAME_EXPECT(!scenario.serverWorld.alive(kPlayer) && scenario.server->connections() == 0 &&
                    scenario.server->statistics().terminated == 1);
    // Ended once: a second asks for no one.
    RAWFRAME_EXPECT(!scenario.server->terminate(scenario.serverWorld, kPlayer, {}));
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    const auto& kTermination = scenario.client->termination();
    RAWFRAME_EXPECT(kTermination.has_value() && kTermination->reason == network::TerminationReason::Game &&
                    kTermination->note == "out of bounds");
    RAWFRAME_EXPECT(scenario.client->ended() && !scenario.client->admitted() && scenario.mirrored() == 0);
}

RAWFRAME_TEST(AnEntityNamedInAValueIsTheClientsMirrorOfIt) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kAim = *scenario.schema->key<Aim>();
    // A target, a turret aiming at it, and a turret aiming at something
    // that is never replicated.
    const world::EntityHandle kTarget = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kTarget, kPosition, Position{42, 0}).has_value());
    const world::EntityHandle kHidden = *scenario.serverWorld.create();
    const world::EntityHandle kTurret = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kTurret, kPosition, Position{1, 0}).has_value());
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kTurret, kAim, Aim{.target = kTarget, .range = 5}).has_value());
    const world::EntityHandle kBlind = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kBlind, kPosition, Position{2, 0}).has_value());
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kBlind, kAim, Aim{.target = kHidden, .range = 6}).has_value());
    for (int step = 0; step < 60; ++step) {
        scenario.step(Steer{});
    }
    const auto kAimOf = [&](float range) {
        Aim found{.target = {}, .range = -1};
        auto query = world::Query<world::Read<Aim>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle, const Aim& aim) {
            if (aim.range == range) {
                found = aim;
            }
        });
        return found;
    };
    // The turret aims at the client's entity standing for the target, not
    // at the server's handle.
    const Aim kSeen = kAimOf(5);
    RAWFRAME_EXPECT(kSeen.range == 5 && !kSeen.target.isNull());
    const Position* aimedAt = scenario.clientWorld.get(kSeen.target, kPosition);
    RAWFRAME_EXPECT(aimedAt != nullptr && aimedAt->x == 42);
    // What the client has never been told of is named as no entity.
    const Aim kBlindSeen = kAimOf(6);
    RAWFRAME_EXPECT(kBlindSeen.range == 6 && kBlindSeen.target.isNull());

    // Once the target is gone, the turret aims at nothing again.
    RAWFRAME_EXPECT(scenario.serverWorld.destroy(kTarget).has_value());
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(kAimOf(5).target.isNull());
}

RAWFRAME_TEST(ReplicationHoldsThroughLossAndReordering) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(30),
                       .jitter = MonotonicDuration::fromMilliseconds(40),
                       .datagramLossPerMillion = 250'000,
                       .datagramDuplicatePerMillion = 100'000,
                       .seed = 99}};
    // Still props: sent until a datagram carrying them is acknowledged, so a
    // lost one is sent again, and then never again.
    const auto kPosition = *scenario.schema->key<Position>();
    for (int index = 0; index < 3; ++index) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(kProp, kPosition, Position{static_cast<float>(index * 10), 7}).has_value());
    }
    for (int step = 0; step < 120; ++step) {
        scenario.step(Steer{1, 0});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 4);
    int still = 0;
    auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
    query->forEach(scenario.clientWorld, [&still](world::EntityHandle, const Position& position) {
        still += position.y == 7 && (position.x == 0 || position.x == 10 || position.x == 20) ? 1 : 0;
    });
    RAWFRAME_EXPECT(still == 3);
    RAWFRAME_EXPECT(scenario.server->statistics().recordsHeld > 0);
    const world::EntityHandle kOwned = scenario.client->owned();
    RAWFRAME_EXPECT(!kOwned.isNull());
    const Position* mirror = scenario.clientWorld.get(kOwned, *scenario.schema->key<Position>());
    const auto kCommitted = scenario.history.find(scenario.client->serverTick());
    RAWFRAME_EXPECT(mirror != nullptr && kCommitted != scenario.history.end() && kCommitted->second.x == mirror->x);
    // Redundant input windows survive a quarter of datagrams lost.
    const auto kServer = scenario.server->statistics();
    RAWFRAME_EXPECT(kServer.inputsConsumed > kServer.inputsNeutral);
    // Every window read is counted with its bytes.
    RAWFRAME_EXPECT(kServer.inputWindows > 0 && kServer.inputBytes >= kServer.inputWindows);
    RAWFRAME_EXPECT(scenario.client->statistics().recordsStale > 0 || scenario.client->statistics().stateDatagrams > 0);
}

namespace {

/// A World of still things, some 100 KB of state.
constexpr int kProps = 4000;

void fill(Scenario& scenario) {
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kSteer = *scenario.schema->key<Steer>();
    for (int index = 0; index < kProps; ++index) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(kProp, kPosition, Position{static_cast<float>(index), 0}).has_value());
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kSteer, Steer{0, 0}).has_value());
    }
}

} // namespace

RAWFRAME_TEST(APublishLargerThanAnAcknowledgementIsSentOnce) {
    // Everything in one publish: more datagrams than one acknowledgement
    // reaches.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.stateBytesPerPublish = std::size_t{1} << 20U}};
    fill(scenario);
    std::uint64_t most = 0;
    for (int step = 0; step < 60; ++step) {
        const std::uint64_t kBefore = scenario.server->statistics().stateBytes;
        scenario.step(Steer{0, 0});
        most = std::max(most, scenario.server->statistics().stateBytes - kBefore);
    }
    const auto kServer = scenario.server->statistics();
    RAWFRAME_EXPECT(scenario.mirrored() == kProps + 1);
    RAWFRAME_EXPECT(most > 65 * 1100 && most <= world_replication::kClientHolds);
    // Both values of each and of the player, and none again.
    RAWFRAME_EXPECT(kServer.recordsSent == 2 * (kProps + 1) && kServer.recordsResent == 0);
}

RAWFRAME_TEST(WhatIsUnansweredIsNotSentWithoutEnd) {
    // A round trip of a second, with a budget that could send the whole World
    // again every tick: every value goes once and it settles. Only the
    // player's two go again before the answer, since the client's prediction
    // waits for them.
    Scenario far{
        {.latency = MonotonicDuration::fromMilliseconds(500)},
        {.stateBytesPerPublish = std::size_t{1} << 20U, .admissionTimeout = MonotonicDuration::fromSeconds(5)}};
    fill(far);
    const auto kStep = [](Scenario& scenario, int steps) {
        for (int step = 0; step < steps; ++step) {
            scenario.step(Steer{0, 0});
        }
        return scenario.server->statistics().recordsSent;
    };
    const std::uint64_t kSettled = kStep(far, 480);
    const std::uint64_t kAgain = far.server->statistics().recordsResent;
    RAWFRAME_EXPECT(far.mirrored() == kProps + 1 && kSettled == (2 * (kProps + 1)) + kAgain);
    RAWFRAME_EXPECT(kAgain >= 2 * 5 && kAgain <= 2 * 15);
    RAWFRAME_EXPECT(kStep(far, 60) == kSettled);

    // A client that takes its mappings and then answers nothing more: what
    // the server sends it, and remembers of it, stays bounded.
    Scenario silent{{}, {.stateBytesPerPublish = std::size_t{1} << 20U}};
    fill(silent);
    while (silent.server->statistics().stateDatagrams == 0 && silent.tick.value < 60) {
        silent.step(Steer{0, 0});
    }
    constexpr std::size_t kPublishes = 600;
    const auto kAlone = [&silent] {
        for (std::size_t publish = 0; publish < kPublishes; ++publish) {
            silent.clock.advance(silent.stepLength);
            silent.server->pump(silent.serverWorld, silent.tick);
            RAWFRAME_EXPECT(
                silent.schedule->runTick(silent.serverWorld, silent.tick, *world::TickRate::of(60)).has_value());
        }
        return silent.server->heldBytes();
    };
    const std::size_t kHeld = kAlone();
    RAWFRAME_EXPECT(kAlone() <= kHeld && silent.server->connections() == 1);
    RAWFRAME_EXPECT(silent.server->statistics().stateBytes < world_replication::kClientHolds + (2 * kPublishes * 1100));
}

RAWFRAME_TEST(ANarrowBudgetSendsThePlayerFirstAndTheRestInTurn) {
    // Room for the header and two or three records a tick: far less than
    // twenty moving props need. With 64 bytes no publish holds both values of
    // a prop; with 70 one does, but not beside the player's, which go every
    // tick: a prop goes in parts then, and is not put off for good.
    for (const std::size_t kBudget : {64U, 70U}) {
        Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}, {.stateBytesPerPublish = kBudget}};
        const auto kPosition = *scenario.schema->key<Position>();
        const auto kSteer = *scenario.schema->key<Steer>();
        for (int index = 0; index < 20; ++index) {
            const world::EntityHandle kProp = *scenario.serverWorld.create();
            RAWFRAME_EXPECT(
                scenario.serverWorld.insert(kProp, kPosition, Position{static_cast<float>(index), 0}).has_value());
            RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kSteer, Steer{0, 1}).has_value());
        }
        for (int step = 0; step < 120; ++step) {
            scenario.step(Steer{1, 0});
        }
        const auto kServer = scenario.server->statistics();
        RAWFRAME_EXPECT(kServer.recordsDeferred > 0);
        RAWFRAME_EXPECT(kServer.stateBytes <= kServer.stateDatagrams * kBudget);
        // The player's own position is never deferred: it is exactly what the
        // server committed at the newest tick the client heard of.
        const Position* mirror = scenario.clientWorld.get(scenario.client->owned(), kPosition);
        const auto kCommitted = scenario.history.find(scenario.client->serverTick());
        RAWFRAME_EXPECT(mirror != nullptr && kCommitted != scenario.history.end() && kCommitted->second.x == mirror->x);
        // Every prop has been sent within the last few ticks, the longest waiting
        // first: none is further behind than the budget's turn around them.
        int fresh = 0;
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&fresh](world::EntityHandle, const Position& position) {
            fresh += position.y > 90 ? 1 : 0;
        });
        RAWFRAME_EXPECT(fresh == 20);
    }
}

RAWFRAME_TEST(TheServersOwnPlayerIsNotHeldToTheBudget) {
    // Who offers the ticket the server made is sent all that changes; who
    // offers none, or another, what the budget holds.
    const std::vector<std::byte> kOwn(32, std::byte{7});
    const auto kDeferred = [&kOwn](std::vector<std::byte> offered) {
        Scenario scenario{{}, {.stateBytesPerPublish = 70, .ownTicket = kOwn, .offered = std::move(offered)}};
        for (int index = 0; index < 20; ++index) {
            const world::EntityHandle kProp = *scenario.serverWorld.create();
            RAWFRAME_EXPECT(
                scenario.serverWorld.insert(kProp, *scenario.schema->key<Position>(), Position{}).has_value());
            RAWFRAME_EXPECT(
                scenario.serverWorld.insert(kProp, *scenario.schema->key<Steer>(), Steer{0, 1}).has_value());
        }
        for (int step = 0; step < 60; ++step) {
            scenario.step(Steer{1, 0});
        }
        return scenario.server->statistics().recordsDeferred;
    };
    RAWFRAME_EXPECT(kDeferred(kOwn) == 0);
    // Their game's own ticket goes behind it.
    const std::vector<std::byte> kBoth(40, std::byte{7});
    RAWFRAME_EXPECT(kDeferred(kBoth) == 0 && world_replication::behindOwn(kBoth, kOwn)->size() == 8);
    RAWFRAME_EXPECT(kDeferred({}) > 0 && kDeferred(std::vector<std::byte>(32, std::byte{8})) > 0);
}

RAWFRAME_TEST(ABudgetPastItsBoundsIsRefused) {
    // Half of what a client's transport holds unread is the most; one byte
    // more could let a single publish fill it.
    Scenario scenario{{}};
    const auto kWith = [&scenario](std::size_t budget) {
        return world_replication::ReplicationServer::create(
            *scenario.serverSessions, {.table = {.components = {positionCodec()}}, .mappingBytesPerPublish = budget});
    };
    RAWFRAME_EXPECT(kWith(world_replication::kMostMappingBytesPerPublish).has_value());
    RAWFRAME_EXPECT(!kWith(world_replication::kMostMappingBytesPerPublish + 1).has_value());
    RAWFRAME_EXPECT(!kWith(std::size_t{512} << 10U).has_value());
    // A publish that does not hold one value of a component would never send it.
    const auto kHolding = [&scenario](std::size_t bytes) {
        return world_replication::ReplicationServer::create(
            *scenario.serverSessions, {.table = {.components = {positionCodec()}}, .stateBytesPerPublish = bytes});
    };
    const std::size_t kLeast = positionCodec().wireSize() + 42;
    RAWFRAME_EXPECT(kHolding(kLeast).has_value() && !kHolding(kLeast - 1).has_value());
}

RAWFRAME_TEST(APredictingClientRunsAheadAndIsConfirmed) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(40)}, {.predicting = true}};
    const auto kPosition = *scenario.schema->key<Position>();
    for (int step = 0; step < 120; ++step) {
        scenario.step(Steer{static_cast<float>(step % 5), 0.25F});
    }
    const auto kStatistics = scenario.client->predictionStatistics();
    RAWFRAME_EXPECT(kStatistics.predictedTicks > 90 && kStatistics.confirmed > 60);
    // On a clean network only admission and the first pace adjustments
    // mispredict: the server held or went neutral on ticks the client had
    // not labelled yet. Each such tick is told as it happens, even while
    // the player stands still there, so a few, not one.
    RAWFRAME_EXPECT(kStatistics.rollbacks <= 6);
    // The player is shown where its own input has taken it, ahead of the
    // server, which has not consumed the newest commands yet.
    const Position* shown = scenario.clientWorld.get(scenario.client->owned(), kPosition);
    const Position* server = scenario.firstPlayerPosition();
    RAWFRAME_EXPECT(shown != nullptr && server != nullptr && shown->y > server->y);
    // Idle input: the server catches up and both agree exactly.
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    shown = scenario.clientWorld.get(scenario.client->owned(), kPosition);
    server = scenario.firstPlayerPosition();
    RAWFRAME_EXPECT(shown != nullptr && server != nullptr && shown->x == server->x && shown->y == server->y);
}

RAWFRAME_TEST(AnIdlePlayerIsConfirmedAndMovesAtOnce) {
    // A player standing still changes nothing the server would send, yet
    // its predictions are confirmed all along, so none waits for a full
    // window when it starts to move.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(40)}, {.predicting = true}};
    for (int step = 0; step < 200; ++step) {
        scenario.step(Steer{});
    }
    const auto kIdle = scenario.client->predictionStatistics();
    RAWFRAME_EXPECT(kIdle.stalled == 0 && kIdle.confirmed > 150);
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{1, 0});
    }
    const auto kMoving = scenario.client->predictionStatistics();
    RAWFRAME_EXPECT(kMoving.stalled == 0 && kMoving.predictedTicks >= kIdle.predictedTicks + 10);
}

RAWFRAME_TEST(StateGoesOutOnceAPeriodAndPredictionHolds) {
    // The 20 Hz current-state production at 60 ticks a second:
    // a state datagram every third tick, and a predicting client
    // confirmed as often and agreeing exactly once input is idle.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(40)}, {.statePeriod = 3, .predicting = true}};
    const auto kPosition = *scenario.schema->key<Position>();
    for (int step = 0; step < 180; ++step) {
        scenario.step(Steer{static_cast<float>(step % 5), 0.25F});
    }
    const std::uint64_t kDatagrams = scenario.server->statistics().stateDatagrams;
    RAWFRAME_EXPECT(kDatagrams >= 50 && kDatagrams <= 60);
    const auto kStatistics = scenario.client->predictionStatistics();
    RAWFRAME_EXPECT(kStatistics.predictedTicks > 150 && kStatistics.confirmed > 40 && kStatistics.rollbacks <= 3);
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    const Position* shown = scenario.clientWorld.get(scenario.client->owned(), kPosition);
    const Position* server = scenario.firstPlayerPosition();
    RAWFRAME_EXPECT(shown != nullptr && server != nullptr && shown->x == server->x && shown->y == server->y);
}

RAWFRAME_TEST(AClientSendingMalformedInputStrikesOut) {
    // The strikes: malformed input windows and acknowledgements are refused, and
    // the eighth within ten seconds closes the connection and takes its
    // player out of the World.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted() && scenario.firstPlayerPosition() != nullptr);
    const std::uint64_t kEpoch = scenario.client->accept().has_value() ? scenario.client->accept()->inputEpoch : 0;
    const std::vector<std::byte> kGarbage(3, std::byte{0xff});
    const auto kStrike = [&](std::uint64_t sequence,
                             std::uint64_t type = world_replication::kInputWindowPayload,
                             std::optional<std::span<const std::byte>> payload = {}) {
        static_cast<void>(scenario.clientSessions->sendDatagram(network::ConnectionId{1},
                                                                {.lane = network::DatagramLane::Input,
                                                                 .laneEpoch = kEpoch,
                                                                 .sequence = sequence,
                                                                 .payloadType = type,
                                                                 .payload = payload.value_or(kGarbage)}));
        // Ticks without input: once struck out, the client may still think
        // itself admitted until it hears the close.
        for (int step = 0; step < 5; ++step) {
            scenario.clock.advance(scenario.stepLength);
            scenario.server->pump(scenario.serverWorld, scenario.tick);
            RAWFRAME_EXPECT(
                scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60)).has_value());
            scenario.client->pump();
        }
    };
    for (std::uint64_t strike = 1; strike < network::kMaximumStrikes; ++strike) {
        kStrike(1000 + strike);
    }
    RAWFRAME_EXPECT(scenario.firstPlayerPosition() != nullptr);
    // The last says it heard a state far ahead of any that was sent.
    std::array<std::byte, 32> forged{};
    network::Writer writer{forged};
    RAWFRAME_EXPECT(world_replication::encodeStateAck(writer, {.latest = 100'000}).has_value());
    kStrike(2000, world_replication::kStateAckPayload, writer.written());
    RAWFRAME_EXPECT(scenario.firstPlayerPosition() == nullptr);
    RAWFRAME_EXPECT(scenario.server->statistics().strikes == network::kMaximumStrikes);
    RAWFRAME_EXPECT(scenario.serverSessions->struckOut() == 1);
}

RAWFRAME_TEST(AFloodOfInputIsDroppedUnreadPastTheCeilings) {
    // The input ceilings: at most one input window a tick,
    // and 64 KiB, are looked at in a second; what passes them is dropped
    // unread. The floods here are of an earlier epoch, late rather than
    // malformed, so nothing strikes the connection out.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted());
    const std::uint64_t kLate = scenario.client->accept().has_value() ? scenario.client->accept()->inputEpoch + 1 : 0;
    std::uint64_t sequence = 10'000;
    const auto kFlood = [&](int perStep, std::uint64_t payloadType, std::size_t size) {
        const std::vector<std::byte> kPayload(size, std::byte{0xff});
        const std::uint64_t kBefore = scenario.server->statistics().inputsLimited;
        for (int step = 0; step < 60; ++step) {
            for (int flood = 0; flood < perStep; ++flood) {
                static_cast<void>(scenario.clientSessions->sendDatagram(network::ConnectionId{1},
                                                                        {.lane = network::DatagramLane::Input,
                                                                         .laneEpoch = kLate,
                                                                         .sequence = ++sequence,
                                                                         .payloadType = payloadType,
                                                                         .payload = kPayload}));
            }
            scenario.step(Steer{.dx = 1, .dy = 0});
        }
        return scenario.server->statistics().inputsLimited - kBefore;
    };
    // Ten windows a tick, 600 in a second of ticks: at most two seconds'
    // allowance, 120, is looked at.
    RAWFRAME_EXPECT(kFlood(10, world_replication::kInputWindowPayload, 8) >= 480);
    // Twenty kilobyte records a tick: at most two seconds' 64 KiB are.
    RAWFRAME_EXPECT(kFlood(20, 99, 1000) >= 1000);
    RAWFRAME_EXPECT(scenario.server->statistics().strikes == 0 && scenario.firstPlayerPosition() != nullptr);
}

RAWFRAME_TEST(InputThatWaitedTooLongIsDroppedNotPlayedLate) {
    // The replaceable input age: commands sent 15 to 30 ticks
    // ahead wait longer than 100 ms for their ticks, so each is dropped when
    // its tick comes and the tick plays as if it had not arrived. Paced
    // input, two ticks ahead, is never stale.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted() && scenario.server->statistics().inputsStale == 0);
    const auto* kBefore = scenario.firstPlayerPosition();
    const float kX = kBefore != nullptr ? kBefore->x : 0;
    // Sixteen commands pushing right, for ticks well ahead of consumption.
    const Steer kRight{.dx = 5, .dy = 0};
    std::vector<std::byte> wire(8);
    network::Writer steer{wire};
    RAWFRAME_EXPECT(steerCodec().encode(reinterpret_cast<const std::byte*>(&kRight), steer).has_value());
    world_replication::InputWindow window{.newestInputTick = scenario.tick.value + 30};
    for (std::size_t command = 0; command < world_replication::kMaximumInputWindow; ++command) {
        window.commands.push_back(wire);
    }
    std::vector<std::byte> payload(512);
    network::Writer writer{payload};
    RAWFRAME_EXPECT(world_replication::encodeInputWindow(writer, window).has_value());
    RAWFRAME_EXPECT(scenario.clientSessions
                        ->sendDatagram(network::ConnectionId{1},
                                       {.lane = network::DatagramLane::Input,
                                        .laneEpoch = scenario.client->accept()->inputEpoch,
                                        .sequence = 1'000'000,
                                        .payloadType = world_replication::kInputWindowPayload,
                                        .payload = writer.written()})
                        .has_value());
    for (int step = 0; step < 40; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.server->statistics().inputsStale == world_replication::kMaximumInputWindow);
    const auto* kAfter = scenario.firstPlayerPosition();
    RAWFRAME_EXPECT(kAfter != nullptr && kAfter->x == kX);
}

RAWFRAME_TEST(InputPacedFromBurstsAndStallsComesBackOnTime) {
    // A browser page's client: it samples four ticks' input at once
    // each frame, and once it stalls a third of a second and then samples
    // what it owes at once. The server paces by the least lead since its
    // last signal, so bursts arrive on time. It leaves out what it measured
    // while the client was silent past a command's age, and the client
    // jumps only for a lateness two signals in a row find, the second no
    // less: one making up a stall is not paced ahead for it, and is on time
    // once it has, not early.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted());
    std::uint64_t owed = 0;
    // The most samples a frame takes: a page makes up a long stall over a
    // few frames.
    std::uint64_t most = 1000;
    const auto kTick = [&](bool sampling) {
        scenario.clock.advance(scenario.stepLength);
        scenario.server->pump(scenario.serverWorld, scenario.tick);
        RAWFRAME_EXPECT(
            scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60)).has_value());
        scenario.client->pump();
        ++owed;
        if (sampling) {
            const Steer kSteer{.dx = 1, .dy = 0};
            for (std::uint64_t taken = 0; owed > 0 && taken < most; --owed, ++taken) {
                RAWFRAME_EXPECT(scenario.client->submitInput(std::as_bytes(std::span{&kSteer, 1})).has_value());
            }
        }
    };
    const auto kPlay = [&](int ticks, int every) {
        for (int at = 1; at <= ticks; ++at) {
            kTick(at % every == 0);
        }
    };
    const auto kMissed = [&] {
        const auto kServer = scenario.server->statistics();
        return kServer.inputsHeld + kServer.inputsNeutral + kServer.inputsStale;
    };
    // Bursts of four: settled after a second, none missed after that.
    kPlay(60, 4);
    const std::uint64_t kBurstsSettled = kMissed();
    kPlay(120, 4);
    RAWFRAME_EXPECT(kMissed() == kBurstsSettled);
    // A stall of twenty ticks, then bursts again: what it owed came too
    // late and is missed, and within half a second nothing more is; no
    // command waits past its age, and no sample is left unlabelled for it.
    const std::uint64_t kStaleBefore = scenario.server->statistics().inputsStale;
    const std::uint64_t kHeldBefore = scenario.client->statistics().samplesHeldBack;
    kPlay(20, 1000);
    kTick(true);
    kPlay(28, 4);
    const std::uint64_t kStallSettled = kMissed();
    kPlay(240, 4);
    RAWFRAME_EXPECT(kMissed() == kStallSettled);
    RAWFRAME_EXPECT(scenario.server->statistics().inputsStale == kStaleBefore &&
                    scenario.client->statistics().samplesHeldBack == kHeldBefore);
    // Stalled again, making up what it owed six samples a frame, two more
    // than a frame's ticks: late until it has, within two seconds, and
    // never early.
    most = 6;
    kPlay(20, 1000);
    kPlay(120, 4);
    const std::uint64_t kSpreadSettled = kMissed();
    kPlay(240, 4);
    RAWFRAME_EXPECT(kMissed() == kSpreadSettled);
    RAWFRAME_EXPECT(scenario.server->statistics().inputsStale == kStaleBefore);
}

namespace {

void fallBehindAndPlayOn(MonotonicDuration latency) {
    // One frame of the client over `ticks` of the server's; `slept` is how
    // long its clock stood still with its machine while the server went on.
    Scenario scenario{{.latency = latency}, {.stepLength = MonotonicDuration{16'666'667}}};
    world_replication::InputClock pace;
    MonotonicDuration slept{0};
    const auto kFrames = [&](int frames, int ticks) {
        const std::uint64_t kBefore = scenario.server->statistics().inputsConsumed;
        for (int frame = 0; frame < frames; ++frame) {
            for (int each = 0; each < ticks; ++each) {
                scenario.clock.advance(scenario.stepLength);
                scenario.server->pump(scenario.serverWorld, scenario.tick);
                RAWFRAME_EXPECT(
                    scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60))
                        .has_value());
            }
            scenario.client->pump();
            if (!scenario.client->admitted()) {
                continue;
            }
            const execution::MonotonicInstant kNow{scenario.clock.now().nanoseconds - slept.nanoseconds};
            const Steer kSteer{.dx = 1, .dy = 0};
            for (pace.begin(*scenario.client, {.began = kNow, .heard = kNow, .now = kNow}); pace.owes(*scenario.client);
                 pace.take()) {
                RAWFRAME_EXPECT(scenario.client->sampleInput(std::as_bytes(std::span{&kSteer, 1})).has_value());
            }
            RAWFRAME_EXPECT(scenario.client->sendInputWindow().has_value());
        }
        return scenario.server->statistics().inputsConsumed - kBefore;
    };
    // After each fall every tick is heard again once it had a second and a
    // quarter to settle. First it joins a server that makes up a second it
    // owed, four ticks a frame.
    for (int frame = 0; frame < 20; ++frame) {
        slept = MonotonicDuration{slept.nanoseconds + (3 * scenario.stepLength.nanoseconds)};
        static_cast<void>(kFrames(1, 4));
    }
    static_cast<void>(kFrames(75, 1));
    RAWFRAME_EXPECT(scenario.client->admitted() && kFrames(60, 1) >= 58);
    // At three frames a second, twenty ticks lie between two, more than a
    // window carries: at least two of each are heard.
    static_cast<void>(kFrames(3, 20));
    RAWFRAME_EXPECT(kFrames(20, 20) >= 40);
    static_cast<void>(kFrames(75, 1));
    RAWFRAME_EXPECT(kFrames(60, 1) >= 58);
    // A second, and a minute, that the machine slept through while the session
    // lived on.
    for (const int kTicks : {60, 3600}) {
        slept = MonotonicDuration{slept.nanoseconds + (kTicks * scenario.stepLength.nanoseconds)};
        static_cast<void>(kFrames(1, kTicks));
        static_cast<void>(kFrames(75, 1));
        RAWFRAME_EXPECT(kFrames(60, 1) >= 58);
    }
    // A game that takes the input from its player for a second: what the client
    // sends meanwhile does nothing, and it is heard at once when it is back.
    const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
    const auto kInput = *scenario.schema->key<Steer>();
    RAWFRAME_EXPECT(scenario.serverWorld.remove(kPlayer, kInput).has_value());
    static_cast<void>(kFrames(60, 1));
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kPlayer, kInput, Steer{}).has_value());
    RAWFRAME_EXPECT(kFrames(60, 1) >= 58);
    RAWFRAME_EXPECT(scenario.serverWorld.get(kPlayer, kInput)->dx == 1);
}

} // namespace

RAWFRAME_TEST(AClientTooEarlyIsHeardAgain) {
    // How many ticks a second the World has, and how many a client's labels
    // are suddenly further ahead than asked: far, and by the one or two it is
    // let be, which are longer than a command's age where a tick is. Within 60
    // ticks every command is heard, over a slow link that jitters too.
    struct Early {
        std::uint64_t rate = 0;
        std::uint64_t ahead = 0;
        std::int64_t latency = 20;
        std::int64_t jitter = 0;
    };
    for (const auto [rate, ahead, latency, jitter] : {Early{60, 20},
                                                      Early{20, 20},
                                                      Early{20, 1},
                                                      Early{20, 2},
                                                      Early{20, 2, 100, 40},
                                                      Early{10, 1},
                                                      Early{10, 2}}) {
        Scenario scenario{
            {.latency = MonotonicDuration::fromMilliseconds(latency),
             .jitter = MonotonicDuration::fromMilliseconds(jitter)},
            {.tickRate = rate, .stepLength = MonotonicDuration{static_cast<std::int64_t>(1'000'000'000 / rate)}}};
        const auto kHeard = [&](int steps) {
            const std::uint64_t kBefore = scenario.server->statistics().inputsConsumed;
            for (int step = 0; step < steps; ++step) {
                scenario.step(Steer{1, 0});
            }
            return scenario.server->statistics().inputsConsumed - kBefore;
        };
        static_cast<void>(kHeard(60));
        scenario.client->skipInputTo(scenario.client->nextInputTick() + ahead);
        static_cast<void>(kHeard(60));
        const std::uint64_t kThen = kHeard(60);
        std::printf("%llu ticks a second, %llu ahead: %llu of 60 heard\n",
                    static_cast<unsigned long long>(rate),
                    static_cast<unsigned long long>(ahead),
                    static_cast<unsigned long long>(kThen));
        RAWFRAME_EXPECT(kThen >= 58);
    }
    // A server that stands for a quarter of a second and makes it up, four
    // ticks a frame: the client is told in the middle that it is far ahead, and
    // is heard all the same, as it is right again once the server is there.
    for (const int kStands : {12, 16, 20, 30}) {
        Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
        const auto kServes = [&scenario] {
            scenario.server->pump(scenario.serverWorld, scenario.tick);
            RAWFRAME_EXPECT(
                scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60)).has_value());
        };
        for (int step = 0; step < 60; ++step) {
            scenario.step(Steer{1, 0});
        }
        int owed = 0;
        for (int frame = 0; frame < kStands || owed > 0; ++frame) {
            scenario.clock.advance(scenario.stepLength);
            ++owed;
            for (int made = 0; frame >= kStands && made < 4 && owed > 0; ++made, --owed) {
                kServes();
            }
            scenario.client->pump();
            const Steer kSteer{.dx = 1, .dy = 0};
            RAWFRAME_EXPECT(scenario.client->submitInput(std::as_bytes(std::span{&kSteer, 1})).has_value());
        }
        const std::uint64_t kBefore = scenario.server->statistics().inputsConsumed;
        for (int step = 0; step < 80; ++step) {
            scenario.step(Steer{1, 0});
        }
        const std::uint64_t kHeard = scenario.server->statistics().inputsConsumed - kBefore;
        std::printf("a server that stood for %d ticks: %llu of the next 80 heard\n",
                    kStands,
                    static_cast<unsigned long long>(kHeard));
        RAWFRAME_EXPECT(kHeard >= 76);
    }
}

RAWFRAME_TEST(AClientThatFellBehindIsHeardAgain) {
    // Near its server, and far from it.
    fallBehindAndPlayOn(MonotonicDuration::fromMilliseconds(20));
    fallBehindAndPlayOn(MonotonicDuration::fromMilliseconds(100));
}

RAWFRAME_TEST(PredictionRecoversFromLostInput) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(30),
                       .jitter = MonotonicDuration::fromMilliseconds(30),
                       .datagramLossPerMillion = 300'000,
                       .seed = 5},
                      {.predicting = true}};
    const auto kPosition = *scenario.schema->key<Position>();
    for (int step = 0; step < 150; ++step) {
        scenario.step(Steer{step % 7 == 0 ? -3.0F : 1.0F, static_cast<float>(step % 3)});
    }
    for (int step = 0; step < 40; ++step) {
        scenario.step(Steer{});
    }
    // Whatever was lost and held on the way, the client ends where the server is.
    const Position* shown = scenario.clientWorld.get(scenario.client->owned(), kPosition);
    const Position* server = scenario.firstPlayerPosition();
    RAWFRAME_EXPECT(shown != nullptr && server != nullptr && shown->x == server->x && shown->y == server->y);
    RAWFRAME_EXPECT(scenario.client->predictionStatistics().confirmed > 0);
}

RAWFRAME_TEST(InterestSendsWhatIsNearThePlayerAndAlwaysThePlayer) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.interest = world_replication::InterestSettings{
                           .position = Position::kComponentTypeId,
                           .axes = {{offsetof(Position, x), WireKind::F32}, {offsetof(Position, y), WireKind::F32}},
                           .radius = 10,
                           .leaveRadius = 12}}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kSteer = *scenario.schema->key<Steer>();
    for (const float kX : {5.0F, 30.0F, 1000.0F}) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kPosition, Position{kX, 0}).has_value());
    }
    // Without a position, it is everywhere and sent to everyone.
    const world::EntityHandle kEverywhere = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kEverywhere, kSteer, Steer{2, 2}).has_value());
    const auto kPlaceAt = [&](float x) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        if (!kPlayer.isNull()) {
            *scenario.serverWorld.get(kPlayer, kPosition) = Position{x, 0};
        }
        for (int step = 0; step < 20; ++step) {
            scenario.step(Steer{});
        }
    };
    const auto kEverywhereMirrored = [&] {
        std::size_t count = 0;
        auto query = world::Query<world::Read<Steer>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Steer& steer) {
            count += entity != scenario.client->owned() && steer.dx == 2 ? 1 : 0;
        });
        return count;
    };

    kPlaceAt(0);
    kPlaceAt(0);
    RAWFRAME_EXPECT(!scenario.client->owned().isNull());
    RAWFRAME_EXPECT(scenario.othersAt() == std::vector<float>{5});
    RAWFRAME_EXPECT(kEverywhereMirrored() == 1);

    // Far from where it was: what it left behind is retired, what it came
    // to is declared.
    kPlaceAt(30);
    RAWFRAME_EXPECT(scenario.othersAt() == std::vector<float>{30});
    RAWFRAME_EXPECT(scenario.server->statistics().interestLeft == 1);
    // Beyond the radius and within the leaving radius, it stays; beyond
    // that, it goes.
    kPlaceAt(41);
    RAWFRAME_EXPECT(scenario.othersAt() == std::vector<float>{30});
    kPlaceAt(43);
    RAWFRAME_EXPECT(scenario.othersAt().empty());
    kPlaceAt(1000);
    RAWFRAME_EXPECT(scenario.othersAt() == std::vector<float>{1000});
    // Coming back, it is declared afresh and its value sent again.
    kPlaceAt(0);
    RAWFRAME_EXPECT(scenario.othersAt() == std::vector<float>{5});
    RAWFRAME_EXPECT(kEverywhereMirrored() == 1);
    // The player itself was never out of its own interest.
    const Position* mirror = scenario.clientWorld.get(scenario.client->owned(), kPosition);
    RAWFRAME_EXPECT(mirror != nullptr && mirror->x == 0);
}

namespace {

/// Districts a test sets as it makes their entities.
struct Districts final : world_replication::StreamedUnits {
    std::vector<world_replication::StreamedUnit> held;
    std::uint64_t changed = 0;

    std::span<const world_replication::StreamedUnit> units() const noexcept override {
        return held;
    }
    std::uint64_t version() const noexcept override {
        return changed;
    }
};

} // namespace

RAWFRAME_TEST(ADistrictIsSentWholeWhileItsPlayerIsNearAnyOfIt) {
    // A district of three props, one far from the others, sent all together
    // or not at all; a persistent one sent always, however far; and props of
    // no district sent one by one.
    Districts districts;
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.interest = world_replication::InterestSettings{.position = Position::kComponentTypeId,
                                                                       .axes = {{offsetof(Position, x), WireKind::F32},
                                                                                {offsetof(Position, y), WireKind::F32}},
                                                                       .radius = 10,
                                                                       .leaveRadius = 12},
                       .units = &districts}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kProp = [&](float x) {
        const world::EntityHandle kMade = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kMade, kPosition, Position{x, 0}).has_value());
        return kMade;
    };
    districts.held = {{.persistent = false, .entities = {kProp(30), kProp(32), kProp(60)}},
                      {.persistent = true, .entities = {kProp(1000)}}};
    ++districts.changed;
    kProp(5);
    kProp(45);
    const auto kPlaceAt = [&](float x) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        if (!kPlayer.isNull()) {
            *scenario.serverWorld.get(kPlayer, kPosition) = Position{x, 0};
        }
        for (int step = 0; step < 20; ++step) {
            scenario.step(Steer{});
        }
    };
    kPlaceAt(0);
    kPlaceAt(0);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{5, 1000}));
    // Near one of the district's props: all three, the far one too.
    kPlaceAt(30);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{30, 32, 60, 1000}));
    // Held while one is within the leaving radius, beside a loose prop.
    kPlaceAt(41);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{30, 32, 45, 60, 1000}));
    // Away from them all: the district goes whole; the persistent one stays.
    kPlaceAt(75);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{1000}));
    // Near its far prop: all three again.
    kPlaceAt(58);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{30, 32, 60, 1000}));
}

RAWFRAME_TEST(WhatIsAcknowledgedIsForgottenAsPlayGoesOn) {
    // A state datagram an acknowledgement can no longer reach is forgotten
    // once a newer acknowledgement arrives, so what the server holds
    // for a connection that keeps acknowledging stays flat.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 100; ++step) {
        scenario.step(Steer{.dx = 1, .dy = 0});
    }
    const std::size_t kEarly = scenario.server->heldBytes();
    for (int step = 0; step < 300; ++step) {
        scenario.step(Steer{.dx = 1, .dy = 0});
    }
    RAWFRAME_EXPECT(!scenario.client->owned().isNull());
    RAWFRAME_EXPECT(scenario.server->heldBytes() <= kEarly + 256);
}

RAWFRAME_TEST(InterestCellsMissNothingWithinReach) {
    // A field of props a meter and a quarter apart and a player put down
    // on cell edges and between them (cells are 10.1 wide): the client
    // mirrors exactly what is within the radius, as though every prop were
    // measured.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.stateBytesPerPublish = 8192,
                       .interest = world_replication::InterestSettings{
                           .position = Position::kComponentTypeId,
                           .axes = {{offsetof(Position, x), WireKind::F32}, {offsetof(Position, y), WireKind::F32}},
                           .radius = 10,
                           .leaveRadius = 10}}};
    const auto kPosition = *scenario.schema->key<Position>();
    std::vector<Position> props;
    for (int x = -24; x <= 24; ++x) {
        for (int y = -24; y <= 24; ++y) {
            props.push_back(Position{static_cast<float>(x) * 1.25F, static_cast<float>(y) * 1.25F});
        }
    }
    // Far out, and not a place at all: never within reach.
    props.push_back(Position{1e30F, 0});
    props.push_back(Position{std::numeric_limits<float>::infinity(), 0});
    props.push_back(Position{std::numeric_limits<float>::quiet_NaN(), 0});
    for (const Position& prop : props) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kPosition, prop).has_value());
    }
    const auto kMirrored = [&] {
        std::vector<std::pair<float, float>> found;
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity != scenario.client->owned()) {
                found.emplace_back(position.x, position.y);
            }
        });
        std::ranges::sort(found);
        return found;
    };
    const auto kWithin = [&](float x, float y) {
        std::vector<std::pair<float, float>> found;
        for (const Position& prop : props) {
            const double kX = static_cast<double>(prop.x) - x;
            const double kY = static_cast<double>(prop.y) - y;
            if ((kX * kX) + (kY * kY) <= 100) {
                found.emplace_back(prop.x, prop.y);
            }
        }
        std::ranges::sort(found);
        return found;
    };
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    for (const auto& [kX, kY] : std::vector<std::pair<float, float>>{
             {0, 0}, {10.1F, 0}, {-10.1F, 10.1F}, {3.3F, -7.7F}, {20.2F, 20.2F}, {1e30F, 0}}) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        RAWFRAME_EXPECT(!kPlayer.isNull());
        if (kPlayer.isNull()) {
            return;
        }
        *scenario.serverWorld.get(kPlayer, kPosition) = Position{kX, kY};
        for (int step = 0; step < 30; ++step) {
            scenario.step(Steer{});
        }
        const auto kExpected = kWithin(kX, kY);
        RAWFRAME_EXPECT(kMirrored() == kExpected);
        RAWFRAME_EXPECT(kX > 1e29F ? kExpected.size() == 1 : kExpected.size() > 100);
    }
}

namespace {

/// How far each entity reaches, as a test sets it.
struct Reaches final : world_replication::InterestReach {
    std::map<world::EntityHandle, double> held;

    double reach(world::EntityHandle entity) const noexcept override {
        const auto kFound = held.find(entity);
        return kFound != held.end() ? kFound->second : 0;
    }
    std::uint64_t version() const noexcept override {
        return set;
    }
    /// Counts what was put into `held`.
    std::uint64_t set = 0;
};

} // namespace

RAWFRAME_TEST(AWideEntityStaysInInterestWhileAnyOfItIsNear) {
    // A floor fifty meters each way from its middle, a prop reaching two
    // meters, and a point, under a radius of ten: each enters while its
    // nearest part is within the radius and leaves beyond the leaving one.
    Reaches reaches;
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.interest = world_replication::InterestSettings{.position = Position::kComponentTypeId,
                                                                       .axes = {{offsetof(Position, x), WireKind::F32},
                                                                                {offsetof(Position, y), WireKind::F32}},
                                                                       .radius = 10,
                                                                       .leaveRadius = 12},
                       .reach = &reaches}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kProp = [&](float x, double reach) {
        const world::EntityHandle kMade = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kMade, kPosition, Position{x, 0}).has_value());
        reaches.held[kMade] = reach;
        ++reaches.set;
    };
    kProp(0, 50);
    kProp(21, 2);
    kProp(5, 0);
    const auto kPlaceAt = [&](float x) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        if (!kPlayer.isNull()) {
            *scenario.serverWorld.get(kPlayer, kPosition) = Position{x, 0};
        }
        for (int step = 0; step < 20; ++step) {
            scenario.step(Steer{});
        }
    };
    kPlaceAt(0);
    kPlaceAt(0);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{0, 5}));
    // Eleven meters from the prop's middle, nine from its edge: in. The
    // floor's middle is thirty-two meters off, and its edge eighteen past
    // the player.
    kPlaceAt(32);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{0, 21}));
    // Held to the leaving radius past the floor's edge, then gone.
    kPlaceAt(61.5F);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{0}));
    kPlaceAt(62.5F);
    RAWFRAME_EXPECT(scenario.othersAt().empty());
    // Its shape grows and shrinks again while neither moves.
    for (const double kReach : {53.0, 50.0}) {
        reaches.held.begin()->second = kReach;
        ++reaches.set;
        kPlaceAt(62.5F);
        RAWFRAME_EXPECT(scenario.othersAt().size() == (kReach > 51 ? 1 : 0));
    }
    // Coming back, it enters at the entering radius past its edge.
    kPlaceAt(60.5F);
    RAWFRAME_EXPECT(scenario.othersAt().empty());
    kPlaceAt(59.5F);
    RAWFRAME_EXPECT((scenario.othersAt() == std::vector<float>{0}));
}

RAWFRAME_TEST(InterestCellsMissNothingWithinReachOfAnyShape) {
    // InterestCellsMissNothingWithinReach with shapes: props reaching
    // nothing, a little, as far as a cell holds, past it, and a few far
    // past it, measured to their nearest part.
    Reaches reaches;
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.stateBytesPerPublish = 8192,
                       .interest = world_replication::InterestSettings{.position = Position::kComponentTypeId,
                                                                       .axes = {{offsetof(Position, x), WireKind::F32},
                                                                                {offsetof(Position, y), WireKind::F32}},
                                                                       .radius = 10,
                                                                       .leaveRadius = 10},
                       .reach = &reaches}};
    const auto kPosition = *scenario.schema->key<Position>();
    struct Prop {
        Position at;
        double reach = 0;
    };
    constexpr std::array<double, 4> kReaches = {0, 0.5, 2.5, 4};
    std::vector<Prop> props;
    for (int x = -24; x <= 24; ++x) {
        for (int y = -24; y <= 24; ++y) {
            const std::size_t kIndex = props.size();
            props.push_back(Prop{.at = Position{static_cast<float>(x) * 1.25F, static_cast<float>(y) * 1.25F},
                                 .reach = kIndex % 101 == 0 ? 25 : kReaches[kIndex % kReaches.size()]});
        }
    }
    // A reach that is not a number is none.
    props.push_back(Prop{.at = Position{40, 0}, .reach = std::numeric_limits<double>::quiet_NaN()});
    for (const Prop& prop : props) {
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kPosition, prop.at).has_value());
        reaches.held[kProp] = prop.reach;
        ++reaches.set;
    }
    const auto kMirrored = [&] {
        std::vector<std::pair<float, float>> found;
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity != scenario.client->owned()) {
                found.emplace_back(position.x, position.y);
            }
        });
        std::ranges::sort(found);
        return found;
    };
    const auto kWithin = [&](float x, float y) {
        std::vector<std::pair<float, float>> found;
        for (const Prop& prop : props) {
            const double kX = static_cast<double>(prop.at.x) - x;
            const double kY = static_cast<double>(prop.at.y) - y;
            const double kLimit = 10 + (prop.reach > 0 ? prop.reach : 0);
            if ((kX * kX) + (kY * kY) <= kLimit * kLimit) {
                found.emplace_back(prop.at.x, prop.at.y);
            }
        }
        std::ranges::sort(found);
        return found;
    };
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
    }
    for (const auto& [kX, kY] :
         std::vector<std::pair<float, float>>{{0, 0}, {12.6F, 0}, {-12.6F, 12.6F}, {3.3F, -7.7F}, {41, 0}}) {
        const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
        RAWFRAME_EXPECT(!kPlayer.isNull());
        if (kPlayer.isNull()) {
            return;
        }
        *scenario.serverWorld.get(kPlayer, kPosition) = Position{kX, kY};
        for (int step = 0; step < 60; ++step) {
            scenario.step(Steer{});
        }
        RAWFRAME_EXPECT(kMirrored() == kWithin(kX, kY));
    }
}

RAWFRAME_TEST(ARetirementIsNotAnswered) {
    // Twenty props mirrored, then destroyed at once: the client lets each
    // go and sends nothing back for it.
    Scenario scenario{{}};
    const auto kPosition = *scenario.schema->key<Position>();
    std::vector<world::EntityHandle> props;
    for (int index = 0; index < 20; ++index) {
        props.push_back(*scenario.serverWorld.create());
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(props.back(), kPosition, Position{static_cast<float>(index), 0}).has_value());
    }
    for (int step = 0; step < 60; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 21);
    for (const world::EntityHandle kProp : props) {
        RAWFRAME_EXPECT(scenario.serverWorld.destroy(kProp).has_value());
    }
    const std::uint64_t kBefore = scenario.clientTransport->statistics().streamBytesSent;
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.mirrored() == 1);
    RAWFRAME_EXPECT(scenario.clientTransport->statistics().streamBytesSent == kBefore);
}

RAWFRAME_TEST(AnAttemptEndedUnansweredIsAskedAgainFromNothing) {
    // A client whose hello the server did not hear in its admission
    // time ends unanswered, no refusal; asked again, it is not ended, and
    // is admitted.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    scenario.clock.advance(MonotonicDuration::fromSeconds(3));
    scenario.client->pump();
    RAWFRAME_EXPECT(scenario.client->ended() && !scenario.client->admitted() &&
                    !scenario.client->rejection().has_value() && !scenario.client->termination().has_value());
    RAWFRAME_EXPECT(
        scenario.client
            ->connect({"server"},
                      network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
            .has_value());
    RAWFRAME_EXPECT(!scenario.client->ended());
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{1, 0});
    }
    RAWFRAME_EXPECT(scenario.client->admitted() && scenario.mirrored() == 1);
}

RAWFRAME_TEST(WhatNothingWroteIsNeitherEncodedNorComparedAgain) {
    // A hundred props nothing moves, each aiming at the first, beside a player
    // that moves every tick: once sent, the props sleep, their values taken
    // whole from the publish before; a write to one of them wakes the rows
    // counted with it, and the client hears the new value.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kAim = *scenario.schema->key<Aim>();
    std::vector<world::EntityHandle> props;
    const auto kProp = [&] {
        const auto kIndex = static_cast<float>(props.size());
        props.push_back(*scenario.serverWorld.create());
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(props.back(), kPosition, Position{kIndex, 0}).has_value() &&
            scenario.serverWorld.insert(props.back(), kAim, Aim{.target = props[0], .range = kIndex}).has_value());
    };
    while (props.size() < 100) {
        kProp();
    }
    for (int step = 0; step < 40; ++step) {
        scenario.step(Steer{1, 0});
    }
    RAWFRAME_EXPECT(scenario.client->admitted() && scenario.mirrored() == 101);
    const auto kBefore = scenario.server->statistics();
    for (int step = 0; step < 20; ++step) {
        scenario.step(Steer{1, 0});
    }
    const auto kAfter = scenario.server->statistics();
    // Twenty publishes: the props' two hundred values dormant in each, the
    // player's two encoded in each.
    RAWFRAME_EXPECT(kAfter.valuesDormant - kBefore.valuesDormant == 20 * 200);
    RAWFRAME_EXPECT(kAfter.valuesEncoded - kBefore.valuesEncoded == 20 * 2);
    // Written, it wakes, and the client sees it.
    *scenario.serverWorld.get(props[7], kPosition) = Position{500, 0};
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{1, 0});
    }
    RAWFRAME_EXPECT(std::ranges::contains(scenario.othersAt(), 500.0F) &&
                    !std::ranges::contains(scenario.othersAt(), 7.0F));
    RAWFRAME_EXPECT(scenario.server->statistics().valuesEncoded - kAfter.valuesEncoded ==
                    (10 * 2) + world::ColumnChunk::kBlockRows);
    // As more come, the World moves them all in memory. Those that sleep are
    // encoded for each client still, since they name an entity: from where
    // they lie now.
    while (props.size() < 140) {
        kProp();
    }
    for (int step = 0; step < 20; ++step) {
        scenario.step(Steer{1, 0});
    }
    float ranges = 0;
    std::size_t aiming = 0;
    world::Query<world::Read<Aim>>::resolve(*scenario.schema)
        ->forEach(scenario.clientWorld, [&](world::EntityHandle, const Aim& aim) {
            ranges += aim.range;
            aiming += aim.target.isNull() ? 0 : 1;
        });
    RAWFRAME_EXPECT(aiming == 140 && ranges == 139 * 70);
}
