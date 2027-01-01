// A join over QUIC in view of the most entities a connection may hold, and
// the removal of all of them at once after: the server declares them
// within the count a publish declares and retires them as one run, so
// neither its transport's sending bound nor the client's 256 KiB unread ever
// fills, and the client mirrors every one, then none. The transport and
// session bounds are replication's own (profiles.h).

#include "rawframe/network_quic/certificate.h"
#include "rawframe/network_quic/quic.h"
#include "rawframe/world_replication/messages.h"
#include "rawframe/world_replication/profiles.h"
#include "replication_scenario.h"

#include <chrono>
#include <cstdio>
#include <optional>
#include <thread>

using namespace rawframe;
using namespace rawframe::scenario;

namespace {

/// A port this scenario listens on: tried in turn until one listens, as a
/// port another program holds is refused, and a provider says no port it
/// chose itself.
std::uint16_t listenOnAnyPort(network::Sessions& sessions) {
    for (std::uint16_t port = 41'000; port < 41'200; ++port) {
        if (sessions.listen({"127.0.0.1:" + std::to_string(port)}).has_value()) {
            return port;
        }
    }
    return 0;
}

/// What follows once the client has taken every mapping: nothing more, the end
/// of every entity but its player, or a server that stands while it sends
/// kStoodThrough commands of a kibibyte.
enum class Then : std::uint8_t {
    Nothing,
    Remove,
    Stand
};
constexpr std::size_t kStoodThrough = 600;

/// The time from admission until the client has taken every mapping, or from what
/// follows until that is done: the client has let all of them go, or the server
/// has taken every command in turn. None when that did not complete.
std::optional<std::chrono::milliseconds> joinInViewOfTheMost(Then then) {
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto serverNetwork = network_quic::QuicNetwork::create(network_quic::QuicSettings{.certificate = kIdentity});
    auto clientNetwork =
        network_quic::QuicNetwork::create(network_quic::QuicSettings{.pin = *network_quic::fingerprintOf(kIdentity)});
    RAWFRAME_EXPECT(serverNetwork.has_value() && clientNetwork.has_value());
    if (!serverNetwork.has_value() || !clientNetwork.has_value()) {
        return std::nullopt;
    }
    network::ProviderProfile bounds = world_replication::providerProfile(2);
    bounds.receivingWaits = true;
    auto serverTransport = *(*serverNetwork)->provider(bounds);
    auto clientTransport = *(*clientNetwork)->provider(world_replication::providerProfile(1));
    const execution::SteadyClock kClock;
    const std::vector<network::EventLaneDeclaration> kLanes = {world_replication::engineLane(),
                                                               world_replication::gameCommandLane(1024)};
    const std::vector<world_replication::ValueForm> kCommands = {{.size = 1024}};

    const auto kSchema = registry();
    world::World serverWorld{kSchema};
    world::World clientWorld{kSchema};
    auto serverSessions = *network::Sessions::server(
        *serverTransport,
        kClock,
        {.profile = world_replication::sessionProfile(2), .expected = compatibility(), .lanes = kLanes});
    const std::uint16_t kPort = listenOnAnyPort(*serverSessions);
    RAWFRAME_EXPECT(kPort != 0);
    auto server = *world_replication::ReplicationServer::create(
        *serverSessions,
        {.table = {.components = {positionCodec(), steerCodec(), aimCodec()}},
         .playerComponents = {Position::kComponentTypeId, Steer::kComponentTypeId},
         .input = steerCodec(),
         .maximumMapped = world_replication::kMostMapped,
         .commandForms = kCommands});
    std::vector<world::SystemDeclaration> declarations;
    RAWFRAME_EXPECT(server->declareSystems(*kSchema, declarations).has_value());
    auto schedule = *world::Schedule::compile(declarations, *kSchema);
    // Everything in view: the player is the last of kMostMapped.
    const auto kPosition = *kSchema->key<Position>();
    std::vector<world::EntityHandle> props;
    for (std::size_t index = 0; index + 1 < world_replication::kMostMapped; ++index) {
        props.push_back(*serverWorld.create());
        static_cast<void>(serverWorld.insert(props.back(), kPosition, Position{static_cast<float>(index), 0}));
    }

    auto clientSessions = *network::Sessions::client(
        *clientTransport, kClock, {.profile = world_replication::sessionProfile(1), .lanes = kLanes});
    auto client = *world_replication::ReplicationClient::create(
        *clientSessions,
        clientWorld,
        {.table = {.components = {positionCodec(), steerCodec(), aimCodec()}},
         .input = steerCodec(),
         .maximumMapped = world_replication::kMostMapped});
    RAWFRAME_EXPECT(
        client
            ->connect({"127.0.0.1:" + std::to_string(kPort)},
                      network::Hello{.compatibility = compatibility(), .maximumDatagram = 1100, .maximumFrame = 4096})
            .has_value());

    // Each declaration the client takes is an entity it mirrors, before any
    // state for it arrives (which the state budget paces apart).
    const auto kMirrored = [&clientWorld] {
        return clientWorld.entityCount();
    };
    // Ticks at 60 a second, as long as the machine lets them; the client
    // pumps between them as a client's frames do.
    world::TickIndex tick;
    std::optional<std::chrono::steady_clock::time_point> admitted;
    std::optional<std::chrono::steady_clock::time_point> followed;
    std::vector<world_replication::ReceivedCommand> taken;
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
    while (std::chrono::steady_clock::now() < kDeadline && !client->ended()) {
        const auto kTickStart = std::chrono::steady_clock::now();
        server->pump(serverWorld, tick);
        RAWFRAME_EXPECT(schedule.runTick(serverWorld, tick, *world::TickRate::of(60)).has_value());
        client->pump();
        if (client->admitted()) {
            if (!admitted.has_value()) {
                admitted = std::chrono::steady_clock::now();
            }
            const Steer kStill{};
            static_cast<void>(client->submitInput(std::as_bytes(std::span{&kStill, 1})));
            server->takeCommands(taken);
            if (!followed.has_value() && kMirrored() == world_replication::kMostMapped) {
                if (then == Then::Nothing) {
                    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                                 *admitted);
                }
                followed = std::chrono::steady_clock::now();
                for (const world::EntityHandle kProp : props) {
                    if (then == Then::Remove) {
                        static_cast<void>(serverWorld.destroy(kProp));
                    }
                }
                for (std::size_t sent = 0; then == Then::Stand && sent < kStoodThrough && !client->ended(); ++sent) {
                    std::vector<std::byte> value(1024, static_cast<std::byte>(sent));
                    RAWFRAME_EXPECT(client->sendCommand({.kind = 0, .value = std::move(value)}).has_value());
                    client->pump();
                    if (sent % 8 == 7) {
                        std::this_thread::sleep_for(std::chrono::milliseconds{1});
                    }
                }
            } else if (followed.has_value() &&
                       (then == Then::Remove ? kMirrored() == 1 : taken.size() == kStoodThrough)) {
                for (std::size_t index = 0; index < taken.size(); ++index) {
                    RAWFRAME_EXPECT(taken[index].value[0] == static_cast<std::byte>(index));
                }
                return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                             *followed);
            }
        }
        std::this_thread::sleep_until(kTickStart + std::chrono::microseconds{16'667});
    }
    std::fprintf(stderr,
                 "%s: ended %d, %zu commands taken, mirrored %zu of %zu\n",
                 followed.has_value() ? "after" : "join",
                 client->ended() ? 1 : 0,
                 taken.size(),
                 kMirrored(),
                 world_replication::kMostMapped);
    return std::nullopt;
}

} // namespace

RAWFRAME_TEST(AJoinInViewOfTheMostEntitiesKeepsItsConnection) {
    const auto kTook = joinInViewOfTheMost(Then::Nothing);
    RAWFRAME_EXPECT(kTook.has_value());
    if (kTook.has_value()) {
        std::fprintf(
            stderr, "join: every mapping taken %lld ms after admission\n", static_cast<long long>(kTook->count()));
    }
}

RAWFRAME_TEST(AMassRemovalAfterTheFullestJoinKeepsItsConnection) {
    const auto kTook = joinInViewOfTheMost(Then::Remove);
    RAWFRAME_EXPECT(kTook.has_value());
    if (kTook.has_value()) {
        std::fprintf(stderr,
                     "removal: every mapping let go %lld ms after the removal\n",
                     static_cast<long long>(kTook->count()));
    }
}

RAWFRAME_TEST(AServerThatStandsKeepsItsPlayerAndEveryCommand) {
    // More than twice what its transport holds unread comes while it reads
    // nothing, as it loads, and then more than may wait for their turn: the rest
    // waits with the client, and each is taken.
    RAWFRAME_EXPECT(joinInViewOfTheMost(Then::Stand).has_value());
}
