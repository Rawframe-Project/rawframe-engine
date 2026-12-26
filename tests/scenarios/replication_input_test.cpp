// When a player's commands are played: each in the tick it names, and every tick
// of a client's soon again after it, its server or both stood still, whatever
// its frames, its clock and its link did meanwhile.

#include "rawframe/world_replication/input_clock.h"
#include "replication_scenario.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

using namespace rawframe;
using namespace rawframe::scenario;

RAWFRAME_TEST(ACommandIsPlayedInTheTickItNamesHoweverEarlyItCame) {
    // Commands sent 15 to 30 ticks ahead wait for their ticks and are played
    // there, each once, since the client predicted them there.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted());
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
    const auto* kAfter = scenario.firstPlayerPosition();
    RAWFRAME_EXPECT(kAfter != nullptr && kAfter->x == kX + (16 * kRight.dx));
}

RAWFRAME_TEST(InputPacedFromBurstsAndStallsComesBackOnTime) {
    // A browser page's client: it samples four ticks' input at once
    // each frame, and once it stalls a third of a second and then samples
    // what it owes at once. The server paces by the least lead since its
    // last signal, so bursts arrive on time. It leaves out what it measured
    // while the client was silent for longer than 100 ms, and the client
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
        return kServer.inputsHeld + kServer.inputsNeutral;
    };
    // Bursts of four: settled after a second, none missed after that.
    kPlay(60, 4);
    const std::uint64_t kBurstsSettled = kMissed();
    kPlay(120, 4);
    RAWFRAME_EXPECT(kMissed() == kBurstsSettled);
    // A stall of twenty ticks, then bursts again: what it owed came too
    // late and is missed, and within half a second nothing more is; no
    // sample is left unlabelled for it.
    const std::uint64_t kHeldBefore = scenario.client->statistics().samplesHeldBack;
    kPlay(20, 1000);
    kTick(true);
    kPlay(28, 4);
    const std::uint64_t kStallSettled = kMissed();
    kPlay(240, 4);
    RAWFRAME_EXPECT(kMissed() == kStallSettled);
    RAWFRAME_EXPECT(scenario.client->statistics().samplesHeldBack == kHeldBefore);
    // Stalled again, making up what it owed six samples a frame, two more
    // than a frame's ticks: late until it has, within two seconds, and
    // never early.
    most = 6;
    kPlay(20, 1000);
    kPlay(120, 4);
    const std::uint64_t kSpreadSettled = kMissed();
    kPlay(240, 4);
    RAWFRAME_EXPECT(kMissed() == kSpreadSettled);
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
                                                      Early{60, 20, 200},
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

RAWFRAME_TEST(CommandsCountAgainRightAfterAProgramStood) {
    // Server, client or both stand for a moment, as programs the system holds
    // up do, a few times over; then a tick without its command is rare, however
    // the stops fell among the server's signals. Steps of a millisecond, so that
    // the two iterate at rates of their own and stand up apart.
    struct Stops {
        bool server = false;
        bool client = false;
    };
    constexpr std::array<Stops, 3> kWho = {Stops{true, false}, Stops{false, true}, Stops{true, true}};
    std::uint64_t most = 0;
    for (int at = 0; at < 54; ++at) {
        const Stops kStops = kWho[static_cast<std::size_t>(at % 3)];
        const std::int64_t kStood = 90 + (80 * (at / 3 % 3));
        const std::int64_t kApart = 150 + (70 * (at / 9 % 3));
        const std::int64_t kFrame = at / 27 == 0 ? 17 : 7;
        Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(1)},
                          {.stepLength = MonotonicDuration::fromMilliseconds(1)}};
        world_replication::InputClock pace;
        std::int64_t now = 0;
        std::int64_t ran = 0;
        std::int64_t serverNext = 0;
        std::int64_t clientNext = 5;
        const auto kMissed = [&] {
            const auto kServer = scenario.server->statistics();
            return kServer.inputsHeld + kServer.inputsNeutral;
        };
        const auto kPlay = [&](std::int64_t until) {
            while (now < until) {
                scenario.clock.advance(scenario.stepLength);
                ++now;
                if (now >= serverNext) {
                    serverNext = now + 8;
                    scenario.server->pump(scenario.serverWorld, scenario.tick);
                    // The ticks owed, four at most in an iteration, as a Host's.
                    for (int each = 0; each < 4 && (ran + 1) * 1000 <= now * 60; ++each, ++ran) {
                        RAWFRAME_EXPECT(
                            scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60))
                                .has_value());
                    }
                }
                if (now >= clientNext) {
                    clientNext = now + kFrame;
                    scenario.client->pump();
                    if (!scenario.client->admitted()) {
                        continue;
                    }
                    const execution::MonotonicInstant kNow = scenario.clock.now();
                    const Steer kSteer{.dx = 1, .dy = 0};
                    pace.begin(*scenario.client, {.began = kNow, .heard = kNow, .now = kNow});
                    bool sampled = false;
                    for (; pace.owes(*scenario.client); pace.take()) {
                        sampled = true;
                        RAWFRAME_EXPECT(scenario.client->sampleInput(std::as_bytes(std::span{&kSteer, 1})).has_value());
                    }
                    RAWFRAME_EXPECT(!sampled || scenario.client->sendInputWindow().has_value());
                }
            }
        };
        kPlay(3000 + (at * 7));
        for (int stop = 0; stop < 4; ++stop) {
            serverNext = kStops.server ? now + kStood : serverNext;
            clientNext = kStops.client ? now + kStood + (at % 5 * 4) : clientNext;
            kPlay(now + kStood + kApart);
        }
        // Counted once the ticks that were owed are played.
        const std::uint64_t kSettled = kMissed();
        kPlay(now + 2000);
        most = std::max(most, kMissed() - kSettled);
    }
    RAWFRAME_EXPECT(most <= 4);
}
