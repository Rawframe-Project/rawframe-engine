#pragma once

// The provider-neutral transport contract: listeners, logical
// connections, reliable ordered streams, unreliable datagrams, and a bounded
// queue of owned events the Runtime drains. It carries opaque bytes and knows
// no World, entity, or gameplay meaning. QUIC and loopback providers both
// implement it; nothing above it sees which.

#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::network {

/// Where a listener is reached. For loopback, a name; for QUIC, host and port.
struct Endpoint {
    std::string name;
};

/// One logical connection, local to the provider that made it. Never reused
/// for the provider's life, never zero.
struct ConnectionId {
    std::uint64_t value = 0;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return value != 0;
    }
    friend constexpr bool operator==(ConnectionId, ConnectionId) noexcept = default;
};

/// A stream within one connection, numbered as QUIC numbers them: the low bit
/// says who opened it (0 the connecting side, 1 the accepting side) and the
/// next bit whether only its opener sends on it.
struct StreamId {
    std::uint64_t value = 0;

    [[nodiscard]] constexpr bool openedByConnector() const noexcept {
        return (value & 1U) == 0;
    }
    [[nodiscard]] constexpr bool unidirectional() const noexcept {
        return (value & 2U) != 0;
    }
    friend constexpr bool operator==(StreamId, StreamId) noexcept = default;
};

/// The application protocols a provider's connections may speak: a
/// game's, and the tooling protocol's, which never shares a
/// game's lanes.
inline constexpr std::string_view kGameApplication = "rawframe-game-v1";
inline constexpr std::string_view kToolingApplication = "rawframe-tooling-v1";
/// A shared authoring session's.
inline constexpr std::string_view kAuthoringApplication = "rawframe-authoring-v1";

/// Every bound a provider enforces. All are required: zero is refused, and
/// nothing grows without one.
struct ProviderProfile {
    /// The application protocol its connections speak, QUIC's ALPN; a peer
    /// speaking another is refused (`Closed`, `Refused` on loopback, the
    /// handshake failing on QUIC). Never empty; one of the constants above,
    /// or text that outlives the provider.
    std::string_view application = kGameApplication;
    /// Connections open at once, connecting, admitted, or draining.
    std::size_t maximumConnections = 0;
    /// Streams one side may open on one connection.
    std::size_t maximumStreamsPerConnection = 0;
    /// Bytes one stream send may carry.
    std::size_t maximumStreamSend = 0;
    /// Bytes one datagram may carry, whole.
    std::size_t maximumDatagram = 0;
    /// Events waiting for the Runtime per connection, and their bytes.
    std::size_t maximumQueuedEvents = 0;
    std::size_t maximumQueuedBytes = 0;
    /// Whether a stream's bytes wait with the peer that sends them where the
    /// queue has no room, held by QUIC's own flow control until the Runtime has
    /// read on. MsQuic holds as much again of each connection meanwhile.
    /// Off, they end the connection, as they do on loopback either way. On where
    /// the owner may stand still while its peers send on, as a game's server that
    /// loads, and for protocols with long records.
    bool receivingWaits = false;
    /// Whether the owner says whom it has admitted (`Provider::admitted`). Where
    /// every place is taken, the newest then takes the place of the oldest that
    /// is not admitted, from the address that holds most of those; it ends as
    /// `Refused`. So nobody keeps others out with connections that say nothing.
    /// Off, one more is refused, and none makes room.
    bool newestFirst = false;
};

/// Why a connection ended, as its peer and its owner are told.
enum class CloseReason : std::uint8_t {
    /// Either side closed it on purpose.
    Closed,
    /// Its peer's provider went away.
    PeerGone,
    /// A reliable stream could not be queued: the connection cannot keep its
    /// promise, so it ends rather than drop bytes.
    QueueExhausted,
    /// The listener had no room for another connection.
    Refused,
    /// The peer's identity was not the one this side trusts: a server
    /// certificate that does not match the pin.
    Untrusted,
    /// Nothing came from the peer for the idle timeout, so this side let
    /// the connection go: silence, not a close either side sent.
    Silent,
};

enum class EventKind : std::uint8_t {
    /// A connection this side asked for is ready to carry bytes.
    Connected,
    /// A peer connected to one of this side's listeners.
    Accepted,
    /// Bytes on a stream, in order, possibly a part of what was sent.
    StreamBytes,
    /// One whole datagram.
    Datagram,
    /// The connection ended; nothing more arrives on it.
    Closed,
};

/// One thing that happened, with every byte owned.
struct Event {
    EventKind kind = EventKind::Closed;
    ConnectionId connection;
    StreamId stream;
    std::vector<std::byte> bytes;
    CloseReason reason = CloseReason::Closed;
    /// Accepted: whose network it came from, a home's or that of a rented
    /// server, as a number that says no more than whether two are the same.
    /// Nought where the transport does not know.
    std::uint64_t from = 0;
};

/// What a provider counted. Monotonic totals.
struct ProviderStatistics {
    std::uint64_t datagramsSent = 0;
    std::uint64_t datagramsDelivered = 0;
    /// Lost on the way, or dropped because the receiving queue was full.
    std::uint64_t datagramsDropped = 0;
    std::uint64_t streamBytesSent = 0;
    std::uint64_t streamBytesDelivered = 0;
};

class Provider {
public:
    Provider() = default;
    Provider(const Provider&) = delete;
    Provider& operator=(const Provider&) = delete;
    virtual ~Provider() = default;

    /// Accepts connections at `endpoint` until the provider goes away.
    [[nodiscard]] virtual result::Status listen(const Endpoint& endpoint) = 0;
    /// Starts connecting; `Connected` or `Closed` follows through `poll`.
    [[nodiscard]] virtual result::Result<ConnectionId> connect(const Endpoint& endpoint) = 0;
    /// Opens a stream on a connection. Its bytes reach the peer in order.
    [[nodiscard]] virtual result::Result<StreamId> openStream(ConnectionId connection, bool unidirectional) = 0;
    /// Queues bytes on a stream. Success means the provider owns them now,
    /// not that the peer has them.
    [[nodiscard]] virtual result::Status
    send(ConnectionId connection, StreamId stream, std::span<const std::byte> bytes) = 0;
    /// Bytes sent on a stream of this side's that its peer has not yet
    /// received, as far as this provider can tell; none for a stream
    /// or connection it does not know.
    [[nodiscard]] virtual std::size_t pendingBytes(ConnectionId connection, StreamId stream) const noexcept = 0;
    /// Queues one datagram, which may be lost, duplicated, or reordered.
    [[nodiscard]] virtual result::Status sendDatagram(ConnectionId connection, std::span<const std::byte> bytes) = 0;
    /// The owner has let a connection in, so it no longer makes room for others
    /// (`ProviderProfile::newestFirst`).
    virtual void admitted(ConnectionId) noexcept {
    }
    /// Has the bytes of a stream that have not come yet wait with the peer that
    /// sends them, until it is let go again (`held` false): its owner has no room
    /// for more. What has come already is still polled. False where the transport
    /// cannot have a peer wait, and then nothing changes.
    virtual bool hold(ConnectionId, StreamId, bool /*held*/) noexcept {
        return false;
    }
    /// Ends a connection. Both sides see `Closed`; bytes already queued may
    /// still arrive before it.
    virtual void close(ConnectionId connection) noexcept = 0;
    /// Moves up to `maximum` events that have arrived into `into`, oldest
    /// first. Never blocks.
    virtual std::size_t poll(std::vector<Event>& into, std::size_t maximum) = 0;

    [[nodiscard]] virtual ProviderStatistics statistics() const noexcept = 0;
};

} // namespace rawframe::network
