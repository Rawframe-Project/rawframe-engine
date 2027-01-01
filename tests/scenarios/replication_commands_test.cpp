// A player's commands from the client World to the server's over
// loopback: taken with the player and tick, bounded a tick, struck when
// misshapen, and dropped with a player gone before they are taken. And the
// game's messages the other way, to each connection their audience holds.

#include "replication_scenario.h"

#include <cstdint>
#include <iterator>
#include <memory>

using namespace rawframe;
using namespace rawframe::scenario;

RAWFRAME_TEST(APlayersCommandsReachTheServerCheckedAndBounded) {
    // A command of a kind the game declares, at its exact size, is
    // taken with its player and the tick it arrived before; past the
    // commands a tick takes of one connection each waits its turn; one
    // of another kind or size strikes the connection; one whose player is
    // gone by the take is no one's.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.commandForms = {{.size = 4}, {.size = 8}}}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
    RAWFRAME_EXPECT(scenario.client->admitted() && !kPlayer.isNull());
    const auto kSend = [&](std::uint32_t kind, std::size_t size, std::byte fill) {
        return scenario.client->sendCommand({.kind = kind, .value = std::vector<std::byte>(size, fill)}).has_value();
    };
    RAWFRAME_EXPECT(kSend(0, 4, std::byte{1}) && kSend(1, 8, std::byte{2}) && kSend(0, 4, std::byte{3}));
    for (int step = 0; step < 5; ++step) {
        scenario.step(Steer{});
    }
    std::vector<world_replication::ReceivedCommand> taken;
    scenario.server->takeCommands(taken);
    RAWFRAME_EXPECT(taken.size() == 3 && scenario.client->statistics().commandsSent == 3);
    if (taken.size() == 3) {
        RAWFRAME_EXPECT(taken[0].player == kPlayer && taken[0].kind == 0 && taken[0].value[0] == std::byte{1});
        RAWFRAME_EXPECT(taken[1].kind == 1 && taken[1].value.size() == 8 && taken[2].value[0] == std::byte{3});
        RAWFRAME_EXPECT(taken[0].tick.value > 30 && taken[0].tick.value <= scenario.tick.value);
    }
    // Taken once.
    taken.clear();
    scenario.server->takeCommands(taken);
    RAWFRAME_EXPECT(taken.empty());
    // Seventy for one tick, as after a server that stood still: thirty-two are
    // taken, however often the host takes them, and the rest in the ticks after
    // it, in the order they were sent.
    for (int command = 0; command < 70; ++command) {
        RAWFRAME_EXPECT(kSend(0, 4, static_cast<std::byte>(command)));
    }
    for (int pump = 0; pump < 20; ++pump) {
        scenario.clock.advance(MonotonicDuration::fromMilliseconds(4));
        scenario.server->pump(scenario.serverWorld, scenario.tick);
        scenario.server->takeCommands(taken);
    }
    RAWFRAME_EXPECT(taken.size() == 32);
    for (int step = 0; step < 4; ++step) {
        scenario.step(Steer{});
        scenario.server->takeCommands(taken);
    }
    RAWFRAME_EXPECT(taken.size() == 70 && scenario.server->statistics().commandsLimited == 0 &&
                    scenario.server->statistics().commandsTaken == 73);
    for (std::size_t index = 0; index < taken.size(); ++index) {
        RAWFRAME_EXPECT(taken[index].value[0] == static_cast<std::byte>(index));
        RAWFRAME_EXPECT(taken[index].tick.value == taken[0].tick.value + (index / 32));
    }
    // A kind the game does not declare, and a declared one at another size.
    RAWFRAME_EXPECT(kSend(2, 4, std::byte{5}) && kSend(1, 4, std::byte{6}));
    for (int step = 0; step < 5; ++step) {
        scenario.step(Steer{});
    }
    taken.clear();
    scenario.server->takeCommands(taken);
    RAWFRAME_EXPECT(taken.empty() && scenario.server->statistics().strikes == 2 &&
                    scenario.firstPlayerPosition() != nullptr);
    // A player gone before the game takes its commands asked for nothing.
    RAWFRAME_EXPECT(kSend(0, 4, std::byte{7}));
    for (int step = 0; step < 5; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.server->terminate(scenario.serverWorld, kPlayer, {}));
    scenario.server->takeCommands(taken);
    RAWFRAME_EXPECT(taken.empty() && scenario.server->statistics().commandsTaken == 74);
}

namespace {

/// A player who sends `each` commands of `size` bytes a tick to a server whose
/// World runs its ticks, or stands.
struct Sender {
    std::size_t size;
    int each;
    Scenario scenario;
    std::vector<world_replication::ReceivedCommand> taken;

    using Between = std::function<std::unique_ptr<network::Provider>(std::unique_ptr<network::Provider>)>;
    Sender(std::size_t bytes, int count, int latency = 1, Between between = {})
        : size(bytes), each(count), scenario{{.latency = MonotonicDuration::fromMilliseconds(latency)},
                                             {.between = std::move(between), .commandForms = {{.size = bytes}}}} {
        for (int step = 0; step < 30; ++step) {
            scenario.step(Steer{});
        }
    }
    /// No input goes with these: one that finds its session ended is refused.
    void step(bool sends, bool pumps = true, bool runs = true) {
        for (int command = 0; sends && command < each; ++command) {
            static_cast<void>(scenario.client->sendCommand({.kind = 0, .value = std::vector<std::byte>(size)}));
        }
        scenario.clock.advance(scenario.stepLength);
        if (pumps) {
            scenario.server->pump(scenario.serverWorld, scenario.tick);
            scenario.server->takeCommands(taken);
        }
        if (runs) {
            RAWFRAME_EXPECT(
                scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60)).has_value());
        }
        scenario.client->pump();
    }
};

} // namespace

namespace {

/// A transport that can have a peer wait, and says for how many streams it does. It
/// receives by itself (`receive`), as QUIC does while a server stands.
class Holding final : public Through {
public:
    Holding(std::unique_ptr<network::Provider> beneath, int& held) noexcept
        : Through(std::move(beneath)), held_(&held) {
    }
    bool hold(network::ConnectionId, network::StreamId, bool held) noexcept override {
        *held_ += held ? 1 : -1;
        return true;
    }
    void receive() {
        static_cast<void>(Through::poll(received_, SIZE_MAX));
    }
    std::size_t poll(std::vector<network::Event>& into, std::size_t) override {
        receive();
        const std::size_t kCount = received_.size();
        into.insert(into.end(), std::move_iterator{received_.begin()}, std::move_iterator{received_.end()});
        received_.clear();
        return kCount;
    }

private:
    int* held_;
    std::vector<network::Event> received_;
};

} // namespace

RAWFRAME_TEST(AFullLaneHoldsItsSenderBackButNotWhileTheWorldStands) {
    // A server that takes 32 a tick is sent 60: what has no room waits, nothing is
    // lost and nobody is blamed.
    int held = 0;
    Holding* transport = nullptr;
    Sender sender{1, 60, 1, [&](std::unique_ptr<network::Provider> beneath) {
                      auto made = std::make_unique<Holding>(std::move(beneath), held);
                      transport = made.get();
                      return made;
                  }};
    const auto kStand = [&](int steps) {
        sender.step(false, true, false);
        for (int step = 0; step < steps; ++step) {
            sender.step(true, false, false);
            transport->receive();
        }
    };
    for (int step = 0; step < 100; ++step) {
        sender.step(true);
    }
    RAWFRAME_EXPECT(held == 1 && sender.scenario.server->connections() == 1 &&
                    sender.scenario.server->statistics().commandsLimited == 0 &&
                    sender.scenario.server->statistics().strikes == 0);
    // It goes on as soon as there is room again, and every one is taken.
    for (int step = 0; step < 120; ++step) {
        sender.step(false);
    }
    RAWFRAME_EXPECT(held == 0 && sender.taken.size() == 6000);
    // Nor is any lost, or anyone blamed, of more than eight pumps read that came
    // while the server stood, though it wakes to a World that stands a little longer.
    kStand(200);
    for (int step = 0; step < 410; ++step) {
        sender.step(false, true, step >= 10);
    }
    RAWFRAME_EXPECT(held == 0 && sender.taken.size() == 18'000 && sender.scenario.server->takeCommandsLost().empty());
    // A World that stands for long has nobody wait, who would give the lane up: also
    // then, more than some pumps read strikes nobody.
    kStand(200);
    for (int step = 0; step < 3600; ++step) {
        sender.step(step % 60 == 0, true, false);
    }
    RAWFRAME_EXPECT(held == 0 && sender.scenario.server->connections() == 1 &&
                    sender.scenario.server->takeCommandsLost().size() == 1);
}

RAWFRAME_TEST(MoreCommandsThanAreTakenEndTheConnection) {
    // A lane that cannot keep its promise for a second ends: by the number that
    // waits, and by their bytes well before that. Fewer in a pump than strikes,
    // so that nothing else ends it.
    struct Kind {
        std::size_t size;
        int each;
        int steps;
    };
    for (const Kind& kKind :
         {Kind{.size = 1, .each = 250, .steps = 70}, Kind{.size = 1024, .each = 100, .steps = 70}}) {
        Sender sender{kKind.size, kKind.each};
        for (int step = 0; step < kKind.steps && sender.scenario.server->connections() == 1; ++step) {
            sender.step(true);
        }
        RAWFRAME_EXPECT(sender.scenario.server->connections() == 0 &&
                        sender.scenario.server->statistics().strikes == 0 &&
                        sender.scenario.server->takeCommandsLost().size() == 1);
    }
}

RAWFRAME_TEST(APlayerStaysWhoSendsWhileTheWorldOrTheServerStands) {
    // The World stands for a minute, as a paused game: what has no room is lost,
    // told once, and the player plays on.
    Sender paused{1, 1};
    for (int step = 0; step < 3600; ++step) {
        paused.step(true, true, false);
    }
    RAWFRAME_EXPECT(paused.scenario.server->connections() == 1 && paused.taken.size() == 32 &&
                    paused.scenario.server->takeCommandsLost().size() == 1);
    for (int step = 0; step < 60; ++step) {
        paused.step(true);
    }
    RAWFRAME_EXPECT(paused.scenario.server->connections() == 1 && paused.taken.size() > 32 + 1024 &&
                    paused.scenario.server->takeCommandsLost().empty());
    // The server stands for two seconds while eight full commands a tick arrive,
    // from a tenth of a second away and back.
    Sender stalled{1024, 8, 50};
    for (int step = 0; step < 120; ++step) {
        stalled.step(true, false, false);
    }
    for (int step = 0; step < 60; ++step) {
        stalled.step(true);
    }
    RAWFRAME_EXPECT(stalled.scenario.server->connections() == 1 && stalled.scenario.server->statistics().strikes == 0);
}

RAWFRAME_TEST(AMisshapenValueIsRefusedWholeAndStrikesItsSender) {
    // A command with a truth of two and an input with a number that is not
    // finite are never the game's to read, and strike who sent them; what is
    // whole beside them is taken as ever.
    using world_replication::WireKind;
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.commandForms = {{.size = 1, .fields = {{0, WireKind::Bool}}}}}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.client->admitted());
    for (const std::uint8_t kTruth : {1, 2, 0}) {
        RAWFRAME_EXPECT(scenario.client->sendCommand({.kind = 0, .value = {std::byte{kTruth}}}).has_value());
    }
    for (int step = 0; step < 5; ++step) {
        scenario.step(Steer{});
    }
    std::vector<world_replication::ReceivedCommand> taken;
    scenario.server->takeCommands(taken);
    RAWFRAME_EXPECT(taken.size() == 2 && scenario.server->statistics().strikes == 1);
    RAWFRAME_EXPECT(taken.size() == 2 && taken[0].value[0] == std::byte{1} && taken[1].value[0] == std::byte{0});

    const std::uint64_t kRefused = scenario.server->statistics().inputsRefused;
    scenario.step(Steer{.dx = 1, .dy = std::numeric_limits<float>::quiet_NaN()});
    for (int step = 0; step < 10; ++step) {
        scenario.step(Steer{});
        // Not half of it either.
        const Steer* const kHeld =
            scenario.serverWorld.get(scenario.server->player(network::ConnectionId{1}), *scenario.schema->key<Steer>());
        RAWFRAME_EXPECT(kHeld != nullptr && kHeld->dx == 0 && kHeld->dy == 0);
    }
    RAWFRAME_EXPECT(scenario.server->statistics().inputsRefused > kRefused &&
                    scenario.server->statistics().strikes > 1);
}

RAWFRAME_TEST(MisshapenCommandsStrikeAPlayerOutOfTheWorld) {
    // The eighth misshapen command closes the connection
    // and takes its player out of the World, as misshapen input does.
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)}, {.commandForms = {{.size = 4}}}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
    RAWFRAME_EXPECT(scenario.client->admitted() && !kPlayer.isNull());
    for (std::uint64_t strike = 0; strike < network::kMaximumStrikes; ++strike) {
        static_cast<void>(scenario.client->sendCommand({.kind = 0, .value = std::vector<std::byte>(2)}));
        for (int step = 0; step < 3; ++step) {
            scenario.clock.advance(scenario.stepLength);
            scenario.server->pump(scenario.serverWorld, scenario.tick);
            RAWFRAME_EXPECT(
                scenario.schedule->runTick(scenario.serverWorld, scenario.tick, *world::TickRate::of(60)).has_value());
            scenario.client->pump();
        }
    }
    RAWFRAME_EXPECT(scenario.server->statistics().strikes == network::kMaximumStrikes);
    RAWFRAME_EXPECT(!scenario.serverWorld.alive(kPlayer) && scenario.server->connections() == 0);
}

namespace {

/// The values of the four-byte game messages a client heard, in order.
struct Heard final : world_replication::MessageSink {
    std::vector<std::uint32_t> values;

    void deliver(world_replication::ReceivedMessage message) noexcept override {
        std::uint32_t value = 0;
        if (message.value.size() == sizeof value) {
            std::memcpy(&value, message.value.data(), sizeof value);
        }
        values.push_back(value);
    }
};

} // namespace

RAWFRAME_TEST(AMessageReachesEachConnectionItsAudienceHoldsOnce) {
    // Two players far apart, each with an entity near it: a message to
    // everyone reaches both, one to who sees an entity reaches only the
    // player whose interest holds it (and an entity's own player), and one
    // to a component's holders reaches only the player holding it.
    Heard first;
    Heard second;
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20)},
                      {.interest = world_replication::InterestSettings{.position = Position::kComponentTypeId,
                                                                       .axes = {{offsetof(Position, x), WireKind::F32},
                                                                                {offsetof(Position, y), WireKind::F32}},
                                                                       .radius = 10,
                                                                       .leaveRadius = 12},
                       .messages = &first}};
    world::World secondWorld{scenario.schema};
    auto transport = *scenario.network.provider(kTransport);
    auto sessions = *network::Sessions::client(
        *transport, scenario.clock, {.profile = kSessions, .lanes = lanesFor({.messages = &second}), .seed = 3});
    auto client = *world_replication::ReplicationClient::create(
        *sessions,
        secondWorld,
        {.table = {.components = {positionCodec(), steerCodec(), aimCodec()}},
         .input = steerCodec(),
         .messages = &second});
    RAWFRAME_EXPECT(
        client
            ->connect({"server"},
                      network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
            .has_value());
    const auto kPosition = *scenario.schema->key<Position>();
    const auto kSteps = [&](int count) {
        for (int step = 0; step < count; ++step) {
            scenario.step(Steer{});
            client->pump();
            if (client->admitted()) {
                Steer still{};
                RAWFRAME_EXPECT(client->submitInput(std::as_bytes(std::span{&still, 1})).has_value());
            }
        }
    };
    kSteps(20);
    const world::EntityHandle kOne = scenario.server->player(network::ConnectionId{1});
    const world::EntityHandle kTwo = scenario.server->player(network::ConnectionId{2});
    RAWFRAME_EXPECT(!kOne.isNull() && !kTwo.isNull() && kOne != kTwo);
    if (kOne.isNull() || kTwo.isNull()) {
        return;
    }
    *scenario.serverWorld.get(kOne, kPosition) = Position{0, 0};
    *scenario.serverWorld.get(kTwo, kPosition) = Position{100, 0};
    const world::EntityHandle kNearOne = *scenario.serverWorld.create();
    RAWFRAME_EXPECT(scenario.serverWorld.insert(kNearOne, kPosition, Position{5, 0}).has_value());
    RAWFRAME_EXPECT(
        scenario.serverWorld.insert(kTwo, *scenario.schema->key<Aim>(), Aim{.target = {}, .range = 1}).has_value());
    kSteps(30);
    const auto kPost = [&](std::uint32_t value,
                           world_replication::Audience audience,
                           world::EntityHandle entity = {},
                           schema::ComponentTypeId holding = {}) {
        world_replication::PostedMessage message{.player = entity,
                                                 .kind = 0,
                                                 .value = std::vector<std::byte>(sizeof value),
                                                 .audience = audience,
                                                 .holding = holding};
        std::memcpy(message.value.data(), &value, sizeof value);
        scenario.server->post(scenario.serverWorld, message);
    };
    using world_replication::Audience;
    kPost(1, Audience::Everyone);
    kPost(2, Audience::Seeing, kNearOne);
    kPost(3, Audience::Seeing, kTwo);
    kPost(4, Audience::Holding, {}, Aim::kComponentTypeId);
    kPost(5, Audience::Player, kOne);
    kSteps(10);
    RAWFRAME_EXPECT((first.values == std::vector<std::uint32_t>{1, 2, 5}));
    RAWFRAME_EXPECT((second.values == std::vector<std::uint32_t>{1, 3, 4}));
    RAWFRAME_EXPECT(scenario.server->statistics().messagesSent == 6 &&
                    scenario.server->statistics().messagesUndelivered == 0);
}

RAWFRAME_TEST(UnreliableMessagesAndCommandsAreTakenOnceAndOrderedOnesNeverGoBack) {
    // Over a link that reorders and duplicates datagrams: kind 0 travels
    // unreliably and kind 1 unreliably ordered, each way. Each record is
    // taken at most once; an ordered kind is never taken older than the
    // newest of it already taken; the guaranteed kind 2 still arrives whole
    // and in order.
    using world_replication::Delivery;
    const std::vector<Delivery> kDeliveries = {Delivery::Unreliable, Delivery::UnreliableOrdered};
    Heard heard;
    Scenario scenario{{.latency = MonotonicDuration::fromMilliseconds(20),
                       .jitter = MonotonicDuration::fromMilliseconds(30),
                       .datagramDuplicatePerMillion = 300'000,
                       .seed = 11},
                      {.commandForms = {{.size = 4}, {.size = 4}, {.size = 4}},
                       .messages = &heard,
                       .messageDeliveries = kDeliveries,
                       .commandDeliveries = kDeliveries}};
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
    }
    const world::EntityHandle kPlayer = scenario.server->player(network::ConnectionId{1});
    RAWFRAME_EXPECT(scenario.client->admitted() && !kPlayer.isNull());
    const auto kBytes = [](std::uint32_t value) {
        std::vector<std::byte> bytes(sizeof value);
        std::memcpy(bytes.data(), &value, sizeof value);
        return bytes;
    };
    // Forty of each kind each way, one of each a step, valued kind * 1000 +
    // the step.
    std::vector<world_replication::ReceivedCommand> taken;
    for (std::uint32_t step = 1; step <= 40; ++step) {
        for (std::uint32_t kind = 0; kind < 3; ++kind) {
            RAWFRAME_EXPECT(
                scenario.client->sendCommand({.kind = kind, .value = kBytes(kind * 1000 + step)}).has_value());
            scenario.server->post(
                scenario.serverWorld,
                world_replication::PostedMessage{.player = kPlayer, .kind = kind, .value = kBytes(kind * 1000 + step)});
        }
        scenario.step(Steer{});
        scenario.server->takeCommands(taken);
    }
    for (int step = 0; step < 30; ++step) {
        scenario.step(Steer{});
        scenario.server->takeCommands(taken);
    }
    std::vector<std::uint32_t> commandValues;
    for (const world_replication::ReceivedCommand& command : taken) {
        std::uint32_t value = 0;
        std::memcpy(&value, command.value.data(), sizeof value);
        RAWFRAME_EXPECT(value / 1000 == command.kind);
        commandValues.push_back(value);
    }
    // Per kind: no value twice; the ordered kind ascending; the guaranteed
    // kind all forty, in order. Nothing is lost on this link, so the
    // unreliable kind is all forty in some order.
    const auto kOf = [](const std::vector<std::uint32_t>& values, std::uint32_t kind) {
        std::vector<std::uint32_t> of;
        for (const std::uint32_t kValue : values) {
            if (kValue / 1000 == kind) {
                of.push_back(kValue % 1000);
            }
        }
        return of;
    };
    std::vector<std::uint32_t> every(40);
    for (std::uint32_t at = 0; at < 40; ++at) {
        every[at] = at + 1;
    }
    for (const std::vector<std::uint32_t>* kValues : {&commandValues, &heard.values}) {
        std::vector<std::uint32_t> loose = kOf(*kValues, 0);
        std::ranges::sort(loose);
        RAWFRAME_EXPECT(loose == every);
        const std::vector<std::uint32_t> kOrdered = kOf(*kValues, 1);
        RAWFRAME_EXPECT(!kOrdered.empty() && std::ranges::is_sorted(kOrdered) &&
                        std::ranges::adjacent_find(kOrdered) == kOrdered.end() && kOrdered.back() == 40);
        RAWFRAME_EXPECT(kOf(*kValues, 2) == every);
    }
    // The link did reorder and duplicate: some were dropped as stale.
    RAWFRAME_EXPECT(scenario.server->statistics().commandsStale > 0 &&
                    scenario.client->statistics().messagesDropped > 0);
    // The guaranteed kind sent in a datagram is not how it travels: struck.
    const std::uint64_t kStrikes = scenario.server->statistics().strikes;
    std::array<std::byte, 16> record{};
    network::Writer writer{record};
    const std::vector<std::byte> kValue = kBytes(2001);
    RAWFRAME_EXPECT(world_replication::encodeGameRecord(writer, {.kind = 2, .value = kValue}).has_value());
    RAWFRAME_EXPECT(scenario.clientSessions
                        ->sendDatagram(network::ConnectionId{1},
                                       network::DatagramRecord{.lane = network::DatagramLane::Input,
                                                               .laneEpoch = scenario.client->accept()->inputEpoch,
                                                               .sequence = 100'000,
                                                               .payloadType = world_replication::kGameCommandPayload,
                                                               .payload = writer.written()})
                        .has_value());
    for (int step = 0; step < 5; ++step) {
        scenario.step(Steer{});
    }
    RAWFRAME_EXPECT(scenario.server->statistics().strikes == kStrikes + 1);
}

RAWFRAME_TEST(ASessionAfterAnotherGoesAsTheFirstDid) {
    // A client whose session is lost and that is admitted again, by the same
    // server or by one that started again and counts from a low tick: its
    // input moves its player, it hears what is sent unreliably, and it leads
    // the server by as much, all from the second session's first second.
    using world_replication::Delivery;
    const std::vector<Delivery> kDeliveries = {Delivery::Unreliable, Delivery::UnreliableOrdered};
    for (const bool kRestarted : {false, true}) {
        Heard heard;
        Scenario scenario{
            {.latency = MonotonicDuration::fromMilliseconds(40)},
            {.stepLength = MonotonicDuration{16'666'667}, .messages = &heard, .messageDeliveries = kDeliveries}};
        scenario.tick.value = 216'000;
        struct Second {
            float moved = 0;
            std::size_t heard = 0;
            std::int64_t lead = 0;
            bool operator==(const Second&) const = default;
        };
        // One second from admission, a message of each kind a step.
        const auto kSecondOf = [&](network::ConnectionId connection) {
            for (int step = 0; step < 60 && !scenario.client->admitted(); ++step) {
                scenario.step(Steer{1, 0});
            }
            RAWFRAME_EXPECT(scenario.client->admitted());
            const std::size_t kBefore = heard.values.size();
            for (std::uint32_t step = 0; step < 60; ++step) {
                const world::EntityHandle kPlayer = scenario.server->player(connection);
                for (std::uint32_t kind = 0; kind < 2; ++kind) {
                    std::vector<std::byte> value(sizeof step);
                    std::memcpy(value.data(), &step, sizeof step);
                    scenario.server->post(
                        scenario.serverWorld,
                        world_replication::PostedMessage{.player = kPlayer, .kind = kind, .value = std::move(value)});
                }
                scenario.step(Steer{1, 0});
            }
            const world::EntityHandle kPlayer = scenario.server->player(connection);
            RAWFRAME_EXPECT(!kPlayer.isNull());
            const Position* const kAt = scenario.serverWorld.get(kPlayer, *scenario.schema->key<Position>());
            return Second{.moved = kAt != nullptr ? kAt->x : 0,
                          .heard = heard.values.size() - kBefore,
                          .lead = static_cast<std::int64_t>(scenario.client->nextInputTick()) -
                                  static_cast<std::int64_t>(scenario.tick.value)};
        };
        const Second kFirst = kSecondOf(network::ConnectionId{1});
        RAWFRAME_EXPECT(kFirst.moved > 30 && kFirst.heard > 80 && kFirst.lead > 0);
        // Long enough for its counts to pass all of a second session's.
        for (int more = 0; more < 5; ++more) {
            static_cast<void>(kSecondOf(network::ConnectionId{1}));
        }
        scenario.serverSessions->close(network::ConnectionId{1});
        // Nothing is sent meanwhile: the client hears of the end a while late.
        for (int step = 0; step < 30 && !scenario.client->ended(); ++step) {
            scenario.server->pump(scenario.serverWorld, scenario.tick);
            scenario.betweenTicks(scenario.stepLength);
        }
        RAWFRAME_EXPECT(scenario.client->ended());
        // The server paces its clients every few ticks: each session begins at
        // the same one of them.
        scenario.tick.value = kRestarted ? 60 : (scenario.tick.value / 60 + 1) * 60;
        RAWFRAME_EXPECT(
            scenario.client
                ->connect(
                    {"server"},
                    network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
                .has_value());
        const Second kAgain = kSecondOf(network::ConnectionId{2});
        RAWFRAME_EXPECT(kAgain.moved == kFirst.moved);
        RAWFRAME_EXPECT(kAgain.heard == kFirst.heard);
        RAWFRAME_EXPECT(kAgain.lead == kFirst.lead);
        if (!(kAgain == kFirst)) {
            std::printf("restarted %d: moved %g then %g, heard %zu then %zu, lead %lld then %lld\n",
                        kRestarted ? 1 : 0,
                        static_cast<double>(kFirst.moved),
                        static_cast<double>(kAgain.moved),
                        kFirst.heard,
                        kAgain.heard,
                        static_cast<long long>(kFirst.lead),
                        static_cast<long long>(kAgain.lead));
        }
    }
}
