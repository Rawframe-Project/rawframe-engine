// Sessions over loopback: admission end to end, every rejection reason a
// client can meet, timeouts, protocol violations closing the peer, and
// datagrams kept to their lanes, and strikes against malformed ones; event
// lanes carrying records in order, and every lane stream a peer may not
// open closing it.

#include "rawframe/network/errors.h"
#include "rawframe/network/session.h"
#include "rawframe/network/wire.h"
#include "rawframe/network_loopback/loopback.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

using namespace rawframe;
using execution::ManualClock;
using execution::MonotonicDuration;
using network::ConnectionId;
using network::SessionEvent;
using network::SessionEventKind;
using network_loopback::LoopbackNetwork;

namespace {

constexpr network::ProviderProfile kTransport{.maximumConnections = 8,
                                              .maximumStreamsPerConnection = 4,
                                              .maximumStreamSend = 1024,
                                              .maximumDatagram = 1200,
                                              .maximumQueuedEvents = 256,
                                              .maximumQueuedBytes = 1 << 16};

constexpr network::SessionProfile kSessions{.maximumSessions = 4,
                                            .maximumPreAdmissionBytes = 2048,
                                            .maximumControlBuffer = 1 << 16,
                                            .maximumFramePayload = 4096,
                                            .maximumDatagramPayload = 1024,
                                            .admissionTimeout = MonotonicDuration{1'000'000'000}};

network::Compatibility compatibility() {
    network::Compatibility made{.protocol = network::protocolFingerprint()};
    made.game.bytes.fill(std::byte{1});
    made.schema.bytes.fill(std::byte{2});
    return made;
}

network::Hello hello() {
    return network::Hello{.compatibility = compatibility(),
                          .requestedSession = {std::byte{'a'}},
                          .ticket = {std::byte{'o'}, std::byte{'k'}},
                          .maximumDatagram = 1200,
                          .maximumFrame = 65536};
}

std::optional<network::Reject> ticketCheck(const network::Hello& offered, std::uint64_t, void*) noexcept {
    if (offered.ticket.size() == 2 && offered.ticket[0] == std::byte{'o'}) {
        return std::nullopt;
    }
    return network::Reject{.reason = network::RejectReason::TicketInvalid, .message = "no valid ticket"};
}

/// What a world's network is like besides its lanes.
struct Setup {
    MonotonicDuration latency = MonotonicDuration::fromMilliseconds(10);
    network::ProviderProfile transport = kTransport;
    network::SessionProfile sessions = kSessions;
};

struct World {
    ManualClock clock;
    LoopbackNetwork network;
    std::unique_ptr<network::Provider> serverTransport;
    std::unique_ptr<network::Provider> clientTransport;
    std::unique_ptr<network::Sessions> server;
    std::unique_ptr<network::Sessions> client;
    std::vector<SessionEvent> serverEvents;
    std::vector<SessionEvent> clientEvents;

    explicit World(std::size_t maximumAdmitted = 0,
                   std::vector<network::EventLaneDeclaration> lanes = {},
                   const Setup& setup = {})
        : network(clock, {.latency = setup.latency}), serverTransport(*network.provider(setup.transport)),
          clientTransport(*network.provider(setup.transport)) {
        server = *network::Sessions::server(*serverTransport,
                                            clock,
                                            network::ServerSettings{.profile = setup.sessions,
                                                                    .expected = compatibility(),
                                                                    .admit = &ticketCheck,
                                                                    .maximumAdmitted = maximumAdmitted,
                                                                    .tickRateTicks = 30,
                                                                    .lanes = lanes,
                                                                    .seed = 11});
        client = *network::Sessions::client(
            *clientTransport, clock, {.profile = setup.sessions, .lanes = lanes, .seed = 12});
        RAWFRAME_EXPECT(server->listen({"game"}).has_value());
    }

    /// Advances the clock in steps, pumping both sides.
    void run(int steps) {
        for (int step = 0; step < steps; ++step) {
            clock.advance(MonotonicDuration::fromMilliseconds(5));
            server->pump(serverEvents);
            client->pump(clientEvents);
        }
    }

    const SessionEvent* find(const std::vector<SessionEvent>& events, SessionEventKind kind) const {
        for (const SessionEvent& event : events) {
            if (event.kind == kind) {
                return &event;
            }
        }
        return nullptr;
    }
};

} // namespace

RAWFRAME_TEST(AClientIsAdmitted) {
    World world;
    world.server->setTickOrigin(500);
    const auto kConnection = world.client->connect({"game"}, hello());
    RAWFRAME_EXPECT(kConnection.has_value());
    world.run(20);
    const SessionEvent* admitted = world.find(world.clientEvents, SessionEventKind::Admitted);
    const SessionEvent* granted = world.find(world.serverEvents, SessionEventKind::Admitted);
    RAWFRAME_EXPECT(admitted != nullptr && granted != nullptr);
    if (admitted == nullptr || granted == nullptr) {
        return;
    }
    RAWFRAME_EXPECT(admitted->connection == *kConnection);
    RAWFRAME_EXPECT(admitted->accept.tickRateTicks == 30 && admitted->accept.tickOrigin == 500);
    RAWFRAME_EXPECT(admitted->accept.replicationEpoch != 0 && admitted->accept.inputEpoch != 0);
    RAWFRAME_EXPECT(admitted->accept.replicationEpoch == granted->accept.replicationEpoch);
    RAWFRAME_EXPECT(admitted->accept.maximumDatagram == 1024 && admitted->accept.maximumFrame == 4096);
    RAWFRAME_EXPECT(granted->requestedSession == std::vector<std::byte>{std::byte{'a'}});

    // Admitted, both lanes carry: frames both ways, datagrams by direction.
    const std::vector<std::byte> kPayload = {std::byte{1}, std::byte{2}};
    RAWFRAME_EXPECT(world.client->sendFrame(*kConnection, network::ControlFrame::MappingAck, kPayload).has_value());
    RAWFRAME_EXPECT(world.client
                        ->sendDatagram(*kConnection,
                                       {.lane = network::DatagramLane::Input,
                                        .laneEpoch = admitted->accept.inputEpoch,
                                        .sequence = 1,
                                        .payloadType = 3,
                                        .payload = kPayload})
                        .has_value());
    RAWFRAME_EXPECT(
        !world.client->sendDatagram(*kConnection, {.lane = network::DatagramLane::State, .payload = kPayload})
             .has_value());
    RAWFRAME_EXPECT(world.server
                        ->sendDatagram(granted->connection,
                                       {.lane = network::DatagramLane::State,
                                        .laneEpoch = granted->accept.replicationEpoch,
                                        .sequence = 1,
                                        .payloadType = 4,
                                        .payload = kPayload})
                        .has_value());
    world.serverEvents.clear();
    world.clientEvents.clear();
    world.run(5);
    const SessionEvent* frame = world.find(world.serverEvents, SessionEventKind::Frame);
    RAWFRAME_EXPECT(frame != nullptr &&
                    frame->frameType == static_cast<std::uint64_t>(network::ControlFrame::MappingAck) &&
                    frame->payload == kPayload);
    const SessionEvent* input = world.find(world.serverEvents, SessionEventKind::Datagram);
    RAWFRAME_EXPECT(input != nullptr && input->lane == network::DatagramLane::Input && input->payloadType == 3);
    const SessionEvent* state = world.find(world.clientEvents, SessionEventKind::Datagram);
    RAWFRAME_EXPECT(state != nullptr && state->lane == network::DatagramLane::State && state->sequence == 1);

    // Closing reaches the other side.
    world.client->close(*kConnection);
    world.run(5);
    const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
    RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::Closed);
}

RAWFRAME_TEST(IncompatibleClientsAreRejectedWithTheReason) {
    const auto kReasonFor = [](auto change) {
        World world;
        network::Hello offered = hello();
        change(offered);
        RAWFRAME_EXPECT(world.client->connect({"game"}, offered).has_value());
        world.run(20);
        const SessionEvent* rejected = world.find(world.clientEvents, SessionEventKind::Rejected);
        const SessionEvent* ended = world.find(world.clientEvents, SessionEventKind::Ended);
        RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::Rejected);
        RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Admitted) == nullptr);
        return rejected != nullptr ? rejected->reject.reason : network::RejectReason::Malformed;
    };
    RAWFRAME_EXPECT(kReasonFor([](network::Hello& h) {
                        h.compatibility.schema.bytes[0] = std::byte{9};
                    }) == network::RejectReason::SchemaMismatch);
    RAWFRAME_EXPECT(kReasonFor([](network::Hello& h) {
                        h.compatibility.game.bytes[5] = std::byte{9};
                    }) == network::RejectReason::GameMismatch);
    RAWFRAME_EXPECT(kReasonFor([](network::Hello& h) {
                        h.generation = 2;
                    }) == network::RejectReason::ProtocolMismatch);
    RAWFRAME_EXPECT(kReasonFor([](network::Hello& h) {
                        h.requiredFeatures = 1;
                    }) == network::RejectReason::FeatureMissing);
    RAWFRAME_EXPECT(kReasonFor([](network::Hello& h) {
                        h.ticket.clear();
                    }) == network::RejectReason::TicketInvalid);
}

RAWFRAME_TEST(AFullServerSaysSoAndMakesRoomWhenAPlayerLeaves) {
    World world{1};
    const auto kFirst = world.client->connect({"game"}, hello());
    world.run(20);
    const auto kSecond = world.client->connect({"game"}, hello());
    world.run(20);
    RAWFRAME_EXPECT(kFirst.has_value() && kSecond.has_value());
    if (!kFirst.has_value() || !kSecond.has_value()) {
        return;
    }
    const auto kVerdict = [&world](network::ConnectionId connection, SessionEventKind kind) {
        for (const SessionEvent& event : world.clientEvents) {
            if (event.connection == connection && event.kind == kind) {
                return &event;
            }
        }
        return static_cast<const SessionEvent*>(nullptr);
    };
    RAWFRAME_EXPECT(kVerdict(*kFirst, SessionEventKind::Admitted) != nullptr);
    const SessionEvent* full = kVerdict(*kSecond, SessionEventKind::Rejected);
    RAWFRAME_EXPECT(full != nullptr && full->reject.reason == network::RejectReason::Capacity);

    // The first leaves; the next is admitted.
    world.client->close(*kFirst);
    world.run(5);
    const auto kThird = world.client->connect({"game"}, hello());
    world.run(20);
    RAWFRAME_EXPECT(kThird.has_value() && kVerdict(*kThird, SessionEventKind::Admitted) != nullptr);
}

RAWFRAME_TEST(ASilentPeerTimesOut) {
    World world;
    // A raw transport connects but never says hello.
    auto silent = *world.network.provider(kTransport);
    RAWFRAME_EXPECT(silent->connect({"game"}).has_value());
    world.run(10);
    RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Ended) == nullptr);
    world.clock.advance(MonotonicDuration::fromSeconds(1));
    world.run(1);
    const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
    RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::TimedOut);
}

RAWFRAME_TEST(ProtocolViolationsCloseThePeer) {
    const auto kSendRaw = [](std::vector<std::byte> bytes, bool unidirectional) {
        World world;
        auto raw = *world.network.provider(kTransport);
        const ConnectionId kConnection = *raw->connect({"game"});
        world.run(5);
        std::vector<network::Event> ignored;
        raw->poll(ignored, 100);
        const auto kStream = *raw->openStream(kConnection, unidirectional);
        for (std::size_t at = 0; at < bytes.size(); at += 1000) {
            const std::size_t kPart = std::min<std::size_t>(1000, bytes.size() - at);
            RAWFRAME_EXPECT(raw->send(kConnection, kStream, std::span{bytes}.subspan(at, kPart)).has_value());
        }
        world.run(5);
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        return ended != nullptr && ended->reason == network::EndReason::ProtocolViolation;
    };
    // An event-lane preface where the control stream must be.
    RAWFRAME_EXPECT(kSendRaw({std::byte{1}, std::byte{1}, std::byte{0}, std::byte{0}}, false));
    // A control preface, then an accept frame from the client.
    RAWFRAME_EXPECT(kSendRaw({std::byte{0}, std::byte{1}, std::byte{2}, std::byte{0}}, false));
    // A one-way stream as the first stream.
    RAWFRAME_EXPECT(kSendRaw({std::byte{0}, std::byte{1}}, true));
    // A hello longer than any frame this side takes.
    RAWFRAME_EXPECT(kSendRaw({std::byte{0}, std::byte{1}, std::byte{0}, std::byte{0x7f}, std::byte{0xff}}, false));
    // A hello within the pre-admission bound (2,000 bytes of 2,048) is
    // waited for; one past it (4,000), though within the frame bound, is
    // refused as soon as its length is read.
    std::vector<std::byte> partial = {std::byte{0}, std::byte{1}, std::byte{0}, std::byte{0x47}, std::byte{0xd0}};
    partial.resize(1000, std::byte{0});
    RAWFRAME_EXPECT(!kSendRaw(partial, false));
    RAWFRAME_EXPECT(kSendRaw({std::byte{0}, std::byte{1}, std::byte{0}, std::byte{0x4f}, std::byte{0xa0}}, false));
}

RAWFRAME_TEST(DatagramsBeforeAdmissionAreDropped) {
    World world;
    auto raw = *world.network.provider(kTransport);
    const ConnectionId kConnection = *raw->connect({"game"});
    world.run(5);
    const std::vector<std::byte> kInput = {std::byte{0}, std::byte{1}, std::byte{1}, std::byte{0}, std::byte{0}};
    RAWFRAME_EXPECT(raw->sendDatagram(kConnection, kInput).has_value());
    world.run(5);
    RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Datagram) == nullptr);
    RAWFRAME_EXPECT(world.server->droppedDatagrams() == 1);
}

RAWFRAME_TEST(StrikesWithinTenSecondsCloseThePeer) {
    // The malformed and security strikes: seven unreadable
    // datagrams are dropped, and the eighth within ten seconds ends the
    // connection; strikes further apart than that never add up.
    const auto kAdmitted = [](World& world) {
        const auto kConnection = world.client->connect({"game"}, hello());
        world.run(20);
        const SessionEvent* granted = world.find(world.serverEvents, SessionEventKind::Admitted);
        RAWFRAME_EXPECT(kConnection.has_value() && granted != nullptr);
        return std::pair{kConnection.value_or(ConnectionId{}),
                         granted != nullptr ? granted->connection : ConnectionId{}};
    };
    const std::vector<std::byte> kGarbage = {std::byte{0xff}, std::byte{0xff}, std::byte{0xff}};
    const auto kEnded = [](World& world) {
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        return ended != nullptr && ended->reason == network::EndReason::ProtocolViolation;
    };
    {
        World world;
        const auto [kClient, kServer] = kAdmitted(world);
        for (std::size_t strike = 1; strike < network::kMaximumStrikes; ++strike) {
            RAWFRAME_EXPECT(world.clientTransport->sendDatagram(kClient, kGarbage).has_value());
            world.run(5);
        }
        RAWFRAME_EXPECT(!kEnded(world) && world.server->struckOut() == 0);
        RAWFRAME_EXPECT(world.clientTransport->sendDatagram(kClient, kGarbage).has_value());
        world.run(5);
        RAWFRAME_EXPECT(kEnded(world) && world.server->struckOut() == 1);
        static_cast<void>(kServer);
    }
    {
        World world;
        const auto [kClient, kServer] = kAdmitted(world);
        for (std::size_t strike = 0; strike < 3 * network::kMaximumStrikes; ++strike) {
            RAWFRAME_EXPECT(world.clientTransport->sendDatagram(kClient, kGarbage).has_value());
            // Strikes a second and a half apart: any eight span more than
            // ten seconds.
            world.run(300);
        }
        RAWFRAME_EXPECT(!kEnded(world) && world.server->struckOut() == 0);
        static_cast<void>(kServer);
    }
    {
        // The owner's strikes count the same, and the one that strikes out
        // closes without an `Ended`: the owner forgets the connection.
        World world;
        const auto [kClient, kServer] = kAdmitted(world);
        for (std::size_t strike = 1; strike < network::kMaximumStrikes; ++strike) {
            RAWFRAME_EXPECT(world.server->strike(kServer));
        }
        RAWFRAME_EXPECT(!world.server->strike(kServer) && world.server->struckOut() == 1);
        RAWFRAME_EXPECT(!world.server->strike(kServer));
        world.run(5);
        RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Ended) == nullptr);
        const SessionEvent* gone = world.find(world.clientEvents, SessionEventKind::Ended);
        RAWFRAME_EXPECT(gone != nullptr);
        static_cast<void>(kClient);
    }
}

namespace {

/// Two lanes the server sends on, one small, one past a stream send, and
/// one the client sends on, numbered nought.
const std::vector<network::EventLaneDeclaration> kLanes = {{.id = 1, .fromServer = true, .maximumRecord = 256},
                                                           {.id = 2, .fromServer = true, .maximumRecord = 4096},
                                                           {.id = 0, .fromServer = false, .maximumRecord = 64}};

std::vector<std::byte> bodyOf(std::string_view text) {
    std::vector<std::byte> body;
    for (const char kCharacter : text) {
        body.push_back(static_cast<std::byte>(kCharacter));
    }
    return body;
}

/// The client's and the server's names for one admitted connection, and
/// its epoch.
struct Admitted {
    ConnectionId client;
    ConnectionId server;
    std::uint64_t epoch = 0;
};

Admitted admit(World& world, int steps = 20) {
    const auto kConnection = world.client->connect({"game"}, hello());
    world.run(steps);
    const SessionEvent* granted = world.find(world.serverEvents, SessionEventKind::Admitted);
    RAWFRAME_EXPECT(kConnection.has_value() && granted != nullptr);
    return granted == nullptr ? Admitted{}
                              : Admitted{.client = kConnection.value_or(ConnectionId{}),
                                         .server = granted->connection,
                                         .epoch = granted->accept.connectionEpoch};
}

} // namespace

RAWFRAME_TEST(EventLanesCarryRecordsInOrder) {
    World world{0, kLanes};
    // Nothing is sent before admission.
    RAWFRAME_EXPECT(!world.server->sendEvent(ConnectionId{1}, 1, 1, bodyOf("early")).has_value());
    const Admitted kPeer = admit(world);
    for (const std::string_view kWord : {"one", "two", "three"}) {
        RAWFRAME_EXPECT(world.server->sendEvent(kPeer.server, 1, kWord.size(), bodyOf(kWord)).has_value());
    }
    std::vector<std::byte> large(4096);
    for (std::size_t index = 0; index < large.size(); ++index) {
        large[index] = static_cast<std::byte>(index * 7);
    }
    RAWFRAME_EXPECT(world.server->sendEvent(kPeer.server, 2, 9, large).has_value());
    RAWFRAME_EXPECT(world.client->sendEvent(kPeer.client, 0, 4, bodyOf("back")).has_value());
    // Each side sends only on its own lanes, within their bounds.
    RAWFRAME_EXPECT(!world.server->sendEvent(kPeer.server, 0, 0, {}).has_value());
    RAWFRAME_EXPECT(!world.client->sendEvent(kPeer.client, 1, 0, {}).has_value());
    RAWFRAME_EXPECT(!world.server->sendEvent(kPeer.server, 7, 0, {}).has_value());
    RAWFRAME_EXPECT(!world.server->sendEvent(kPeer.server, 1, 0, std::vector<std::byte>(257)).has_value());
    world.run(10);
    std::vector<std::pair<std::uint64_t, std::vector<std::byte>>> heard;
    for (const SessionEvent& event : world.clientEvents) {
        if (event.kind == SessionEventKind::Event) {
            heard.emplace_back(event.eventLane * 100 + event.payloadType, event.payload);
        }
    }
    const std::vector<std::pair<std::uint64_t, std::vector<std::byte>>> kExpected = {
        {103, bodyOf("one")}, {103, bodyOf("two")}, {105, bodyOf("three")}, {209, large}};
    // Lane 1 in its order; lane 2 is independent of it.
    std::vector<std::pair<std::uint64_t, std::vector<std::byte>>> firstLane;
    std::ranges::copy_if(heard, std::back_inserter(firstLane), [](const auto& each) {
        return each.first < 200;
    });
    RAWFRAME_EXPECT(heard.size() == 4 && std::ranges::is_permutation(heard, kExpected) &&
                    std::ranges::equal(firstLane, std::span{kExpected}.first(3)));
    const SessionEvent* back = world.find(world.serverEvents, SessionEventKind::Event);
    RAWFRAME_EXPECT(back != nullptr && back->eventLane == 0 && back->payloadType == 4 &&
                    back->payload == bodyOf("back"));
    RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Ended) == nullptr);
}

RAWFRAME_TEST(LaneStreamsAPeerMayNotOpenCloseIt) {
    // What a client's transport sends on a one-way stream of its own, once
    // admitted: a preface, then frames.
    const auto kViolates = [](auto write) {
        World world{0, kLanes};
        const Admitted kPeer = admit(world);
        std::vector<std::byte> bytes(512);
        network::Writer writer{bytes};
        write(writer, kPeer.epoch);
        const auto kStream = world.clientTransport->openStream(kPeer.client, true);
        RAWFRAME_EXPECT(kStream.has_value() &&
                        world.clientTransport->send(kPeer.client, *kStream, writer.written()).has_value());
        world.run(10);
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        return ended != nullptr && ended->reason == network::EndReason::ProtocolViolation;
    };
    const auto kPreface = [](std::uint64_t lane, std::uint64_t epoch) {
        return network::StreamPreface{
            .kind = network::StreamKind::EventLane, .eventLaneId = lane, .eventLaneEpoch = epoch};
    };
    const auto kRecord = [](network::Writer& writer, std::uint64_t type, std::size_t bytes) {
        std::vector<std::byte> payload(bytes + 1);
        payload[0] = std::byte{1};
        RAWFRAME_EXPECT(network::writeFrame(writer, type, payload).has_value());
    };
    // Its own lane, well formed: read, not a violation.
    RAWFRAME_EXPECT(!kViolates([&](network::Writer& writer, std::uint64_t epoch) {
        RAWFRAME_EXPECT(network::writePreface(writer, kPreface(0, epoch)).has_value());
        kRecord(writer, network::kEventRecordFrame, 64);
    }));
    // A lane no one declared; the server's own lane; another epoch.
    for (const auto& [kLane, kShift] : {std::pair{9U, 0U}, std::pair{1U, 0U}, std::pair{0U, 1U}}) {
        RAWFRAME_EXPECT(kViolates([&](network::Writer& writer, std::uint64_t epoch) {
            RAWFRAME_EXPECT(network::writePreface(writer, kPreface(kLane, epoch + kShift)).has_value());
        }));
    }
    // A control preface on a one-way stream.
    RAWFRAME_EXPECT(kViolates([&](network::Writer& writer, std::uint64_t) {
        RAWFRAME_EXPECT(network::writePreface(writer, {.kind = network::StreamKind::Control}).has_value());
    }));
    // A record past the lane's bound, and a critical frame lanes do not have.
    RAWFRAME_EXPECT(kViolates([&](network::Writer& writer, std::uint64_t epoch) {
        RAWFRAME_EXPECT(network::writePreface(writer, kPreface(0, epoch)).has_value());
        kRecord(writer, network::kEventRecordFrame, 65);
    }));
    RAWFRAME_EXPECT(kViolates([&](network::Writer& writer, std::uint64_t epoch) {
        RAWFRAME_EXPECT(network::writePreface(writer, kPreface(0, epoch)).has_value());
        kRecord(writer, 2, 4);
    }));
    // A second stream for one lane.
    {
        World world{0, kLanes};
        const Admitted kPeer = admit(world);
        for (int stream = 0; stream < 2; ++stream) {
            std::vector<std::byte> bytes(64);
            network::Writer writer{bytes};
            RAWFRAME_EXPECT(network::writePreface(writer, kPreface(0, kPeer.epoch)).has_value());
            const auto kStream = world.clientTransport->openStream(kPeer.client, true);
            RAWFRAME_EXPECT(kStream.has_value() &&
                            world.clientTransport->send(kPeer.client, *kStream, writer.written()).has_value());
        }
        world.run(10);
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::ProtocolViolation);
    }
    // Lanes are declared at most sixteen, each once, each with a bound.
    ManualClock clock;
    LoopbackNetwork network{clock, {}};
    auto transport = *network.provider(kTransport);
    const auto kRefused = [&](std::vector<network::EventLaneDeclaration> lanes) {
        return !network::Sessions::client(*transport, clock, {.profile = kSessions, .lanes = std::move(lanes)})
                    .has_value();
    };
    RAWFRAME_EXPECT(kRefused({{.id = 1, .maximumRecord = 8}, {.id = 1, .maximumRecord = 8}}));
    RAWFRAME_EXPECT(kRefused({{.id = 1, .maximumRecord = 0}}));
    RAWFRAME_EXPECT(kRefused({{.id = 1, .maximumRecord = network::kMaximumEventRecord + 1}}));
    std::vector<network::EventLaneDeclaration> many;
    for (std::uint64_t lane = 0; lane < 17; ++lane) {
        many.push_back({.id = lane, .maximumRecord = 8});
    }
    RAWFRAME_EXPECT(kRefused(many));
}

RAWFRAME_TEST(WholeRecordsArrivingTogetherAreRead) {
    // A transport hands over what has arrived on a stream at once, which
    // may be many whole records: only the part of a record held waiting
    // for the rest is bound by the lane, and on the control stream only
    // the part of a frame.
    World world{0, kLanes};
    const Admitted kPeer = admit(world);
    std::vector<std::byte> bytes(512);
    network::Writer writer{bytes};
    RAWFRAME_EXPECT(network::writePreface(writer,
                                          network::StreamPreface{.kind = network::StreamKind::EventLane,
                                                                 .eventLaneId = 0,
                                                                 .eventLaneEpoch = kPeer.epoch})
                        .has_value());
    for (int record = 0; record < 3; ++record) {
        std::vector<std::byte> payload(61, static_cast<std::byte>(record));
        payload[0] = std::byte{7};
        RAWFRAME_EXPECT(network::writeFrame(writer, network::kEventRecordFrame, payload).has_value());
    }
    const auto kStream = world.clientTransport->openStream(kPeer.client, true);
    RAWFRAME_EXPECT(kStream.has_value() &&
                    world.clientTransport->send(kPeer.client, *kStream, writer.written()).has_value());
    world.run(10);
    std::size_t heard = 0;
    for (const SessionEvent& event : world.serverEvents) {
        heard += event.kind == SessionEventKind::Event && event.eventLane == 0 && event.payloadType == 7 &&
                         event.payload.size() == 60
                     ? 1
                     : 0;
    }
    RAWFRAME_EXPECT(heard == 3);
    RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Ended) == nullptr);

    // A hello and an extension frame together pass the pre-admission bound,
    // and neither is held.
    Setup tight;
    tight.sessions.maximumPreAdmissionBytes = 512;
    World admitting{0, {}, tight};
    auto raw = *admitting.network.provider(kTransport);
    const ConnectionId kConnection = *raw->connect({"game"});
    admitting.run(5);
    std::vector<network::Event> ignored;
    raw->poll(ignored, 100);
    std::vector<std::byte> helloBytes(512);
    network::Writer helloWriter{helloBytes};
    RAWFRAME_EXPECT(network::encodeHello(helloWriter, hello()).has_value());
    std::vector<std::byte> control(1024);
    network::Writer controlWriter{control};
    RAWFRAME_EXPECT(network::writePreface(controlWriter, {.kind = network::StreamKind::Control}).has_value());
    RAWFRAME_EXPECT(network::writeFrame(controlWriter,
                                        static_cast<std::uint64_t>(network::ControlFrame::ProtocolHello),
                                        helloWriter.written())
                        .has_value());
    RAWFRAME_EXPECT(network::writeFrame(controlWriter, 1, std::vector<std::byte>(400)).has_value());
    RAWFRAME_EXPECT(controlWriter.written().size() > tight.sessions.maximumPreAdmissionBytes);
    const auto kControl = raw->openStream(kConnection, false);
    RAWFRAME_EXPECT(kControl.has_value() && raw->send(kConnection, *kControl, controlWriter.written()).has_value());
    admitting.run(5);
    RAWFRAME_EXPECT(admitting.find(admitting.serverEvents, SessionEventKind::Admitted) != nullptr);
    RAWFRAME_EXPECT(admitting.find(admitting.serverEvents, SessionEventKind::Ended) == nullptr);

    // But no one frame of a peer not yet admitted passes that bound, though
    // it is within the frame bound: one before the hello ends it unread.
    World refusing{0, {}, tight};
    auto early = *refusing.network.provider(kTransport);
    const ConnectionId kEarly = *early->connect({"game"});
    refusing.run(5);
    early->poll(ignored, 100);
    std::vector<std::byte> large(1024);
    network::Writer largeWriter{large};
    RAWFRAME_EXPECT(network::writePreface(largeWriter, {.kind = network::StreamKind::Control}).has_value());
    RAWFRAME_EXPECT(network::writeFrame(largeWriter, 1, std::vector<std::byte>(600)).has_value());
    RAWFRAME_EXPECT(600 < tight.sessions.maximumFramePayload);
    const auto kEarlyControl = early->openStream(kEarly, false);
    RAWFRAME_EXPECT(kEarlyControl.has_value() &&
                    early->send(kEarly, *kEarlyControl, largeWriter.written()).has_value());
    refusing.run(5);
    const SessionEvent* ended = refusing.find(refusing.serverEvents, SessionEventKind::Ended);
    RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::ProtocolViolation);
    RAWFRAME_EXPECT(refusing.find(refusing.serverEvents, SessionEventKind::Admitted) == nullptr);
}

RAWFRAME_TEST(AFrameBeforeAdmissionHasOneOutcomeHoweverItArrives) {
    // A control preface and one extension frame of `payload` bytes from a
    // peer not yet admitted, whole in one send or with its last byte apart:
    // whether the connection ends.
    const auto kEnds = [](std::size_t payload, bool split) {
        Setup tight;
        tight.sessions.maximumPreAdmissionBytes = 512;
        World world{0, {}, tight};
        auto raw = *world.network.provider(kTransport);
        const ConnectionId kConnection = *raw->connect({"game"});
        world.run(5);
        std::vector<network::Event> ignored;
        raw->poll(ignored, 100);
        std::vector<std::byte> bytes(1024);
        network::Writer writer{bytes};
        RAWFRAME_EXPECT(network::writePreface(writer, {.kind = network::StreamKind::Control}).has_value());
        RAWFRAME_EXPECT(network::writeFrame(writer, 1, std::vector<std::byte>(payload)).has_value());
        const std::span<const std::byte> kAll = writer.written();
        const auto kStream = raw->openStream(kConnection, false);
        RAWFRAME_EXPECT(kStream.has_value());
        if (split) {
            RAWFRAME_EXPECT(raw->send(kConnection, *kStream, kAll.first(kAll.size() - 1)).has_value());
            world.run(5);
            // Refused once the connection has ended.
            static_cast<void>(raw->send(kConnection, *kStream, kAll.last(1)));
        } else {
            RAWFRAME_EXPECT(raw->send(kConnection, *kStream, kAll).has_value());
        }
        world.run(5);
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        return ended != nullptr && ended->reason == network::EndReason::ProtocolViolation;
    };
    // Room is left in the 512 bytes for a frame's header and the preface,
    // so the largest frame is read and the next refused, either way.
    for (const bool kSplit : {false, true}) {
        RAWFRAME_EXPECT(!kEnds(480, kSplit));
        RAWFRAME_EXPECT(kEnds(481, kSplit));
        RAWFRAME_EXPECT(kEnds(512, kSplit));
    }
}

RAWFRAME_TEST(LanesThePeerDoesNotTakeEndTheConnection) {
    // The queued guaranteed events: records the peer has not
    // received, at most 1,024 and 128 KiB, none older than two seconds.
    // Past any of them the connection ends as exhausted; nothing is dropped.
    const std::vector<network::EventLaneDeclaration> kLarge = {
        {.id = 1, .fromServer = true, .maximumRecord = network::kMaximumEventRecord}};
    const Setup kRoomy{.latency = MonotonicDuration::fromMilliseconds(100),
                       .transport = {.maximumConnections = 8,
                                     .maximumStreamsPerConnection = 4,
                                     .maximumStreamSend = 1024,
                                     .maximumDatagram = 1200,
                                     .maximumQueuedEvents = 8192,
                                     .maximumQueuedBytes = 1 << 22},
                       .sessions = kSessions};
    const auto kEnded = [](World& world, const Admitted& peer) {
        world.serverEvents.clear();
        world.server->pump(world.serverEvents);
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        return ended != nullptr && ended->connection == peer.server &&
               ended->reason == network::EndReason::QueueExhausted;
    };
    const std::vector<std::byte> kOne(1);
    {
        // A thousand and twenty-four on their way are held; one more is not.
        World world{0, kLarge, kRoomy};
        const Admitted kPeer = admit(world, 60);
        for (int record = 0; record < 1024; ++record) {
            RAWFRAME_EXPECT(world.server->sendEvent(kPeer.server, 1, 1, kOne).has_value());
        }
        RAWFRAME_EXPECT(!world.server->sendEvent(kPeer.server, 1, 1, kOne).has_value());
        RAWFRAME_EXPECT(!world.server->sendEvent(kPeer.server, 1, 1, kOne).has_value() && kEnded(world, kPeer));
    }
    {
        // Received records are let go: a thousand more once those arrived.
        World world{0, kLarge, kRoomy};
        const Admitted kPeer = admit(world, 60);
        for (int round = 0; round < 3; ++round) {
            for (int record = 0; record < 1000; ++record) {
                RAWFRAME_EXPECT(world.server->sendEvent(kPeer.server, 1, 1, kOne).has_value());
            }
            world.run(25);
        }
        RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Ended) == nullptr);
    }
    {
        // Two records of 60 KiB are held; a third passes 128 KiB.
        World world{0, kLarge, kRoomy};
        const Admitted kPeer = admit(world, 60);
        const std::vector<std::byte> kLargeBody(std::size_t{60} * 1024);
        RAWFRAME_EXPECT(world.server->sendEvent(kPeer.server, 1, 1, kLargeBody).has_value() &&
                        world.server->sendEvent(kPeer.server, 1, 1, kLargeBody).has_value());
        RAWFRAME_EXPECT(!world.server->sendEvent(kPeer.server, 1, 1, kLargeBody).has_value() && kEnded(world, kPeer));
    }
    // A record the peer has not received in two seconds ends it; one that
    // takes a second and a half does not.
    const auto kEndsAt = [&](MonotonicDuration latency) {
        Setup slow = kRoomy;
        slow.latency = latency;
        slow.sessions.admissionTimeout = MonotonicDuration::fromSeconds(30);
        World world{0, kLarge, slow};
        const Admitted kPeer = admit(world, 2000);
        RAWFRAME_EXPECT(world.server->sendEvent(kPeer.server, 1, 1, kOne).has_value());
        world.serverEvents.clear();
        for (int step = 0; step < 50; ++step) {
            world.clock.advance(MonotonicDuration::fromMilliseconds(50));
            world.server->pump(world.serverEvents);
            if (world.find(world.serverEvents, SessionEventKind::Ended) != nullptr) {
                return step + 1;
            }
        }
        return 0;
    };
    RAWFRAME_EXPECT(kEndsAt(MonotonicDuration::fromMilliseconds(2500)) == 41);
    RAWFRAME_EXPECT(kEndsAt(MonotonicDuration::fromMilliseconds(1500)) == 0);
}

RAWFRAME_TEST(AControlFrameGoesOutInTheIterationItIsSent) {
    // Frames an owner sends once admitted are gathered and handed to the
    // transport together: by its flush, which it calls once an iteration's
    // sending is done, so a lone frame goes out in the iteration it was sent
    // in; by its next pump where it made none; and by a datagram to the
    // same peer, which takes the frames before it along.
    using Frames = std::vector<std::vector<std::byte>>;
    World world{0, {}, Setup{.latency = MonotonicDuration{}}};
    const Admitted kPeer = admit(world);
    const auto kSent = [&world] {
        return world.serverTransport->statistics().streamBytesSent;
    };
    const auto kFrames = [&world] {
        Frames heard;
        world.clientEvents.clear();
        world.client->pump(world.clientEvents);
        for (const SessionEvent& event : world.clientEvents) {
            if (event.kind == SessionEventKind::Frame && event.frameType == 20) {
                heard.push_back(event.payload);
            }
        }
        return heard;
    };

    const std::uint64_t kBefore = kSent();
    RAWFRAME_EXPECT(
        world.server->sendFrame(kPeer.server, network::ControlFrame::Heartbeat, bodyOf("lone")).has_value());
    RAWFRAME_EXPECT(kSent() == kBefore);
    world.server->flush();
    RAWFRAME_EXPECT(kSent() > kBefore);
    // No time passes: the peer has it at once.
    RAWFRAME_EXPECT(kFrames() == Frames{bodyOf("lone")});

    RAWFRAME_EXPECT(
        world.server->sendFrame(kPeer.server, network::ControlFrame::Heartbeat, bodyOf("left")).has_value());
    world.serverEvents.clear();
    world.server->pump(world.serverEvents);
    RAWFRAME_EXPECT(kFrames() == Frames{bodyOf("left")});

    for (const std::string_view kWord : {"one", "two", "three"}) {
        RAWFRAME_EXPECT(
            world.server->sendFrame(kPeer.server, network::ControlFrame::Heartbeat, bodyOf(kWord)).has_value());
    }
    const std::uint64_t kGathered = kSent();
    RAWFRAME_EXPECT(world.server
                        ->sendDatagram(kPeer.server,
                                       network::DatagramRecord{.lane = network::DatagramLane::State,
                                                               .laneEpoch = kPeer.epoch,
                                                               .sequence = 1,
                                                               .payload = bodyOf("state")})
                        .has_value());
    RAWFRAME_EXPECT(kSent() > kGathered);
    RAWFRAME_EXPECT((kFrames() == Frames{bodyOf("one"), bodyOf("two"), bodyOf("three")}));
}

RAWFRAME_TEST(OneConnectionsFramesInAPumpAreBounded) {
    // By their number, so whatever a frame costs. Each client's bytes arrive
    // together, as after a server that stood still.
    const auto kSend = [](World& world, ConnectionId connection, network::StreamId stream, std::vector<std::byte> all) {
        for (std::span<const std::byte> rest = all; !rest.empty();) {
            const std::size_t kPart = std::min(rest.size(), kTransport.maximumStreamSend);
            RAWFRAME_EXPECT(world.clientTransport->send(connection, stream, rest.first(kPart)).has_value());
            rest = rest.subspan(kPart);
        }
    };
    const auto kRepeat = [](std::vector<std::byte> into, std::span<const std::byte> frame, std::size_t times) {
        for (std::size_t each = 0; each < times; ++each) {
            into.insert(into.end(), frame.begin(), frame.end());
        }
        return into;
    };
    // An event record of message type 7 with nothing in it.
    std::array<std::byte, 16> bytes{};
    network::Writer record{bytes};
    RAWFRAME_EXPECT(network::writeFrame(record, network::kEventRecordFrame, std::array{std::byte{7}}).has_value());
    const auto kLane = [&](std::uint64_t epoch, std::size_t records) {
        std::array<std::byte, 32> preface{};
        network::Writer writer{preface};
        RAWFRAME_EXPECT(network::writePreface(
                            writer, {.kind = network::StreamKind::EventLane, .eventLaneId = 0, .eventLaneEpoch = epoch})
                            .has_value());
        return kRepeat({writer.written().begin(), writer.written().end()}, record.written(), records);
    };
    constexpr std::size_t kMost = network::kMaximumFramesPerPump;

    // Frames the server has no use for make no event, and count as read.
    {
        World world{0, kLanes};
        const Admitted kPeer = admit(world);
        world.serverEvents.clear();
        std::array<std::byte, 8> beat{};
        network::Writer writer{beat};
        RAWFRAME_EXPECT(
            network::writeFrame(writer, static_cast<std::uint64_t>(network::ControlFrame::Heartbeat), {}).has_value());
        // The client's control stream is the first it opened.
        kSend(world, kPeer.client, network::StreamId{0}, kRepeat({}, writer.written(), 20 * kMost));
        world.run(5);
        RAWFRAME_EXPECT(world.find(world.serverEvents, SessionEventKind::Frame) == nullptr);
        world.run(5);
        const SessionEvent* ended = world.find(world.serverEvents, SessionEventKind::Ended);
        RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::ProtocolViolation);
    }
    // Three clients at once, each with three pumps' worth and one more: all of
    // it is heard, no more than the bound of each in a pump, and none is out.
    {
        World world{0, kLanes};
        std::array<ConnectionId, 3> clients{};
        for (ConnectionId& client : clients) {
            client = world.client->connect({"game"}, hello()).value_or(ConnectionId{});
        }
        world.run(20);
        std::size_t next = 0;
        for (const SessionEvent& event : world.clientEvents) {
            if (event.kind == SessionEventKind::Admitted) {
                const auto kStream = world.clientTransport->openStream(event.connection, true);
                RAWFRAME_EXPECT(kStream.has_value());
                kSend(world, event.connection, *kStream, kLane(event.accept.connectionEpoch, (3 * kMost) + 1));
                ++next;
            }
        }
        RAWFRAME_EXPECT(next == clients.size());
        std::size_t heard = 0;
        std::size_t most = 0;
        for (int pump = 0; pump < 12; ++pump) {
            world.serverEvents.clear();
            world.run(1);
            most = std::max(most, world.serverEvents.size());
            heard += world.serverEvents.size();
            RAWFRAME_EXPECT(std::ranges::all_of(world.serverEvents, [](const SessionEvent& event) {
                return event.kind == SessionEventKind::Event && event.payloadType == 7;
            }));
        }
        RAWFRAME_EXPECT(most == clients.size() * kMost && heard == clients.size() * ((3 * kMost) + 1));
        RAWFRAME_EXPECT(world.server->struckOut() == 0);
    }
    // One that goes on past it is struck out.
    {
        World world{0, kLanes};
        const Admitted kPeer = admit(world);
        const auto kStream = world.clientTransport->openStream(kPeer.client, true);
        RAWFRAME_EXPECT(kStream.has_value());
        world.serverEvents.clear();
        kSend(world, kPeer.client, *kStream, kLane(kPeer.epoch, 12 * kMost));
        world.run(12);
        RAWFRAME_EXPECT(world.server->struckOut() == 1);
        RAWFRAME_EXPECT(std::ranges::count(world.serverEvents, SessionEventKind::Event, &SessionEvent::kind) ==
                        static_cast<std::ptrdiff_t>(network::kMaximumStrikes * kMost));
    }
}
