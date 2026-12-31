#pragma once

// The replication scenarios' world (replication_test.cpp,
// replication_commands_test.cpp, replication_mappings_test.cpp): a server
// World and a client World over loopback, the client's player steering a
// position the server moves, and what each scenario varies besides the
// network.

#include "rawframe/network_loopback/loopback.h"
#include "rawframe/test/test.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/query.h"
#include "rawframe/world_replication/client.h"
#include "rawframe/world_replication/records.h"
#include "rawframe/world_replication/server.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::scenario {

using execution::ManualClock;
using execution::MonotonicDuration;
using world_replication::ComponentCodec;
using world_replication::WireKind;

struct Position {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("6a1e2f3c-9d84-4b57-a0c6-2e7f1b9d3c85");
    static constexpr std::string_view kComponentName = "scenario.position";
    float x = 0;
    float y = 0;
};

struct Steer {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("c7b3d9e1-5f20-4a86-9e4b-6d1a8c2f7e39");
    static constexpr std::string_view kComponentName = "scenario.steer";
    float dx = 0;
    float dy = 0;
};

/// How much faster than it steers something moves: the server alone changes it,
/// and seldom.
struct Haste {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("51c8e0a7-2b94-4d63-8f1e-7a09d4c6b532");
    static constexpr std::string_view kComponentName = "scenario.haste";
    float more = 0;
};

/// Which entity something aims at: a reference that crosses as the
/// receiver's name for the entity.
struct Aim {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("0e4d7b92-3a61-4f8c-b5d2-9c17e6a04f38");
    static constexpr std::string_view kComponentName = "scenario.aim";
    world::EntityHandle target;
    float range = 0;
};

inline ComponentCodec positionCodec() {
    return {.component = Position::kComponentTypeId,
            .size = sizeof(Position),
            .fields = {{offsetof(Position, x), WireKind::F32}, {offsetof(Position, y), WireKind::F32}}};
}

inline ComponentCodec steerCodec() {
    return {.component = Steer::kComponentTypeId,
            .size = sizeof(Steer),
            .fields = {{offsetof(Steer, dx), WireKind::F32}, {offsetof(Steer, dy), WireKind::F32}}};
}

inline ComponentCodec hasteCodec() {
    return {.component = Haste::kComponentTypeId,
            .size = sizeof(Haste),
            .fields = {{offsetof(Haste, more), WireKind::F32}}};
}

inline ComponentCodec aimCodec() {
    return {.component = Aim::kComponentTypeId,
            .size = sizeof(Aim),
            .fields = {{offsetof(Aim, target), WireKind::Entity}, {offsetof(Aim, range), WireKind::F32}}};
}

inline ComponentCodec jumpsCodec() {
    return {.component = world::Jumps::kComponentTypeId,
            .size = sizeof(world::Jumps),
            .fields = {{offsetof(world::Jumps, count), WireKind::U32}}};
}

inline std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add<Position>().add<Steer>().add<Haste>().add<Aim>().add<world::Jumps>();
    return *builder.freeze();
}

/// Moves everything that steers.
class Move final : public world::System {
public:
    explicit Move(const schema::SchemaRegistry& registry)
        : query_(*world::Query<world::Write<Position>, world::Read<Steer>>::resolve(registry)),
          haste_(*registry.key<Haste>()) {
    }
    result::Status run(world::SystemContext& context) noexcept override {
        query_.forEach(context.world, [&](world::EntityHandle entity, Position& position, const Steer& steer) {
            const Haste* const kHaste = context.world.get(entity, haste_);
            position.x += steer.dx * (1 + (kHaste != nullptr ? kHaste->more : 0));
            position.y += steer.dy;
        });
        return {};
    }
    std::vector<schema::ComponentRuntimeId> reads = {};
    std::vector<schema::ComponentRuntimeId> writes = {};

private:
    world::Query<world::Write<Position>, world::Read<Steer>> query_;
    schema::ComponentKey<Haste> haste_;
};

/// The player's side of Move, for the client to predict with: the same
/// arithmetic on the same values in the same order.
class MovePredictor final : public world_replication::Predictor {
public:
    std::optional<std::span<const std::byte>> get(schema::ComponentTypeId component) const noexcept override {
        if (component == Position::kComponentTypeId && position_.has_value()) {
            return std::as_bytes(std::span{&*position_, 1});
        }
        if (component == Steer::kComponentTypeId) {
            return std::as_bytes(std::span{&steer_, 1});
        }
        if (component == Haste::kComponentTypeId) {
            return std::as_bytes(std::span{&haste_, 1});
        }
        return std::nullopt;
    }
    void rate(world::TickRate) noexcept override {
    }
    result::Status place(std::span<const world_replication::NeighborValue>) override {
        return {};
    }
    result::Status set(schema::ComponentTypeId component, std::optional<std::span<const std::byte>> value) override {
        if (component == Position::kComponentTypeId && !value.has_value()) {
            position_.reset();
        } else if (component == Position::kComponentTypeId && value->size() == sizeof(Position)) {
            std::memcpy(&position_.emplace(), value->data(), sizeof(Position));
        } else if (component == Steer::kComponentTypeId && value.has_value() && value->size() == sizeof steer_) {
            std::memcpy(&steer_, value->data(), sizeof steer_);
        } else if (component == Haste::kComponentTypeId && value.has_value() && value->size() == sizeof haste_) {
            std::memcpy(&haste_, value->data(), sizeof haste_);
        }
        return {};
    }
    result::Status step(std::span<const std::byte> input, world::TickIndex /*tick*/) override {
        std::memcpy(&steer_, input.data(), sizeof steer_);
        if (position_.has_value()) {
            position_->x += steer_.dx * (1 + haste_.more);
            position_->y += steer_.dy;
        }
        return {};
    }

private:
    std::optional<Position> position_ = Position{};
    Steer steer_;
    Haste haste_;
};

constexpr network::ProviderProfile kTransport{.maximumConnections = 8,
                                              .maximumStreamsPerConnection = 4,
                                              .maximumStreamSend = 1024,
                                              .maximumDatagram = 1200,
                                              .maximumQueuedEvents = 4096,
                                              .maximumQueuedBytes = 1 << 20};

constexpr network::SessionProfile kSessions{.maximumSessions = 8,
                                            .maximumPreAdmissionBytes = 4096,
                                            .maximumControlBuffer = 1 << 16,
                                            .maximumFramePayload = 4096,
                                            .maximumDatagramPayload = 1100,
                                            .admissionTimeout = MonotonicDuration{2'000'000'000}};

inline network::Compatibility compatibility() {
    network::Compatibility made{.protocol = network::protocolFingerprint()};
    made.game.bytes.fill(std::byte{7});
    return made;
}

/// A transport that hands everything on to the one beneath it.
class Through : public network::Provider {
public:
    explicit Through(std::unique_ptr<network::Provider> beneath) noexcept : beneath_(std::move(beneath)) {
    }

    result::Status listen(const network::Endpoint& endpoint) override {
        return beneath_->listen(endpoint);
    }
    result::Result<network::ConnectionId> connect(const network::Endpoint& endpoint) override {
        return beneath_->connect(endpoint);
    }
    result::Result<network::StreamId> openStream(network::ConnectionId connection, bool unidirectional) override {
        return beneath_->openStream(connection, unidirectional);
    }
    result::Status
    send(network::ConnectionId connection, network::StreamId stream, std::span<const std::byte> bytes) override {
        return beneath_->send(connection, stream, bytes);
    }
    std::size_t pendingBytes(network::ConnectionId connection, network::StreamId stream) const noexcept override {
        return beneath_->pendingBytes(connection, stream);
    }
    result::Status sendDatagram(network::ConnectionId connection, std::span<const std::byte> bytes) override {
        return beneath_->sendDatagram(connection, bytes);
    }
    void close(network::ConnectionId connection) noexcept override {
        beneath_->close(connection);
    }
    std::size_t poll(std::vector<network::Event>& into, std::size_t maximum) override {
        return beneath_->poll(into, maximum);
    }
    network::ProviderStatistics statistics() const noexcept override {
        return beneath_->statistics();
    }

private:
    std::unique_ptr<network::Provider> beneath_;
};

/// A transport that digests what is sent through it.
class Digested final : public Through {
public:
    Digested(std::unique_ptr<network::Provider> beneath, std::uint64_t& digest) noexcept
        : Through(std::move(beneath)), digest_(&digest) {
    }

    result::Status
    send(network::ConnectionId connection, network::StreamId stream, std::span<const std::byte> bytes) override {
        take(bytes);
        return Through::send(connection, stream, bytes);
    }
    result::Status sendDatagram(network::ConnectionId connection, std::span<const std::byte> bytes) override {
        take(bytes);
        return Through::sendDatagram(connection, bytes);
    }

private:
    /// FNV-1a over the length and the bytes.
    void take(std::span<const std::byte> bytes) noexcept {
        *digest_ = (*digest_ ^ bytes.size()) * 1099511628211U;
        for (const std::byte kEach : bytes) {
            *digest_ = (*digest_ ^ static_cast<std::uint64_t>(kEach)) * 1099511628211U;
        }
    }

    std::uint64_t* digest_;
};

/// What differs between scenarios besides the network.
struct Options {
    std::uint32_t statePeriod = 1;
    std::size_t stateBytesPerPublish = 1092;
    std::size_t joinBytesPerTick = 0;
    /// How long either side waits for the other to be let in.
    MonotonicDuration admissionTimeout = kSessions.admissionTimeout;
    std::size_t mappingBytesPerPublish = world_replication::kMappingBytesPerPublish;
    std::size_t mappingsPerPublish = world_replication::kMappingsPerPublish;
    std::size_t maximumMapped = world_replication::kMappedByDefault;
    /// Where everything the server sends is digested; it outlives the scenario.
    std::uint64_t* digest = nullptr;
    /// Puts a transport of the case's own between the server and the network.
    std::function<std::unique_ptr<network::Provider>(std::unique_ptr<network::Provider>)> between;
    bool predicting = false;
    /// The player has a Haste too, which a predicting client predicts by.
    bool hasty = false;
    std::optional<world_replication::InterestSettings> interest;
    /// Districts streamed as units, outliving the scenario.
    const world_replication::StreamedUnits* units = nullptr;
    /// How far entities reach from their positions, outliving the scenario.
    const world_replication::InterestReach* reach = nullptr;
    /// What aims at another hangs on it, `range` along x from it.
    bool hanging = false;
    bool interpolating = false;
    /// Positions shown between their last two ticks where interpolation
    /// does not show them.
    bool blending = false;
    /// What the two above are for.
    std::vector<schema::ComponentTypeId> shownBetween = {Position::kComponentTypeId};
    /// The count of jumps replicates too.
    bool jumping = false;
    /// The World's ticks a second, as the server tells a client.
    std::uint64_t tickRate = 60;
    /// How much time one step is.
    MonotonicDuration stepLength = MonotonicDuration::fromMilliseconds(16);
    /// The game's commands' sizes; the command lane is declared with any.
    std::vector<world_replication::ValueForm> commandForms;
    /// Components sent to their holder's connection alone.
    std::vector<schema::ComponentTypeId> own;
    /// The server's own player's ticket, and what the client offers.
    std::vector<std::byte> ownTicket;
    std::vector<std::byte> offered;
    /// The largest datagram the client asks for.
    std::uint64_t datagram = 1100;
    /// The player's input is an Aim, naming an entity, not a Steer.
    bool aiming = false;
    /// Where the client's game messages go; the game's lane is declared,
    /// for messages of four bytes, with one.
    world_replication::MessageSink* messages = nullptr;
    /// How the game's messages and commands travel, by kind; guaranteed
    /// past the end.
    std::vector<world_replication::Delivery> messageDeliveries;
    std::vector<world_replication::Delivery> commandDeliveries;
};

inline network::SessionProfile sessionsFor(const Options& options) {
    network::SessionProfile profile = kSessions;
    profile.admissionTimeout = options.admissionTimeout;
    return profile;
}

inline std::vector<network::EventLaneDeclaration> lanesFor(const Options& options) {
    std::vector<network::EventLaneDeclaration> lanes = {world_replication::engineLane()};
    if (!options.commandForms.empty()) {
        lanes.push_back(world_replication::gameCommandLane(
            std::ranges::max_element(options.commandForms, {}, &world_replication::ValueForm::size)->size));
    }
    if (options.messages != nullptr) {
        lanes.push_back(world_replication::gameMessageLane(4));
    }
    return lanes;
}

inline world_replication::ReplicationTable tableFor(const Options& options) {
    world_replication::ReplicationTable table{.components = {positionCodec(), steerCodec(), aimCodec()}};
    if (options.hasty) {
        table.components.push_back(hasteCodec());
    }
    if (options.jumping) {
        table.components.push_back(jumpsCodec());
    }
    return table;
}

inline std::vector<world_replication::Fastening> fasteningsFor(const Options& options) {
    if (!options.hanging) {
        return {};
    }
    return {{.attachment = Aim::kComponentTypeId,
             .pose = Position::kComponentTypeId,
             .carrierOf =
                 [](const std::byte* attachment) noexcept {
                     Aim aim;
                     std::memcpy(&aim, attachment, sizeof aim);
                     return aim.target;
                 },
             .place =
                 [](const std::byte* carrier, const std::byte* attachment, std::byte* pose) noexcept {
                     Aim aim;
                     Position at;
                     std::memcpy(&aim, attachment, sizeof aim);
                     std::memcpy(&at, carrier, sizeof at);
                     at.x += aim.range;
                     std::memcpy(pose, &at, sizeof at);
                 }}};
}

/// What a player that steers is made of, all of it predicted.
inline std::vector<schema::ComponentTypeId> playerOf(const Options& options) {
    std::vector<schema::ComponentTypeId> made = {Position::kComponentTypeId, Steer::kComponentTypeId};
    if (options.hasty) {
        made.push_back(Haste::kComponentTypeId);
    }
    return made;
}

/// Everything on both sides of one connection.
struct Scenario {
    ManualClock clock;
    network_loopback::LoopbackNetwork network;
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();

    world::World serverWorld{schema};
    std::unique_ptr<network::Provider> serverTransport = *network.provider(kTransport);
    std::unique_ptr<network::Sessions> serverSessions;
    std::unique_ptr<world_replication::ReplicationServer> server;
    std::unique_ptr<Move> move;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;
    /// The server's committed player position after each tick.
    std::map<std::uint64_t, Position> history;

    world::World clientWorld{schema};
    std::unique_ptr<network::Provider> clientTransport = *network.provider(kTransport);
    std::unique_ptr<network::Sessions> clientSessions;
    std::unique_ptr<world_replication::ReplicationClient> client;

    MovePredictor predictor;
    MonotonicDuration stepLength;

    explicit Scenario(network::LinkConditions conditions, Options options = {})
        : network(clock, conditions), stepLength(options.stepLength) {
        if (options.digest != nullptr) {
            serverTransport = std::make_unique<Digested>(std::move(serverTransport), *options.digest);
        }
        if (options.between) {
            serverTransport = options.between(std::move(serverTransport));
        }
        serverSessions = *network::Sessions::server(*serverTransport,
                                                    clock,
                                                    {.profile = sessionsFor(options),
                                                     .expected = compatibility(),
                                                     .tickRateTicks = options.tickRate,
                                                     .lanes = lanesFor(options),
                                                     .seed = 1});
        RAWFRAME_EXPECT(serverSessions->listen({"server"}).has_value());
        server = *world_replication::ReplicationServer::create(
            *serverSessions,
            {.table = tableFor(options),
             .interpolated = options.shownBetween,
             .playerComponents =
                 options.aiming
                     ? std::vector{Position::kComponentTypeId, Steer::kComponentTypeId, Aim::kComponentTypeId}
                     : playerOf(options),
             .input = options.aiming ? aimCodec() : steerCodec(),
             .interest = std::move(options.interest),
             .units = options.units,
             .reach = options.reach,
             .maximumMapped = options.maximumMapped,
             .statePeriod = options.statePeriod,
             .stateBytesPerPublish = options.stateBytesPerPublish,
             .joinBytesPerTick = options.joinBytesPerTick,
             .place =
                 world_replication::PlaceSettings{.position = Position::kComponentTypeId,
                                                  .axes = {{.offset = 0, .kind = world_replication::WireKind::F32},
                                                           {.offset = 4, .kind = world_replication::WireKind::F32}}},
             .fastenings = fasteningsFor(options),
             .ownTicket = options.ownTicket,
             .ownStateBytesPerPublish = std::size_t{1} << 20U,
             .mappingBytesPerPublish = options.mappingBytesPerPublish,
             .mappingsPerPublish = options.mappingsPerPublish,
             .predicted = options.predicting ? playerOf(options) : std::vector<schema::ComponentTypeId>{},
             .commandForms = options.commandForms,
             .commandDeliveries = options.commandDeliveries,
             .messageDeliveries = options.messageDeliveries,
             .own = std::move(options.own)});
        std::vector<world::SystemDeclaration> declarations;
        RAWFRAME_EXPECT(server->declareSystems(*schema, declarations).has_value());
        move = std::make_unique<Move>(*schema);
        declarations.push_back(world::SystemDeclaration{.identity = "scenario.move", .system = move.get()});
        schedule.emplace(*world::Schedule::compile(declarations, *schema));

        clientSessions = *network::Sessions::client(
            *clientTransport, clock, {.profile = sessionsFor(options), .lanes = lanesFor(options), .seed = 2});
        client = *world_replication::ReplicationClient::create(
            *clientSessions,
            clientWorld,
            {.table = tableFor(options),
             .input = options.aiming ? aimCodec() : steerCodec(),
             .prediction = options.predicting ? std::optional{world_replication::PredictionSettings{
                                                    .predictor = &predictor, .predicted = playerOf(options)}}
                                              : std::nullopt,
             .interpolation = options.interpolating ? std::optional{world_replication::InterpolationSettings{
                                                          .interpolated = options.shownBetween, .clock = &clock}}
                                                    : std::nullopt,
             .tickBlend = options.blending ? std::optional{world_replication::TickBlendSettings{
                                                 .blended = options.shownBetween, .clock = &clock}}
                                           : std::nullopt,
             .messages = options.messages,
             .messageDeliveries = options.messageDeliveries,
             .commandDeliveries = options.commandDeliveries,
             .fastenings = fasteningsFor(options)});
        RAWFRAME_EXPECT(client
                            ->connect({"server"},
                                      network::Hello{.compatibility = compatibility(),
                                                     .ticket = options.offered,
                                                     .maximumDatagram = options.datagram,
                                                     .maximumFrame = 4096})
                            .has_value());
    }

    /// One step: the server pumps and ticks, the client pumps and steers,
    /// or aims.
    template <typename Command> void step(Command command) {
        clock.advance(stepLength);
        server->pump(serverWorld, tick);
        const std::uint64_t kRan = tick.value;
        RAWFRAME_EXPECT(schedule->runTick(serverWorld, tick, *world::TickRate::of(60)).has_value());
        if (const auto* player = firstPlayerPosition()) {
            history[kRan] = *player;
        }
        client->pump();
        if (client->admitted()) {
            RAWFRAME_EXPECT(client->submitInput(std::as_bytes(std::span{&command, 1})).has_value());
        }
    }

    /// Time passes between server ticks, and the client shows what it has.
    void betweenTicks(MonotonicDuration elapsed) {
        clock.advance(elapsed);
        client->pump();
    }

    const Position* firstPlayerPosition() {
        const world::EntityHandle kPlayer = server->player(network::ConnectionId{1});
        return kPlayer.isNull() ? nullptr : serverWorld.get(kPlayer, *schema->key<Position>());
    }

    /// Where the client mirrors something other than its own player.
    std::vector<float> othersAt() {
        std::vector<float> found;
        auto query = world::Query<world::Read<Position>>::resolve(*schema);
        query->forEach(clientWorld, [&](world::EntityHandle entity, const Position& position) {
            if (entity != client->owned()) {
                found.push_back(position.x);
            }
        });
        std::sort(found.begin(), found.end());
        return found;
    }

    std::size_t mirrored() {
        std::size_t count = 0;
        auto query = world::Query<world::Read<Position>>::resolve(*schema);
        query->forEach(clientWorld, [&count](world::EntityHandle, const Position&) {
            ++count;
        });
        return count;
    }
};

} // namespace rawframe::scenario
