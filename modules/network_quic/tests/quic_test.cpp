// The QUIC provider over this machine's loopback interface: identities and
// pins, the contract's events in both directions, a pin that does not match,
// a listener with no room, and admission through Sessions on top.

#include "rawframe/network/errors.h"
#include "rawframe/network/session.h"
#include "rawframe/network_quic/errors.h"
#include "rawframe/network_quic/quic.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#define popen _popen
#define pclose _pclose
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace rawframe;
using network::CloseReason;
using network::ConnectionId;
using network::Event;
using network::EventKind;
using network_quic::QuicNetwork;
using network_quic::QuicSettings;

namespace {

constexpr network::ProviderProfile kProfile{.maximumConnections = 4,
                                            .maximumStreamsPerConnection = 4,
                                            .maximumStreamSend = 4096,
                                            .maximumDatagram = 1200,
                                            .maximumQueuedEvents = 256,
                                            .maximumQueuedBytes = 1 << 16};

/// A UDP port nothing holds right now, from the kernel. Anything on the
/// machine may take it next, so it is only a guess: see listening.
std::uint16_t freePort() {
#if defined(_WIN32)
    // Windows' sockets start per process; starting them twice is counted.
    WSADATA started{};
    ::WSAStartup(MAKEWORD(2, 2), &started);
    const SOCKET kSocket = ::socket(AF_INET, SOCK_DGRAM, 0);
    int length = sizeof(sockaddr_in);
#else
    const int kSocket = ::socket(AF_INET, SOCK_DGRAM, 0);
    socklen_t length = sizeof(sockaddr_in);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(kSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    ::getsockname(kSocket, reinterpret_cast<sockaddr*>(&address), &length);
#if defined(_WIN32)
    ::closesocket(kSocket);
#else
    ::close(kSocket);
#endif
    return ntohs(address.sin_port);
}

std::string endpointAt(std::uint16_t port) {
    return "127.0.0.1:" + std::to_string(port);
}

/// Has `listener` listen on the loopback, and its port. Only the listening
/// takes a port, so where another program had the free one first, the next is
/// tried.
std::uint16_t listening(auto& listener, const std::string& host = "127.0.0.1:") {
    for (int tries = 0; tries < 16; ++tries) {
        const std::uint16_t kPort = freePort();
        const result::Status kListens = listener.listen({host + std::to_string(kPort)});
        if (kListens.has_value()) {
            return kPort;
        }
        if (kListens.error().errorClass() != result::ErrorClass::AlreadyExists) {
            break;
        }
    }
    RAWFRAME_EXPECT(!"a provider listens");
    return 0;
}

std::vector<std::byte> bytesOf(std::string_view text) {
    const auto kBytes = std::as_bytes(std::span{text.data(), text.size()});
    return {kBytes.begin(), kBytes.end()};
}

/// Polls every provider until `done` holds or `within` passes.
bool pumpUntil(std::initializer_list<std::pair<network::Provider*, std::vector<Event>*>> sides,
               const std::function<bool()>& done,
               std::chrono::milliseconds within = std::chrono::seconds{5}) {
    const auto kDeadline = std::chrono::steady_clock::now() + within;
    while (std::chrono::steady_clock::now() < kDeadline) {
        for (const auto& [provider, events] : sides) {
            provider->poll(*events, 64);
        }
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return false;
}

const Event* find(const std::vector<Event>& events, EventKind kind) {
    for (const Event& event : events) {
        if (event.kind == kind) {
            return &event;
        }
    }
    return nullptr;
}

struct Pair {
    network_quic::Certificate identity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    std::unique_ptr<QuicNetwork> server = *QuicNetwork::create(QuicSettings{.certificate = identity});
    std::unique_ptr<QuicNetwork> client =
        *QuicNetwork::create(QuicSettings{.pin = *network_quic::fingerprintOf(identity)});
};

#if defined(_WIN32)
using Socket = SOCKET;
using AddressLength = int;
#else
using Socket = int;
using AddressLength = socklen_t;
#endif

/// A UDP relay on the loopback between one client and a server, which
/// can stop carrying anything either way, as a path gone quiet.
class Relay {
public:
    /// `at` is the address it speaks to the server from, one of the loopback's.
    explicit Relay(std::uint16_t server, std::uint32_t at = INADDR_LOOPBACK) {
        server_.sin_family = AF_INET;
        server_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        server_.sin_port = htons(server);
        socket_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(at);
        AddressLength length = sizeof(address);
        ::bind(socket_, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        ::getsockname(socket_, reinterpret_cast<sockaddr*>(&address), &length);
        port_ = ntohs(address.sin_port);
        thread_ = std::thread{[this] {
            carry();
        }};
    }
    Relay(const Relay&) = delete;
    Relay& operator=(const Relay&) = delete;
    ~Relay() {
        running_ = false;
        thread_.join();
#if defined(_WIN32)
        ::closesocket(socket_);
#else
        ::close(socket_);
#endif
    }

    [[nodiscard]] std::uint16_t port() const noexcept {
        return port_;
    }
    void block(bool blocked) noexcept {
        blocked_ = blocked;
    }

private:
    void carry() {
        std::array<char, 2048> datagram{};
        std::optional<sockaddr_in> client;
        while (running_) {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(socket_, &readable);
            timeval wait{.tv_sec = 0, .tv_usec = 10'000};
            if (::select(static_cast<int>(socket_) + 1, &readable, nullptr, nullptr, &wait) <= 0) {
                continue;
            }
            sockaddr_in from{};
            AddressLength length = sizeof(from);
            const auto kRead = ::recvfrom(socket_,
                                          datagram.data(),
                                          static_cast<int>(datagram.size()),
                                          0,
                                          reinterpret_cast<sockaddr*>(&from),
                                          &length);
            if (kRead <= 0 || blocked_) {
                continue;
            }
            const bool kFromServer = from.sin_port == server_.sin_port;
            if (!kFromServer) {
                client = from;
            }
            if (kFromServer && !client.has_value()) {
                continue;
            }
            const sockaddr_in& kTo = kFromServer ? *client : server_;
            ::sendto(socket_, datagram.data(), kRead, 0, reinterpret_cast<const sockaddr*>(&kTo), sizeof(kTo));
        }
    }

    sockaddr_in server_{};
    Socket socket_{};
    std::uint16_t port_ = 0;
    std::atomic<bool> running_{true};
    std::atomic<bool> blocked_{false};
    std::thread thread_;
};

} // namespace

RAWFRAME_TEST(IdentitiesAndFingerprints) {
    const auto kFirst = network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    const auto kSecond = network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    RAWFRAME_EXPECT(kFirst.has_value() && kSecond.has_value());
    if (!kFirst.has_value() || !kSecond.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kFirst->certificatePem.starts_with("-----BEGIN CERTIFICATE-----"));
    const auto kPrint = network_quic::fingerprintOf(*kFirst);
    RAWFRAME_EXPECT(kPrint.has_value() && *kPrint == *network_quic::fingerprintOf(*kFirst));
    RAWFRAME_EXPECT(*kPrint != *network_quic::fingerprintOf(*kSecond));
    const std::string kText = network_quic::formatFingerprint(*kPrint);
    RAWFRAME_EXPECT(kText.size() == 64 && *network_quic::parseFingerprint(kText) == *kPrint);
    RAWFRAME_EXPECT(!network_quic::parseFingerprint(kText.substr(1)).has_value());
    RAWFRAME_EXPECT(!network_quic::fingerprintOf({.certificatePem = "not a certificate"}).has_value());
    RAWFRAME_EXPECT(!network_quic::makeSelfSignedCertificate("", 1).has_value());

    // A key that is not the certificate's is refused when the network loads it.
    network_quic::Certificate mixed = *kFirst;
    mixed.privateKeyPem = kSecond->privateKeyPem;
    const auto kMixed = QuicNetwork::create(QuicSettings{.certificate = mixed});
    RAWFRAME_EXPECT(!kMixed.has_value() && kMixed.error().code() == code(network_quic::QuicError::BadCertificate));
}

RAWFRAME_TEST(TheContractOverQuic) {
    Pair pair;
    auto server = *pair.server->provider(kProfile);
    auto client = *pair.client->provider(kProfile);
    // The address the client dials, written as one of version 6.
    const std::uint16_t kPort = listening(*server, "[::ffff:127.0.0.1]:");
    RAWFRAME_EXPECT(!client->listen({endpointAt(0)}).has_value());
    RAWFRAME_EXPECT(!server->connect({endpointAt(kPort)}).has_value());

    const auto kConnection = client->connect({endpointAt(kPort)});
    RAWFRAME_EXPECT(kConnection.has_value());
    std::vector<Event> serverEvents;
    std::vector<Event> clientEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Accepted) != nullptr &&
               find(clientEvents, EventKind::Connected) != nullptr;
    }));
    const Event* accepted = find(serverEvents, EventKind::Accepted);
    if (accepted == nullptr || !kConnection.has_value()) {
        return;
    }
    const ConnectionId kPeer = accepted->connection;
    RAWFRAME_EXPECT(find(clientEvents, EventKind::Connected)->connection == *kConnection);

    // A stream opened by the connector is number 0 on both sides.
    const auto kStream = client->openStream(*kConnection, false);
    RAWFRAME_EXPECT(kStream.has_value() && kStream->value == 0);
    RAWFRAME_EXPECT(client->send(*kConnection, *kStream, bytesOf("hello")).has_value());
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}}, [&] {
        return find(serverEvents, EventKind::StreamBytes) != nullptr;
    }));
    const Event* heard = find(serverEvents, EventKind::StreamBytes);
    RAWFRAME_EXPECT(heard != nullptr && heard->stream.value == 0 && heard->bytes == bytesOf("hello"));
    // What the peer acknowledged is no longer pending on the stream.
    RAWFRAME_EXPECT(pumpUntil({{client.get(), &clientEvents}}, [&] {
        return client->pendingBytes(*kConnection, *kStream) == 0;
    }));
    RAWFRAME_EXPECT(client->pendingBytes(*kConnection, network::StreamId{8}) == 0);
    RAWFRAME_EXPECT(server->send(kPeer, network::StreamId{0}, bytesOf("world")).has_value());
    RAWFRAME_EXPECT(pumpUntil({{client.get(), &clientEvents}}, [&] {
        return find(clientEvents, EventKind::StreamBytes) != nullptr;
    }));
    const Event* answer = find(clientEvents, EventKind::StreamBytes);
    RAWFRAME_EXPECT(answer != nullptr && answer->bytes == bytesOf("world"));
    RAWFRAME_EXPECT(!client->send(*kConnection, network::StreamId{4}, bytesOf("x")).has_value());
    RAWFRAME_EXPECT(!client->send(*kConnection, *kStream, std::vector<std::byte>(4097)).has_value());

    // Datagrams, some of which the first few may lose.
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}}, [&] {
        static_cast<void>(client->sendDatagram(*kConnection, bytesOf("ping")));
        return find(serverEvents, EventKind::Datagram) != nullptr;
    }));
    const Event* datagram = find(serverEvents, EventKind::Datagram);
    RAWFRAME_EXPECT(datagram != nullptr && datagram->bytes == bytesOf("ping"));
    RAWFRAME_EXPECT(!client->sendDatagram(*kConnection, std::vector<std::byte>(1201)).has_value());
    RAWFRAME_EXPECT(client->statistics().datagramsSent >= 1 && server->statistics().datagramsDelivered >= 1);
    RAWFRAME_EXPECT(server->statistics().streamBytesDelivered == 5);

    // Closing ends both sides, each told once.
    client->close(*kConnection);
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Closed) != nullptr && find(clientEvents, EventKind::Closed) != nullptr;
    }));
    const Event* serverClosed = find(serverEvents, EventKind::Closed);
    const Event* clientClosed = find(clientEvents, EventKind::Closed);
    RAWFRAME_EXPECT(serverClosed != nullptr && serverClosed->reason == CloseReason::Closed);
    RAWFRAME_EXPECT(clientClosed != nullptr && clientClosed->reason == CloseReason::Closed);
    RAWFRAME_EXPECT(!client->send(*kConnection, *kStream, bytesOf("late")).has_value());
}

RAWFRAME_TEST(AnUnbufferedSendIsPendingUntilItsPeerHasIt) {
    // Without send buffering, a stream send is pending until its peer
    // acknowledged it: what a link's last record waits for. A path gone
    // quiet holds it pending however long; once it carries again, nothing
    // pending means the peer's side holds the bytes, read or not.
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto network = QuicNetwork::create(QuicSettings{.certificate = kIdentity});
    auto clients = QuicNetwork::create(QuicSettings{.pin = *network_quic::fingerprintOf(kIdentity)});
    RAWFRAME_EXPECT(network.has_value() && clients.has_value());
    if (!network.has_value() || !clients.has_value()) {
        return;
    }
    auto server = *(*network)->provider(kProfile);
    auto client = *(*clients)->provider(kProfile);
    Relay relay{listening(*server)};
    const auto kConnection = client->connect({endpointAt(relay.port())});
    std::vector<Event> serverEvents;
    std::vector<Event> clientEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Accepted) != nullptr &&
               find(clientEvents, EventKind::Connected) != nullptr;
    }));
    if (!kConnection.has_value()) {
        RAWFRAME_EXPECT(kConnection.has_value());
        return;
    }
    const auto kStream = client->openStream(*kConnection, false);
    if (!kStream.has_value()) {
        RAWFRAME_EXPECT(kStream.has_value());
        return;
    }

    relay.block(true);
    RAWFRAME_EXPECT(client->send(*kConnection, *kStream, std::vector<std::byte>(1000)).has_value());
    // Buffered, it would be released here at once.
    RAWFRAME_EXPECT(!pumpUntil(
        {{client.get(), &clientEvents}},
        [&] {
            return client->pendingBytes(*kConnection, *kStream) == 0;
        },
        std::chrono::milliseconds{300}));
    RAWFRAME_EXPECT(client->pendingBytes(*kConnection, *kStream) == 1000);

    relay.block(false);
    RAWFRAME_EXPECT(pumpUntil({{client.get(), &clientEvents}}, [&] {
        return client->pendingBytes(*kConnection, *kStream) == 0;
    }));
    // Acknowledged as they arrive and handed over a little later, for which the
    // sender is not needed any more: nothing of its comes through now.
    relay.block(true);
    serverEvents.clear();
    const auto kHeld = [&serverEvents] {
        std::size_t held = 0;
        for (const Event& kEvent : serverEvents) {
            held += kEvent.kind == EventKind::StreamBytes ? kEvent.bytes.size() : 0;
        }
        return held;
    };
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}}, [&] {
        return kHeld() == 1000;
    }));
}

RAWFRAME_TEST(APortAnotherServerHoldsIsRefused) {
    // A second server on a port one already holds is refused, not given a
    // share of it, which would let a client's handshake reach either.
    Pair first;
    Pair second;
    auto held = *first.server->provider(kProfile);
    auto other = *second.server->provider(kProfile);
    const std::uint16_t kPort = listening(*held);
    const auto kTaken = other->listen({endpointAt(kPort)});
    RAWFRAME_EXPECT(!kTaken.has_value() && kTaken.error().errorClass() == result::ErrorClass::AlreadyExists);
#if defined(__APPLE__) || defined(_WIN32)
    // A Mac's loopback has one address, and MsQuic holds a port of Windows for
    // all of them.
    static_cast<void>(listening(*other));
#else
    // The port of an address of this machine is that address's alone: the same
    // port of another one is free, and each server is the one it leads to.
    const std::string kBeside = "127.0.0.2:" + std::to_string(kPort);
    RAWFRAME_EXPECT(other->listen({kBeside}).has_value());
    auto toHeld = *first.client->provider(kProfile);
    auto toOther = *second.client->provider(kProfile);
    RAWFRAME_EXPECT(toHeld->connect({endpointAt(kPort)}).has_value() && toOther->connect({kBeside}).has_value());
    std::vector<Event> heldEvents;
    std::vector<Event> otherEvents;
    std::vector<Event> toHeldEvents;
    std::vector<Event> toOtherEvents;
    RAWFRAME_EXPECT(pumpUntil({{held.get(), &heldEvents},
                               {other.get(), &otherEvents},
                               {toHeld.get(), &toHeldEvents},
                               {toOther.get(), &toOtherEvents}},
                              [&] {
                                  return find(toHeldEvents, EventKind::Connected) != nullptr &&
                                         find(toOtherEvents, EventKind::Connected) != nullptr;
                              }));
#endif
}

RAWFRAME_TEST(AnotherCertificateIsNotTrusted) {
    Pair pair;
    const network_quic::Certificate kImpostor = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto impostor = *QuicNetwork::create(QuicSettings{.certificate = kImpostor});
    auto server = *impostor->provider(kProfile);
    // One whose pin comes later connects to nothing before it.
    auto awaiting = *QuicNetwork::create(QuicSettings{.pinAwaited = true});
    auto client = *awaiting->provider(kProfile);
    const std::uint16_t kPort = listening(*server);
    RAWFRAME_EXPECT(!client->connect({endpointAt(kPort)}).has_value());
    awaiting->pin(*network_quic::fingerprintOf(pair.identity));
    const auto kConnection = client->connect({endpointAt(kPort)});
    std::vector<Event> serverEvents;
    std::vector<Event> clientEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(clientEvents, EventKind::Closed) != nullptr;
    }));
    const Event* closed = find(clientEvents, EventKind::Closed);
    RAWFRAME_EXPECT(closed != nullptr && closed->reason == CloseReason::Untrusted);
    RAWFRAME_EXPECT(find(clientEvents, EventKind::Connected) == nullptr);
    RAWFRAME_EXPECT(find(serverEvents, EventKind::Accepted) == nullptr);
}

RAWFRAME_TEST(APathGoneQuietEndsBothSidesAsSilent) {
    // Nothing either way for the idle timeout ends each side as silent,
    // not as a close either side sent.
    constexpr auto kIdle = execution::MonotonicDuration::fromMilliseconds(500);
    constexpr auto kKeepAlive = execution::MonotonicDuration::fromMilliseconds(100);
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto network =
        QuicNetwork::create(QuicSettings{.certificate = kIdentity, .idleTimeout = kIdle, .keepAlive = kKeepAlive});
    auto clients = QuicNetwork::create(
        QuicSettings{.pin = *network_quic::fingerprintOf(kIdentity), .idleTimeout = kIdle, .keepAlive = kKeepAlive});
    RAWFRAME_EXPECT(network.has_value() && clients.has_value());
    if (!network.has_value() || !clients.has_value()) {
        return;
    }
    auto server = *(*network)->provider(kProfile);
    auto client = *(*clients)->provider(kProfile);
    Relay relay{listening(*server)};
    RAWFRAME_EXPECT(client->connect({endpointAt(relay.port())}).has_value());
    std::vector<Event> serverEvents;
    std::vector<Event> clientEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Accepted) != nullptr &&
               find(clientEvents, EventKind::Connected) != nullptr;
    }));
    // Kept alive while the path carries it.
    RAWFRAME_EXPECT(!pumpUntil(
        {{server.get(), &serverEvents}, {client.get(), &clientEvents}},
        [&] {
            return find(serverEvents, EventKind::Closed) != nullptr || find(clientEvents, EventKind::Closed) != nullptr;
        },
        std::chrono::milliseconds{1500}));
    relay.block(true);
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Closed) != nullptr && find(clientEvents, EventKind::Closed) != nullptr;
    }));
    const Event* serverClosed = find(serverEvents, EventKind::Closed);
    const Event* clientClosed = find(clientEvents, EventKind::Closed);
    RAWFRAME_EXPECT(serverClosed != nullptr && serverClosed->reason == CloseReason::Silent);
    RAWFRAME_EXPECT(clientClosed != nullptr && clientClosed->reason == CloseReason::Silent);
}

RAWFRAME_TEST(AFullListenerRefuses) {
    Pair pair;
    network::ProviderProfile single = kProfile;
    single.maximumConnections = 1;
    auto server = *pair.server->provider(single);
    auto first = *pair.client->provider(kProfile);
    auto second = *pair.client->provider(kProfile);
    const std::uint16_t kPort = listening(*server);
    RAWFRAME_EXPECT(first->connect({endpointAt(kPort)}).has_value());
    std::vector<Event> serverEvents;
    std::vector<Event> firstEvents;
    std::vector<Event> secondEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {first.get(), &firstEvents}}, [&] {
        return find(firstEvents, EventKind::Connected) != nullptr;
    }));
    RAWFRAME_EXPECT(second->connect({endpointAt(kPort)}).has_value());
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {second.get(), &secondEvents}}, [&] {
        return find(secondEvents, EventKind::Closed) != nullptr;
    }));
    const Event* refused = find(secondEvents, EventKind::Closed);
    RAWFRAME_EXPECT(refused != nullptr && refused->reason == CloseReason::Refused);

    // A provider going away tells its peers it is gone.
    server.reset();
    RAWFRAME_EXPECT(pumpUntil({{first.get(), &firstEvents}}, [&] {
        return find(firstEvents, EventKind::Closed) != nullptr;
    }));
    const Event* gone = find(firstEvents, EventKind::Closed);
    RAWFRAME_EXPECT(gone != nullptr && gone->reason == CloseReason::PeerGone);
}

RAWFRAME_TEST(OneAddressKeepsNobodyOut) {
    Pair pair;
    network::ProviderProfile places = kProfile;
    places.maximumConnections = 3;
    places.newestFirst = true;
    auto server = *pair.server->provider(places);
    auto loud = *pair.client->provider(kProfile);
    auto quiet = *pair.client->provider(kProfile);
    const std::uint16_t kPort = listening(*server);
    std::vector<Event> serverEvents;
    std::vector<Event> loudEvents;
    std::vector<Event> quietEvents;
    const auto kCount = [](const std::vector<Event>& events, EventKind kind) {
        return std::ranges::count(events, kind, &Event::kind);
    };
    // Accepted, and `closed` in all have made room by then.
    const auto kJoins = [&](network::Provider& who, const std::string& at, std::ptrdiff_t closed) {
        const auto kBefore = kCount(serverEvents, EventKind::Accepted);
        RAWFRAME_EXPECT(who.connect({at}).has_value());
        RAWFRAME_EXPECT(
            pumpUntil({{server.get(), &serverEvents}, {loud.get(), &loudEvents}, {quiet.get(), &quietEvents}}, [&] {
                return kCount(serverEvents, EventKind::Accepted) == kBefore + 1 &&
                       kCount(serverEvents, EventKind::Closed) == closed &&
                       kCount(loudEvents, EventKind::Closed) == closed;
            }));
        return serverEvents[static_cast<std::size_t>(
                                std::ranges::find(serverEvents, EventKind::Accepted, &Event::kind) -
                                serverEvents.begin())]
            .connection;
    };
    // The first is let in; of those after it, the oldest makes room for the next.
    server->admitted(kJoins(*loud, endpointAt(kPort), 0));
    kJoins(*loud, endpointAt(kPort), 0);
    kJoins(*loud, endpointAt(kPort), 0);
    kJoins(*loud, endpointAt(kPort), 1);
    // Another address finds a place, and keeps it however many more come from
    // the first. A Mac's loopback has the one address.
#if !defined(__APPLE__)
    const Relay kRelay{kPort, INADDR_LOOPBACK + 1};
    kJoins(*quiet, "127.0.0.2:" + std::to_string(kRelay.port()), 2);
    kJoins(*loud, endpointAt(kPort), 3);
    kJoins(*loud, endpointAt(kPort), 4);
    RAWFRAME_EXPECT(find(quietEvents, EventKind::Closed) == nullptr);
#endif
    std::vector<std::uint64_t> out;
    for (const Event& kEvent : serverEvents) {
        if (kEvent.kind == EventKind::Closed) {
            RAWFRAME_EXPECT(kEvent.reason == CloseReason::Refused);
            out.push_back(kEvent.connection.value);
        }
    }
    RAWFRAME_EXPECT(!out.empty() && std::ranges::is_sorted(out) &&
                    out.front() != find(serverEvents, EventKind::Accepted)->connection.value);
}

// A listener speaks one application protocol, its ALPN: a game's
// client cannot reach a tooling listener, and a tooling client can.
RAWFRAME_TEST(AnotherApplicationIsRefused) {
    Pair pair;
    network::ProviderProfile tooling = kProfile;
    tooling.application = network::kToolingApplication;
    auto server = *pair.server->provider(tooling);
    auto game = *pair.client->provider(kProfile);
    auto tool = *pair.client->provider(tooling);
    const std::uint16_t kPort = listening(*server);
    RAWFRAME_EXPECT(game->connect({endpointAt(kPort)}).has_value());
    std::vector<Event> serverEvents;
    std::vector<Event> gameEvents;
    std::vector<Event> toolEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {game.get(), &gameEvents}}, [&] {
        return find(gameEvents, EventKind::Closed) != nullptr;
    }));
    RAWFRAME_EXPECT(find(gameEvents, EventKind::Connected) == nullptr);
    RAWFRAME_EXPECT(find(serverEvents, EventKind::Accepted) == nullptr);
    RAWFRAME_EXPECT(tool->connect({endpointAt(kPort)}).has_value());
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {tool.get(), &toolEvents}}, [&] {
        return find(toolEvents, EventKind::Connected) != nullptr && find(serverEvents, EventKind::Accepted) != nullptr;
    }));
    network::ProviderProfile nameless = kProfile;
    nameless.application = {};
    RAWFRAME_EXPECT(!pair.server->provider(nameless).has_value());
}

// The egress queued ceilings: what one provider has handed
// MsQuic and MsQuic has not yet released is held across its connections as
// well as per connection. Past the aggregate a datagram is lost and a stream
// send closes its connection, since a reliable stream cannot lose bytes.
// Each send here passes the aggregate alone, so how soon MsQuic releases
// earlier ones does not matter.
RAWFRAME_TEST(WhatWaitsToBeSentIsHeldAcrossConnections) {
    RAWFRAME_EXPECT(!QuicNetwork::create(QuicSettings{.maximumSendingBytesInAll = 0}).has_value());
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto network = QuicNetwork::create(QuicSettings{.certificate = kIdentity, .maximumSendingBytesInAll = 900});
    auto clients = QuicNetwork::create(QuicSettings{.pin = *network_quic::fingerprintOf(kIdentity)});
    RAWFRAME_EXPECT(network.has_value() && clients.has_value());
    if (!network.has_value() || !clients.has_value()) {
        return;
    }
    auto server = *(*network)->provider(kProfile);
    auto client = *(*clients)->provider(kProfile);
    const std::uint16_t kPort = listening(*server);
    RAWFRAME_EXPECT(client->connect({endpointAt(kPort)}).has_value());
    std::vector<Event> serverEvents;
    std::vector<Event> clientEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Accepted) != nullptr &&
               find(clientEvents, EventKind::Connected) != nullptr;
    }));
    const Event* accepted = find(serverEvents, EventKind::Accepted);
    if (accepted == nullptr) {
        return;
    }
    const ConnectionId kPeer = accepted->connection;

    // A datagram past the aggregate is lost, counted as dropped.
    const std::uint64_t kDroppedBefore = server->statistics().datagramsDropped;
    RAWFRAME_EXPECT(server->sendDatagram(kPeer, std::vector<std::byte>(1000)).has_value());
    RAWFRAME_EXPECT(server->statistics().datagramsDropped == kDroppedBefore + 1);

    // So is a stream send, and its connection closes.
    const auto kStream = server->openStream(kPeer, false);
    RAWFRAME_EXPECT(kStream.has_value());
    if (!kStream.has_value()) {
        return;
    }
    const auto kRefused = server->send(kPeer, *kStream, std::vector<std::byte>(1000));
    RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().errorClass() == result::ErrorClass::ResourceExhausted);
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}}, [&] {
        const Event* closed = find(serverEvents, EventKind::Closed);
        return closed != nullptr && closed->reason == CloseReason::QueueExhausted;
    }));
}

RAWFRAME_TEST(WhatIsNotReadWaitsWithItsSender) {
    // Sixteen times what the server's queue holds, sent while it reads nothing:
    // all of it comes, in order, once it does.
    constexpr std::size_t kSent = std::size_t{1} << 20U;
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto network = QuicNetwork::create(QuicSettings{.certificate = kIdentity});
    auto clients = QuicNetwork::create(
        QuicSettings{.pin = *network_quic::fingerprintOf(kIdentity), .maximumSendingBytes = 2 * kSent});
    RAWFRAME_EXPECT(network.has_value() && clients.has_value());
    if (!network.has_value() || !clients.has_value()) {
        return;
    }
    network::ProviderProfile waits = kProfile;
    waits.receivingWaits = true;
    auto server = *(*network)->provider(waits);
    auto client = *(*clients)->provider(kProfile);
    const auto kConnection = client->connect({endpointAt(listening(*server))});
    std::vector<Event> serverEvents;
    std::vector<Event> clientEvents;
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        return find(serverEvents, EventKind::Accepted) != nullptr &&
               find(clientEvents, EventKind::Connected) != nullptr;
    }));
    const auto kStream = kConnection.has_value() ? client->openStream(*kConnection, false)
                                                 : result::Result<network::StreamId>{network::StreamId{}};
    RAWFRAME_EXPECT(kConnection.has_value() && kStream.has_value());
    if (!kConnection.has_value() || !kStream.has_value()) {
        return;
    }
    const auto kByte = [](std::size_t at) {
        return static_cast<std::byte>(at % 251);
    };
    std::vector<std::byte> piece(4096);
    for (std::size_t at = 0; at < kSent; at += piece.size()) {
        for (std::size_t each = 0; each < piece.size(); ++each) {
            piece[each] = kByte(at + each);
        }
        RAWFRAME_EXPECT(client->send(*kConnection, *kStream, piece).has_value());
    }
    // Neither side is done meanwhile, and the server's queue is long full.
    RAWFRAME_EXPECT(!pumpUntil(
        {{client.get(), &clientEvents}},
        [&] {
            return client->pendingBytes(*kConnection, *kStream) == 0;
        },
        std::chrono::milliseconds{300}));
    // Held back after it was read fast for some windows, it still leaves room for
    // what comes on another stream.
    std::size_t came = 0;
    bool inOrder = true;
    bool other = false;
    std::optional<network::StreamId> full;
    const auto kTake = [&] {
        for (const Event& kEvent : serverEvents) {
            if (!kEvent.bytes.empty() && !full.has_value() && came >= kSent / 2) {
                full = kEvent.stream;
                RAWFRAME_EXPECT(server->hold(kEvent.connection, kEvent.stream, true));
            }
            if (!kEvent.bytes.empty() && full.has_value() && full != kEvent.stream) {
                other = true;
                RAWFRAME_EXPECT(server->hold(kEvent.connection, *full, false));
                continue;
            }
            for (const std::byte kEach : kEvent.bytes) {
                inOrder = inOrder && kEach == kByte(came++);
            }
        }
        serverEvents.clear();
    };
    serverEvents.clear();
    RAWFRAME_EXPECT(!pumpUntil(
        {{server.get(), &serverEvents}, {client.get(), &clientEvents}},
        [&] {
            kTake();
            return came >= kSent;
        },
        std::chrono::milliseconds{300}));
    const auto kOther = client->openStream(*kConnection, false);
    RAWFRAME_EXPECT(kOther.has_value() && client->send(*kConnection, *kOther, std::array<std::byte, 1>{}).has_value());
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {client.get(), &clientEvents}}, [&] {
        kTake();
        return came >= kSent;
    }));
    RAWFRAME_EXPECT(came == kSent && inOrder && other && find(clientEvents, EventKind::Closed) == nullptr);
}

RAWFRAME_TEST(SessionsAdmitOverQuic) {
    Pair pair;
    auto serverTransport = *pair.server->provider(kProfile);
    auto clientTransport = *pair.client->provider(kProfile);
    const execution::SteadyClock kClock;
    constexpr network::SessionProfile kSessions{.maximumSessions = 4,
                                                .maximumPreAdmissionBytes = 2048,
                                                .maximumControlBuffer = 1 << 16,
                                                .maximumFramePayload = 4096,
                                                .maximumDatagramPayload = 1024,
                                                .admissionTimeout = execution::MonotonicDuration::fromSeconds(5)};
    network::Compatibility compatibility{.protocol = network::protocolFingerprint()};
    compatibility.game.bytes.fill(std::byte{1});
    compatibility.schema.bytes.fill(std::byte{2});
    auto server = *network::Sessions::server(
        *serverTransport, kClock, network::ServerSettings{.profile = kSessions, .expected = compatibility});
    auto client = *network::Sessions::client(*clientTransport, kClock, {.profile = kSessions});
    const std::uint16_t kPort = listening(*server);
    RAWFRAME_EXPECT(client
                        ->connect({endpointAt(kPort)},
                                  network::Hello{.compatibility = compatibility,
                                                 .requestedSession = {std::byte{'a'}},
                                                 .maximumDatagram = 1200,
                                                 .maximumFrame = 65536})
                        .has_value());
    std::vector<network::SessionEvent> serverEvents;
    std::vector<network::SessionEvent> clientEvents;
    const auto kAdmitted = [](const std::vector<network::SessionEvent>& events) {
        for (const network::SessionEvent& event : events) {
            if (event.kind == network::SessionEventKind::Admitted) {
                return &event;
            }
        }
        return static_cast<const network::SessionEvent*>(nullptr);
    };
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (std::chrono::steady_clock::now() < kDeadline &&
           (kAdmitted(serverEvents) == nullptr || kAdmitted(clientEvents) == nullptr)) {
        server->pump(serverEvents);
        client->pump(clientEvents);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    const network::SessionEvent* granted = kAdmitted(serverEvents);
    const network::SessionEvent* admitted = kAdmitted(clientEvents);
    RAWFRAME_EXPECT(granted != nullptr && admitted != nullptr);
    if (granted != nullptr && admitted != nullptr) {
        // Epochs from the secure source, the same on both sides.
        RAWFRAME_EXPECT(admitted->accept.replicationEpoch == granted->accept.replicationEpoch);
        RAWFRAME_EXPECT(admitted->accept.replicationEpoch != 0);
    }
}

RAWFRAME_TEST(AStalledPeerEndsWithinTheEventAge) {
    // A peer that stops acknowledging an event lane's record ends as
    // exhausted once the record has waited kMaximumEventAge, not when the
    // connection goes idle.
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto network = QuicNetwork::create(QuicSettings{.certificate = kIdentity});
    auto clients = QuicNetwork::create(QuicSettings{.pin = *network_quic::fingerprintOf(kIdentity)});
    RAWFRAME_EXPECT(network.has_value() && clients.has_value());
    if (!network.has_value() || !clients.has_value()) {
        return;
    }
    auto serverTransport = *(*network)->provider(kProfile);
    auto clientTransport = *(*clients)->provider(kProfile);
    const execution::SteadyClock kClock;
    constexpr network::SessionProfile kSessions{.maximumSessions = 4,
                                                .maximumPreAdmissionBytes = 2048,
                                                .maximumControlBuffer = 1 << 16,
                                                .maximumFramePayload = 4096,
                                                .maximumDatagramPayload = 1024,
                                                .admissionTimeout = execution::MonotonicDuration::fromSeconds(5)};
    const std::vector<network::EventLaneDeclaration> kLanes{{.id = 1, .fromServer = true, .maximumRecord = 1024}};
    network::Compatibility compatibility{.protocol = network::protocolFingerprint()};
    auto server = *network::Sessions::server(
        *serverTransport,
        kClock,
        network::ServerSettings{.profile = kSessions, .expected = compatibility, .lanes = kLanes});
    auto client = *network::Sessions::client(*clientTransport, kClock, {.profile = kSessions, .lanes = kLanes});
    Relay relay{listening(*server)};
    RAWFRAME_EXPECT(client
                        ->connect({endpointAt(relay.port())},
                                  network::Hello{.compatibility = compatibility,
                                                 .requestedSession = {std::byte{'a'}},
                                                 .maximumDatagram = 1200,
                                                 .maximumFrame = 65536})
                        .has_value());
    std::vector<network::SessionEvent> serverEvents;
    std::vector<network::SessionEvent> clientEvents;
    const auto kOf = [](const std::vector<network::SessionEvent>& events, network::SessionEventKind kind) {
        for (const network::SessionEvent& event : events) {
            if (event.kind == kind) {
                return &event;
            }
        }
        return static_cast<const network::SessionEvent*>(nullptr);
    };
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (std::chrono::steady_clock::now() < deadline &&
           (kOf(serverEvents, network::SessionEventKind::Admitted) == nullptr ||
            kOf(clientEvents, network::SessionEventKind::Admitted) == nullptr)) {
        server->pump(serverEvents);
        client->pump(clientEvents);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    const network::SessionEvent* granted = kOf(serverEvents, network::SessionEventKind::Admitted);
    if (granted == nullptr) {
        RAWFRAME_EXPECT(granted != nullptr);
        return;
    }
    const ConnectionId kPeer = granted->connection;

    relay.block(true);
    RAWFRAME_EXPECT(server->sendEvent(kPeer, 1, 7, std::vector<std::byte>(100)).has_value());
    const auto kSent = std::chrono::steady_clock::now();
    serverEvents.clear();
    deadline = kSent + std::chrono::seconds{15};
    while (std::chrono::steady_clock::now() < deadline &&
           kOf(serverEvents, network::SessionEventKind::Ended) == nullptr) {
        server->pump(serverEvents);
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    const network::SessionEvent* ended = kOf(serverEvents, network::SessionEventKind::Ended);
    const auto kTook = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - kSent);
    RAWFRAME_EXPECT(ended != nullptr && ended->reason == network::EndReason::QueueExhausted);
    RAWFRAME_EXPECT(kTook < std::chrono::seconds{4});
}

// Where the tests run without Python, on an Android device, no
// browser is played.
#if defined(RAWFRAME_WEBTRANSPORT_CLIENT)
RAWFRAME_TEST(ABrowserReachesTheServerOverWebTransport) {
    // aioquic, an independent HTTP/3 and WebTransport implementation, plays
    // the browser: it opens a session, sends on a stream and as a
    // datagram, and the owner answers each way, as on any connection. Then it
    // sends three times what the queue holds while the owner reads nothing,
    // and all of it comes once it does.
    const auto kIdentity = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    auto network = QuicNetwork::create(QuicSettings{.certificate = kIdentity, .webTransport = true});
    RAWFRAME_EXPECT(network.has_value());
    if (!network.has_value()) {
        return;
    }
    network::ProviderProfile waits = kProfile;
    waits.receivingWaits = true;
    auto server = *(*network)->provider(waits);
    const std::uint16_t kPort = listening(*server);
    std::string said;
    std::atomic<bool> browserDone = false;
    std::thread browser{[&said, &browserDone, kPort] {
        const std::string kCommand =
            RAWFRAME_PYTHON " " RAWFRAME_WEBTRANSPORT_CLIENT " " + std::to_string(kPort) + " 2>&1";
        if (std::FILE* output = ::popen(kCommand.c_str(), "r")) {
            char buffer[256];
            while (std::fgets(buffer, sizeof buffer, output) != nullptr) {
                said += buffer;
            }
            said += ::pclose(output) == 0 ? "" : "(failed)";
        }
        browserDone = true;
    }};
    std::vector<Event> events;
    ConnectionId browserSide;
    bool answeredStream = false;
    bool answeredDatagram = false;
    // The server answers for as long as the browser plays: Python and
    // aioquic may take seconds to start on a busy runner, and a server that
    // stopped first left the browser unanswered (Windows).
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
    constexpr std::size_t kMuch = 200'000;
    std::size_t much = 0;
    while (std::chrono::steady_clock::now() < kDeadline && !browserDone) {
        events.clear();
        server->poll(events, 64);
        for (const Event& event : events) {
            if (event.kind == EventKind::Accepted) {
                browserSide = event.connection;
            } else if (event.kind == EventKind::StreamBytes && event.bytes == bytesOf("ping")) {
                RAWFRAME_EXPECT(server->send(browserSide, event.stream, bytesOf("pong")).has_value());
                const auto kOwn = server->openStream(browserSide, true);
                RAWFRAME_EXPECT(kOwn.has_value() && server->send(browserSide, *kOwn, bytesOf("hello")).has_value());
                answeredStream = true;
            } else if (event.kind == EventKind::StreamBytes) {
                if (much == 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds{300});
                }
                much += event.bytes.size();
                if (much == kMuch) {
                    RAWFRAME_EXPECT(server->send(browserSide, event.stream, bytesOf("all")).has_value());
                }
            } else if (event.kind == EventKind::Datagram && event.bytes == bytesOf("dgram")) {
                RAWFRAME_EXPECT(server->sendDatagram(browserSide, bytesOf("back")).has_value());
                answeredDatagram = true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    browser.join();
    // A machine may lack the browser's Python packages; CI may not, or this
    // would go quiet there (GitHub sets CI in every job).
    if (said.contains("webtransport: not played") && std::getenv("CI") == nullptr) {
        std::printf("skipped: %s\n", said.c_str());
        return;
    }
    RAWFRAME_EXPECT(browserSide.valid() && answeredStream && answeredDatagram && much == kMuch);
    RAWFRAME_EXPECT(said.find("webtransport: answered") != std::string::npos);
    if (said.find("webtransport: answered") == std::string::npos) {
        std::fprintf(stderr, "%s\n", said.c_str());
    }
}
#endif

// A server's identity renewed while it listens: a connection made
// before keeps going, a client pinned to the new identity is accepted, and
// one pinned to the old is not.
RAWFRAME_TEST(ARenewedIdentityServesNewConnectionsAndKeepsOldOnes) {
    Pair pair;
    auto server = *pair.server->provider(kProfile);
    auto before = *pair.client->provider(kProfile);
    const std::uint16_t kPort = listening(*server);
    RAWFRAME_EXPECT(before->connect({endpointAt(kPort)}).has_value());
    std::vector<Event> serverEvents;
    std::vector<Event> beforeEvents;
    // Both sides of it: the server accepts at its own end of the handshake,
    // which may come after the client's, and later than another's.
    const bool kBoth = pumpUntil({{server.get(), &serverEvents}, {before.get(), &beforeEvents}}, [&] {
        return find(beforeEvents, EventKind::Connected) != nullptr &&
               find(serverEvents, EventKind::Accepted) != nullptr;
    });
    RAWFRAME_EXPECT(kBoth);
    if (!kBoth) {
        return;
    }
    // The ids are copied: pumping appends to the events, which moves them.
    const network::ConnectionId kServerSide = find(serverEvents, EventKind::Accepted)->connection;
    const network::ConnectionId kClientSide = find(beforeEvents, EventKind::Connected)->connection;
    const network_quic::Certificate kRenewed = *network_quic::makeSelfSignedCertificate("rawframe-test", 1);
    RAWFRAME_EXPECT(pair.server->renew(kRenewed).has_value());
    RAWFRAME_EXPECT(!pair.server->renew(network_quic::Certificate{}).has_value());

    // Pinned to the new identity, a client is accepted.
    auto renewedNetwork = *QuicNetwork::create(QuicSettings{.pin = *network_quic::fingerprintOf(kRenewed)});
    auto renewed = *renewedNetwork->provider(kProfile);
    std::vector<Event> renewedEvents;
    RAWFRAME_EXPECT(renewed->connect({endpointAt(kPort)}).has_value());
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {renewed.get(), &renewedEvents}}, [&] {
        return find(renewedEvents, EventKind::Connected) != nullptr;
    }));
    // Pinned to the old, a new client is not.
    auto stale = *pair.client->provider(kProfile);
    std::vector<Event> staleEvents;
    RAWFRAME_EXPECT(stale->connect({endpointAt(kPort)}).has_value());
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {stale.get(), &staleEvents}}, [&] {
        return find(staleEvents, EventKind::Closed) != nullptr;
    }));
    const Event* untrusted = find(staleEvents, EventKind::Closed);
    RAWFRAME_EXPECT(untrusted != nullptr && untrusted->reason == CloseReason::Untrusted);
    // The connection from before still carries what is sent on it, on a
    // stream, which nothing on the way may lose.
    const auto kStream = before->openStream(kClientSide, false);
    RAWFRAME_EXPECT(kStream.has_value() && before->send(kClientSide, *kStream, bytesOf("still here")).has_value());
    const auto kHeard = [&] {
        for (const Event& event : serverEvents) {
            if (event.kind == EventKind::StreamBytes && event.connection == kServerSide) {
                return true;
            }
        }
        return false;
    };
    RAWFRAME_EXPECT(pumpUntil({{server.get(), &serverEvents}, {before.get(), &beforeEvents}}, kHeard));
    RAWFRAME_EXPECT(find(beforeEvents, EventKind::Closed) == nullptr);
}
