#pragma once

// The MsQuic side of the QUIC provider: one provider's state, which MsQuic's
// threads reach through callback contexts, and the callbacks themselves.
// Split from the provider's own calls (quic.cpp) along that seam.

#include "rawframe/base/assert.h"
#include "rawframe/base/threads.h"
#include "rawframe/network/provider.h"
#include "rawframe/network_quic/quic.h"
#include "webtransport.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
// The global execution configuration is a preview feature of the
// MsQuic this engine pins; the library takes it whatever the header shows.
#define QUIC_API_ENABLE_PREVIEW_FEATURES 1
#include <msquic.h>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::network_quic {

// Application error codes on the wire: why this side ended a connection.
constexpr QUIC_UINT62 kClosedCode = 0;
constexpr QUIC_UINT62 kQueueExhaustedCode = 1;
constexpr QUIC_UINT62 kGoneCode = 2;
constexpr QUIC_UINT62 kRefusedCode = 3;

// The transport error a server sends when its listener refuses (RFC 9000).
constexpr QUIC_UINT62 kConnectionRefusedError = 0x2;

// A browser's connection: HTTP/3, carrying WebTransport.
constexpr std::string_view kH3Alpn = "h3";
// The streams an HTTP/3 peer opens besides its WebTransport ones: its
// control stream and QPACK's two.
constexpr std::uint16_t kH3PeerStreams = 3;

struct Core;

/// One contract stream: a MsQuic stream and the QUIC number both sides know
/// it by.
struct Stream {
    Core* core = nullptr;
    std::uint64_t connection = 0;
    HQUIC handle = nullptr;
    std::uint64_t id = 0;
    /// The owner's bytes handed to MsQuic on it and not yet released, which
    /// MsQuic does once the peer acknowledges them.
    std::size_t sendingBytes = 0;
    /// Whether MsQuic holds bytes that came on it until there is room
    /// (`ProviderProfile::receivingWaits`).
    bool waits = false;
    /// The owner takes no more of it for now (`Provider::hold`).
    bool held = false;
};

/// Bytes MsQuic reads until it says it is done with them.
struct Sending {
    QUIC_BUFFER buffer{};
    std::vector<std::uint8_t> bytes;
    std::uint64_t connection = 0;
    /// The owner's stream they were sent on; none for this side's own
    /// (HTTP/3's) bytes.
    std::optional<std::uint64_t> stream;
};

struct Connection {
    Core* core = nullptr;
    std::uint64_t id = 0;
    /// Null once MsQuic has finished with it.
    HQUIC handle = nullptr;
    bool connector = false;
    /// The owner was told it is ready (`Connected` or `Accepted`).
    bool announced = false;
    /// The owner may still use it: no close asked for, no shutdown begun.
    bool open = true;
    /// Where a listener took it from (sourceOf).
    std::uint64_t source = 0;
    network::CloseReason reason = network::CloseReason::Closed;
    bool reasonKnown = false;
    std::uint64_t bidirectionalOpened = 0;
    std::uint64_t unidirectionalOpened = 0;
    std::map<std::uint64_t, Stream*> streams;
    std::size_t queuedEvents = 0;
    std::size_t queuedBytes = 0;
    /// Bytes handed to MsQuic and not yet released by it.
    std::size_t sendingBytes = 0;
    bool datagramsEnabled = false;
    std::size_t datagramLimit = 0;
    /// A browser's connection: its HTTP/3 and WebTransport, which it is
    /// announced only once it opens a session through.
    std::unique_ptr<WebTransportServer> web;

    void noteReason(network::CloseReason why) noexcept {
        if (!reasonKnown) {
            reason = why;
            reasonKnown = true;
        }
    }
};

/// One provider's state, shared with MsQuic's threads through callback
/// contexts. Every field is guarded by `mutex`. Only MsQuic calls that return
/// without waiting for a MsQuic thread are made while holding it; closing a
/// handle from outside a callback waits, so it happens after unlocking.
struct Core {
    const QUIC_API_TABLE* api = nullptr;
    HQUIC registration = nullptr;
    const QuicSettings* settings = nullptr;
    network::ProviderProfile profile;
    HQUIC serverConfiguration = nullptr;
    HQUIC clientConfiguration = nullptr;

    Core() = default;
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;
    /// Once MsQuic holds none of its connections any more.
    ~Core() {
        for (HQUIC each : {serverConfiguration, clientConfiguration}) {
            if (each != nullptr) {
                api->ConfigurationClose(each);
            }
        }
    }

    base::Mutex mutex;
    base::Condition finished;
    HQUIC listener = nullptr;
    bool stopping = false;
    std::uint64_t nextConnection = 1;
    std::map<std::uint64_t, std::unique_ptr<Connection>> connections;
    /// With `newestFirst`, the open connections that are not admitted, oldest
    /// first, by where they came from.
    std::map<std::uint64_t, std::set<std::uint64_t>> waiting;
    /// Connections MsQuic still holds a handle for, and those of them that are
    /// open.
    std::size_t liveHandles = 0;
    std::size_t open = 0;
    /// Those that have ended and that MsQuic holds until their peer has heard of
    /// it, oldest first.
    std::deque<std::uint64_t> leaving;
    std::deque<network::Event> inbound;
    network::ProviderStatistics statistics;
    /// Across every connection: bytes of events waiting, and bytes handed to
    /// MsQuic and not yet released.
    std::size_t queuedBytesInAll = 0;
    std::size_t sendingBytesInAll = 0;

    /// Whether MsQuic holds so many that one more has to wait: those that are
    /// open, those that leave (`end`), and a few that are being let go.
    [[nodiscard]] bool holdsMost() const noexcept {
        return liveHandles >= 2 * profile.maximumConnections + 16;
    }

    [[nodiscard]] bool fits(const Connection& connection, std::size_t bytes) const noexcept {
        return connection.queuedEvents + 1 <= profile.maximumQueuedEvents &&
               connection.queuedBytes + bytes <= profile.maximumQueuedBytes &&
               queuedBytesInAll + bytes <= settings->maximumQueuedBytesInAll;
    }

    /// How many bytes of one more event the queue takes now.
    [[nodiscard]] std::size_t roomToReceive(const Connection& connection) const noexcept {
        if (connection.queuedEvents + 1 > profile.maximumQueuedEvents) {
            return 0;
        }
        return std::min(profile.maximumQueuedBytes - std::min(profile.maximumQueuedBytes, connection.queuedBytes),
                        settings->maximumQueuedBytesInAll -
                            std::min(settings->maximumQueuedBytesInAll, queuedBytesInAll));
    }

    /// Whether `bytes` more may be handed to MsQuic for `connection`.
    [[nodiscard]] bool roomToSend(const Connection& connection, std::size_t bytes) const noexcept {
        return connection.sendingBytes + bytes <= settings->maximumSendingBytes &&
               sendingBytesInAll + bytes <= settings->maximumSendingBytesInAll;
    }

    void deliver(Connection& connection, network::Event event) {
        connection.queuedEvents += 1;
        connection.queuedBytes += event.bytes.size();
        queuedBytesInAll += event.bytes.size();
        event.connection = network::ConnectionId{connection.id};
        inbound.push_back(std::move(event));
    }

    /// Ends a connection: the peer hears `code`, the owner `why`.
    void shutDown(Connection& connection, network::CloseReason why, QUIC_UINT62 code) noexcept {
        // A browser hears HTTP/3's codes; Rawframe's own mean nothing to it.
        if (connection.web != nullptr && code < kH3NoError) {
            code = kH3NoError;
        }
        connection.noteReason(why);
        end(connection, code);
    }

    /// The end of a connection, by whichever side: its place is free and the owner
    /// is told, both at once, so the two count the same. MsQuic goes on holding it
    /// until its peer has heard of the end (`code`, where this side ends it), for
    /// as long as what that peer says of its way here has it wait. So that nobody
    /// fills the server with those, the oldest go without a word where there are
    /// more than places, and one never admitted where there are half as many.
    void end(Connection& connection, std::optional<QUIC_UINT62> code) {
        if (!connection.open) {
            return;
        }
        connection.open = false;
        --open;
        const bool kNeverIn = settle(connection);
        if (connection.announced || connection.connector) {
            deliver(connection, network::Event{.kind = network::EventKind::Closed, .reason = connection.reason});
        }
        if (connection.handle == nullptr) {
            return;
        }
        if (kNeverIn && leaving.size() >= profile.maximumConnections / 2) {
            api->ConnectionShutdown(connection.handle, QUIC_CONNECTION_SHUTDOWN_FLAG_SILENT, code.value_or(0));
            return;
        }
        if (code.has_value()) {
            api->ConnectionShutdown(connection.handle, QUIC_CONNECTION_SHUTDOWN_FLAG_NONE, *code);
        }
        leaving.push_back(connection.id);
        if (leaving.size() > profile.maximumConnections) {
            const Connection* oldest = find(leaving.front());
            leaving.pop_front();
            RAWFRAME_ASSERT(oldest != nullptr && oldest->handle != nullptr, "MsQuic holds each that is leaving");
            api->ConnectionShutdown(oldest->handle, QUIC_CONNECTION_SHUTDOWN_FLAG_SILENT, 0);
        }
    }

    /// Takes a connection out of those that make room for others, if it is one.
    bool settle(const Connection& connection) noexcept {
        const auto kFound = waiting.find(connection.source);
        if (kFound == waiting.end() || kFound->second.erase(connection.id) == 0) {
            return false;
        }
        if (kFound->second.empty()) {
            waiting.erase(kFound);
        }
        return true;
    }

    /// Whether one more connection from `source` finds a place, as
    /// `ProviderProfile::newestFirst` says.
    bool makeRoom(std::uint64_t source) noexcept;

    Connection* find(std::uint64_t id) noexcept {
        const auto kFound = connections.find(id);
        return kFound == connections.end() ? nullptr : kFound->second.get();
    }
};

/// Releases bytes MsQuic has finished sending.
void releaseSending(Core& core, Sending* sending) noexcept;

/// Hands bytes this side sends of its own (HTTP/3's, not the owner's) to
/// MsQuic on `stream`. False if MsQuic refused them.
bool sendOwn(Core& core, Connection& connection, HQUIC stream, std::span<const std::byte> bytes);

QUIC_STATUS streamCallback(HQUIC handle, void* context, QUIC_STREAM_EVENT* event) noexcept;
QUIC_STATUS connectionCallback(HQUIC handle, void* context, QUIC_CONNECTION_EVENT* event) noexcept;
QUIC_STATUS listenerCallback(HQUIC handle, void* context, QUIC_LISTENER_EVENT* event) noexcept;

/// The provider's application protocol as its ALPN, and HTTP/3's after it
/// where a server accepts browsers.
std::array<QUIC_BUFFER, 2> alpnsFor(std::string_view application, bool browsers) noexcept;

/// A configuration: ALPN, the settings a profile implies, and credentials.
HQUIC openConfiguration(const QUIC_API_TABLE& api,
                        HQUIC registration,
                        const QuicSettings& settings,
                        const network::ProviderProfile& profile,
                        const QUIC_CREDENTIAL_CONFIG& credential,
                        bool browsers);

} // namespace rawframe::network_quic
