// What a client shows between the ticks it hears of, over loopback: remote
// entities interpolated a little in the past, and what interpolation does
// not show, the player's own pose above all, drawn a tick late between its
// last two values; and the server's tick it says it shows.

#include "replication_scenario.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scenario;

RAWFRAME_TEST(RemoteEntitiesAreShownBetweenStates) {
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(30),
                       .jitter = MonotonicDuration::fromMilliseconds(20),
                       .datagramLossPerMillion = 100'000,
                       .seed = 11},
                      {.interpolating = true, .stepLength = MonotonicDuration{8'333'333}}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kSteer = *scenario.schema->key<Steer>();
    // Props moving steadily, each known by its y.
    std::vector<world::EntityHandle> props;
    for (int index = 0; index < 5; ++index) {
        props.push_back(*scenario.serverWorld.create());
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(props.back(), kPosition, Position{0, static_cast<float>(index)}).has_value());
        RAWFRAME_EXPECT(scenario.serverWorld.insert(props.back(), kSteer, Steer{0.5F, 0}).has_value());
    }
    // Where each prop truly was after each server tick.
    std::map<std::uint64_t, std::vector<float>> truth;
    const auto kStep = [&] {
        const std::uint64_t kRan = scenario.tick.value;
        scenario.step(Steer{});
        std::vector<float>& at = truth[kRan];
        for (const world::EntityHandle kProp : props) {
            at.push_back(scenario.serverWorld.get(kProp, kPosition)->x);
        }
    };
    for (int step = 0; step < 90; ++step) {
        kStep();
        scenario.betweenTicks(MonotonicDuration{8'333'334});
    }
    // Shown exactly where each prop was at the moment shown, which the
    // client shows at twice the tick rate, so half the time between ticks,
    // though states arrive late, jittered, and not at all.
    double worst = 0;
    int compared = 0;
    for (int step = 0; step < 120; ++step) {
        if (step % 2 == 0) {
            kStep();
        } else {
            scenario.betweenTicks(MonotonicDuration{8'333'334});
        }
        const std::optional<double> kPerceived = scenario.client->perceivedTick();
        RAWFRAME_EXPECT(kPerceived.has_value());
        if (!kPerceived.has_value()) {
            return;
        }
        RAWFRAME_EXPECT(scenario.client->shownMoment() == *kPerceived);
        const auto kBase = static_cast<std::uint64_t>(*kPerceived);
        const double kFraction = *kPerceived - static_cast<double>(kBase);
        const auto kBefore = truth.find(kBase);
        const auto kAfter = truth.find(kBase + 1);
        RAWFRAME_EXPECT(kBefore != truth.end() && kAfter != truth.end());
        if (kBefore == truth.end() || kAfter == truth.end()) {
            return;
        }
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& shown) {
            if (entity == scenario.client->owned()) {
                return;
            }
            const auto kIndex = static_cast<std::size_t>(shown.y);
            const double kTrue =
                kBefore->second[kIndex] + ((kAfter->second[kIndex] - kBefore->second[kIndex]) * kFraction);
            worst = std::max(worst, std::abs(shown.x - kTrue));
            ++compared;
        });
    }
    RAWFRAME_EXPECT(compared == 600);
    RAWFRAME_EXPECT(worst < 0.001);
    // The moment shown is the delay behind the newest state, give or take
    // the network's jitter.
    const double kBehind = static_cast<double>(scenario.client->serverTick()) - *scenario.client->perceivedTick();
    RAWFRAME_EXPECT(kBehind > 4 && kBehind < 9);
    RAWFRAME_EXPECT(scenario.client->interpolationStatistics().blended > 500);
}

RAWFRAME_TEST(LocalPlayDrawsThePlayerBetweenItsTicks) {
    // Local play's shape: the player predicted, the rest interpolated,
    // drawn twice a tick. Without blending the player steps a whole move
    // on one frame and none on the next; with it, half on each.
    for (const bool kBlending : {false, true}) {
        Scenario scenario{{},
                          {.predicting = true,
                           .interpolating = true,
                           .blending = kBlending,
                           .stepLength = MonotonicDuration{8'333'333}}};
        const auto kPosition = *scenario.schema->key<Position>();
        const auto kSteer = *scenario.schema->key<Steer>();
        const world::EntityHandle kProp = *scenario.serverWorld.create();
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kPosition, Position{0, 5}).has_value());
        RAWFRAME_EXPECT(scenario.serverWorld.insert(kProp, kSteer, Steer{0.5F, 0}).has_value());
        const auto kShown = [&] {
            const Position* shown = scenario.clientWorld.get(scenario.client->owned(), kPosition);
            return shown == nullptr ? -1.0F : shown->x;
        };
        for (int step = 0; step < 60; ++step) {
            scenario.step(Steer{1, 0});
            scenario.betweenTicks(MonotonicDuration{8'333'334});
        }
        int even = 0;
        float last = kShown();
        for (int frame = 0; frame < 60; ++frame) {
            if (frame % 2 == 0) {
                scenario.step(Steer{1, 0});
            } else {
                scenario.betweenTicks(MonotonicDuration{8'333'334});
            }
            even += std::abs(kShown() - last - 0.5F) < 0.001F ? 1 : 0;
            last = kShown();
        }
        const auto kStatistics = scenario.client->interpolationStatistics();
        RAWFRAME_EXPECT(kBlending ? even == 60 : even == 0);
        RAWFRAME_EXPECT(kBlending ? kStatistics.tickBlended >= 30 : kStatistics.tickBlended == 0);
        // The prop, not the player's own, is interpolated as ever.
        RAWFRAME_EXPECT(kStatistics.blended > 30);
    }
}

RAWFRAME_TEST(WithoutInterpolationEntitiesAreDrawnATickLate) {
    Scenario scenario{{}, {.blending = true, .stepLength = MonotonicDuration{8'333'333}}};
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kSteer = *scenario.schema->key<Steer>();
    // Props moving steadily, each known by its y.
    std::vector<world::EntityHandle> props;
    for (int index = 0; index < 3; ++index) {
        props.push_back(*scenario.serverWorld.create());
        RAWFRAME_EXPECT(
            scenario.serverWorld.insert(props.back(), kPosition, Position{0, static_cast<float>(index)}).has_value());
        RAWFRAME_EXPECT(scenario.serverWorld.insert(props.back(), kSteer, Steer{0.5F, 0}).has_value());
    }
    const auto kShown = [&] {
        std::map<float, float> shown;
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity != scenario.client->owned()) {
                shown[position.y] = position.x;
            }
        });
        return shown;
    };
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
        scenario.betweenTicks(MonotonicDuration{8'333'334});
    }
    // Half a move a tick, drawn twice a tick: a quarter a frame, every one.
    std::map<float, float> last = kShown();
    int even = 0;
    for (int frame = 0; frame < 40; ++frame) {
        if (frame % 2 == 0) {
            scenario.step(Steer{});
        } else {
            scenario.betweenTicks(MonotonicDuration{8'333'334});
        }
        const std::map<float, float> kNow = kShown();
        for (const auto& [kY, kX] : kNow) {
            even += last.contains(kY) && std::abs(kX - last.at(kY) - 0.25F) < 0.001F ? 1 : 0;
        }
        last = kNow;
    }
    RAWFRAME_EXPECT(even == 120);
    // A prop that goes, and one that comes far away: the newcomer is
    // drawn where it is from its first frame, never slid there.
    RAWFRAME_EXPECT(scenario.serverWorld.destroy(props[0]).has_value());
    const world::EntityHandle kNewcomer = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kNewcomer, kPosition, Position{100, 0}).has_value());
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kNewcomer, kSteer, Steer{0.5F, 0}).has_value());
    bool slid = false;
    bool arrived = false;
    for (int frame = 0; frame < 20; ++frame) {
        if (frame % 2 == 0) {
            scenario.step(Steer{});
        } else {
            scenario.betweenTicks(MonotonicDuration{8'333'334});
        }
        auto query = world::Query<world::Read<Position>>::resolve(*scenario.schema);
        query->forEach(scenario.clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity != scenario.client->owned() && position.y == 0) {
                slid = slid || (position.x > 50 && position.x < 100);
                arrived = arrived || position.x >= 100;
            }
        });
    }
    RAWFRAME_EXPECT(arrived && !slid);
}

RAWFRAME_TEST(AnEntitysValuesShareTheBudgetsTurn) {
    // Four movers whose place and direction both change every tick, and room
    // for three values a publish: an entity's two go together and not each at
    // its own turn, so they are shown of one moment, and evenly.
    for (const bool kInterpolating : {false, true}) {
        Scenario scenario{{},
                          {.stateBytesPerPublish = 90,
                           .interpolating = kInterpolating,
                           .blending = true,
                           .shownBetween = {Position::kComponentTypeId, Steer::kComponentTypeId},
                           .stepLength = MonotonicDuration{16'666'667}}};
        const auto kPosition = *scenario.schema->key<Position>();
        const auto kSteer = *scenario.schema->key<Steer>();
        std::array<world::EntityHandle, 4> movers;
        for (world::EntityHandle& mover : movers) {
            mover = *scenario.serverWorld.create();
            RAWFRAME_EXPECT(scenario.serverWorld.insert(mover, kPosition, Position{}).has_value());
            RAWFRAME_EXPECT(scenario.serverWorld.insert(mover, kSteer, Steer{}).has_value());
        }
        int apart = 0;
        float least = 100;
        float most = 0;
        std::map<world::EntityHandle, float> before;
        for (int ran = 0; ran < 120; ++ran) {
            // The World's own system adds the direction to the place: three
            // times the direction after it, a tick and a half further on.
            for (const world::EntityHandle kMover : movers) {
                const auto kTick = static_cast<float>(ran);
                *scenario.serverWorld.get(kMover, kPosition) = Position{kTick, 0};
                *scenario.serverWorld.get(kMover, kSteer) = Steer{kTick / 2, 0};
            }
            scenario.clock.advance(scenario.stepLength);
            scenario.server->pump(scenario.serverWorld, scenario.tick);
            RAWFRAME_EXPECT(
                scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60)).has_value());
            scenario.betweenTicks(MonotonicDuration{0});
            auto query = world::Query<world::Read<Position>, world::Read<Steer>>::resolve(*scenario.schema);
            query->forEach(scenario.clientWorld,
                           [&](world::EntityHandle entity, const Position& place, const Steer& direction) {
                               if (entity == scenario.client->owned()) {
                                   return;
                               }
                               apart += std::abs(place.x - (3 * direction.dx)) > 0.01F ? 1 : 0;
                               const auto kBefore = before.find(entity);
                               if (ran > 60 && kBefore != before.end()) {
                                   least = std::min(least, place.x - kBefore->second);
                                   most = std::max(most, place.x - kBefore->second);
                               }
                               before[entity] = place.x;
                           });
        }
        std::printf("a mover's steps, interpolated %d: %.3f to %.3f\n", kInterpolating ? 1 : 0, least, most);
        RAWFRAME_EXPECT(before.size() == movers.size() && scenario.server->statistics().recordsDeferred > 0);
        RAWFRAME_EXPECT(apart == 0 && least > 1.4F && most < 1.6F);
    }
}

RAWFRAME_TEST(AnEntityIsShownAsOfOneMoment) {
    // A camera's place changes every tick and its direction only at a cut. The
    // client hears of one, two or three ticks at a time, and draws in between:
    // the two are always those of one moment of the server's.
    for (const bool kInterpolating : {false, true}) {
        for (const int kTicks : {1, 2, 3}) {
            Scenario scenario{{},
                              {.interpolating = kInterpolating,
                               .blending = true,
                               .shownBetween = {Position::kComponentTypeId, Steer::kComponentTypeId},
                               .stepLength = MonotonicDuration{16'666'667}}};
            const auto kPosition = *scenario.schema->key<Position>();
            const auto kSteer = *scenario.schema->key<Steer>();
            const world::EntityHandle kCamera = *scenario.serverWorld.create();
            RAWFRAME_EXPECT(scenario.serverWorld.insert(kCamera, kPosition, Position{}).has_value());
            RAWFRAME_EXPECT(scenario.serverWorld.insert(kCamera, kSteer, Steer{}).has_value());
            for (int step = 0; step < 30; ++step) {
                scenario.step(Steer{});
            }
            std::vector<std::pair<float, float>> truth = {{0.0F, 0.0F}};
            const auto kOfOneMoment = [&truth](float place, float direction) {
                for (std::size_t at = 0; at + 1 < truth.size(); ++at) {
                    const auto [kFrom, kFromDirection] = truth[at];
                    const auto [kTo, kToDirection] = truth[at + 1];
                    const float kShare = kTo == kFrom ? 0 : (place - kFrom) / (kTo - kFrom);
                    if (kShare > -0.001F && kShare < 1.001F && (kTo != kFrom || place == kFrom) &&
                        std::abs(direction - std::lerp(kFromDirection, kToDirection, kShare)) < 0.001F) {
                        return true;
                    }
                }
                return place == truth.back().first && direction == truth.back().second;
            };
            int apart = 0;
            for (int ran = 0; ran < 36;) {
                for (int each = 0; each < kTicks; ++each, ++ran) {
                    // Cuts after a rest and after some ticks of riding on.
                    if (ran % 9 == 4) {
                        const auto kCut = static_cast<float>(1 + (ran / 9));
                        *scenario.serverWorld.get(kCamera, kPosition) = Position{100 * kCut, 0};
                        *scenario.serverWorld.get(kCamera, kSteer) = Steer{kCut, 0};
                    }
                    scenario.clock.advance(scenario.stepLength);
                    scenario.server->pump(scenario.serverWorld, scenario.tick);
                    RAWFRAME_EXPECT(
                        scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60))
                            .has_value());
                    truth.emplace_back(scenario.serverWorld.get(kCamera, kPosition)->x,
                                       scenario.serverWorld.get(kCamera, kSteer)->dx);
                }
                for (int frame = 0; frame < 3; ++frame) {
                    scenario.betweenTicks(MonotonicDuration{frame == 0 ? 0 : 4'000'000});
                    auto query = world::Query<world::Read<Position>, world::Read<Steer>>::resolve(*scenario.schema);
                    query->forEach(
                        scenario.clientWorld,
                        [&](world::EntityHandle entity, const Position& place, const Steer& direction) {
                            apart += entity != scenario.client->owned() && !kOfOneMoment(place.x, direction.dx) ? 1 : 0;
                        });
                }
            }
            RAWFRAME_EXPECT(apart == 0);
            RAWFRAME_EXPECT(scenario.client->interpolationStatistics().blended +
                                scenario.client->interpolationStatistics().tickBlended >
                            0);
        }
    }
}

RAWFRAME_TEST(AClientKnowsTheTickItIsShown) {
    // Joined an hour into the game, with interpolation and without: the
    // server's tick, the interpolation's delay behind the newest heard or
    // that one itself, a tick more each tick.
    for (const bool kInterpolating : {false, true}) {
        Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(30),
                           .jitter = MonotonicDuration::fromMilliseconds(20),
                           .datagramLossPerMillion = 100'000,
                           .seed = 11},
                          {.interpolating = kInterpolating, .stepLength = MonotonicDuration{16'666'667}}};
        scenario.tick.value = 216'000;
        RAWFRAME_EXPECT(scenario.client->shownTick() == 0);
        std::uint64_t last = 0;
        double lastMoment = 0;
        const auto kFollow = [&] {
            const std::uint64_t kShown = scenario.client->shownTick();
            RAWFRAME_EXPECT(kShown >= last && kShown <= scenario.client->serverTick());
            // Its part of a tick is told too, once a state is heard: neither
            // runs on past that, and it does not begin at nought.
            const std::optional<double> kMoment = scenario.client->shownMoment();
            RAWFRAME_EXPECT(kMoment.has_value() == (kShown != 0));
            RAWFRAME_EXPECT(!kMoment.has_value() ||
                            (*kMoment > 215'980 && *kMoment <= static_cast<double>(scenario.client->serverTick())));
            RAWFRAME_EXPECT(kMoment.value_or(0) >= lastMoment);
            lastMoment = kMoment.value_or(0);
            last = kShown;
        };
        for (int step = 0; step < 180; ++step) {
            scenario.step(Steer{});
            kFollow();
        }
        const std::uint64_t kBehind = scenario.client->serverTick() - last;
        RAWFRAME_EXPECT(last > 216'150 && (kInterpolating ? kBehind >= 1 && kBehind < 9 : kBehind == 0));
        // A paused server sends nothing: the moment shown comes to the
        // newest heard and stays, though time goes on.
        for (int step = 0; step < 300; ++step) {
            scenario.betweenTicks(MonotonicDuration{16'666'667});
            kFollow();
        }
        RAWFRAME_EXPECT(last == scenario.client->serverTick() &&
                        scenario.client->shownMoment() == static_cast<double>(last));
        for (int step = 0; step < 180; ++step) {
            scenario.step(Steer{});
            kFollow();
        }
        RAWFRAME_EXPECT(last > 216'330);
    }
}

RAWFRAME_TEST(LocalPlayIsShownWithinTheInterpolationOfItsServer) {
    for (const bool kInterpolating : {false, true}) {
        Scenario scenario{
            {}, {.predicting = true, .interpolating = kInterpolating, .stepLength = MonotonicDuration{16'666'667}}};
        for (int step = 0; step < 120; ++step) {
            scenario.step(Steer{1, 0});
        }
        const std::uint64_t kRan = scenario.tick.value - 1;
        const std::uint64_t kDelay = kInterpolating ? world_replication::InterpolationSettings{}.delay : 0;
        RAWFRAME_EXPECT(scenario.client->shownTick() <= kRan);
        RAWFRAME_EXPECT(scenario.client->shownTick() + kDelay + 1 >= kRan);
    }
}

RAWFRAME_TEST(AClientAdmittedAgainIsShownTheNewSessionsTick) {
    // The server a client comes back to started again, from a tick far
    // below the last it heard.
    Scenario scenario{{}, {.stepLength = MonotonicDuration{16'666'667}}};
    scenario.tick.value = 216'000;
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->shownTick() > 216'000);
    scenario.serverSessions->close(network::ConnectionId{1});
    for (int step = 0; step < 30 && !scenario.client->ended(); ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->ended());
    scenario.tick.value = 10;
    RAWFRAME_EXPECT(
        scenario.client
            ->connect({"server"},
                      network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
            .has_value());
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted());
    RAWFRAME_EXPECT(scenario.client->shownTick() >= 10 && scenario.client->shownTick() < 100);
    RAWFRAME_EXPECT(scenario.client->serverTick() < 100);
}
