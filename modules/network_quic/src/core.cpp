#include "core.h"

#include "rawframe/base/assert.h"

#include <array>
#include <bit>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

namespace rawframe::network_quic {

using network::CloseReason;
using network::ConnectionId;
using network::Event;
using network::EventKind;
using network::StreamId;

namespace {

/// What `sourceOf` holds of a network's own division, in bits.
constexpr unsigned kInside = 16;

/// Where a connection comes from: an IPv6 address's first 64 bits, a home, of
/// which the first 48 are the most that one customer is given; and an IPv4
/// address whole, which is both.
std::uint64_t sourceOf(const QUIC_ADDR& address) noexcept {
    std::array<std::uint8_t, 8> bytes{};
    if (QuicAddrGetFamily(&address) == QUIC_ADDRESS_FAMILY_INET) {
        std::memcpy(bytes.data(), &address.Ipv4.sin_addr, 4);
    } else {
        std::memcpy(bytes.data(), &address.Ipv6.sin6_addr, bytes.size());
    }
    std::uint64_t source = 0;
    for (const std::uint8_t kByte : bytes) {
        source = (source << 8U) | kByte;
    }
    return source;
}

/// Closes a stream MsQuic has finished with. On a MsQuic thread, inside one of
/// its callbacks, so the close does not wait.
void closeStream(Core& core, Stream* stream) noexcept {
    if (Connection* connection = core.find(stream->connection)) {
        connection->streams.erase(stream->id);
    }
    core.api->StreamClose(stream->handle);
    delete stream;
}

void deliverStreamBytes(Core& core, Connection& connection, const Stream& stream, std::vector<std::byte> bytes) {
    if (!core.fits(connection, bytes.size())) {
        // A reliable stream cannot drop bytes, so the connection ends.
        core.shutDown(connection, CloseReason::QueueExhausted, kQueueExhaustedCode);
        return;
    }
    core.deliver(connection,
                 Event{.kind = EventKind::StreamBytes, .stream = StreamId{stream.id}, .bytes = std::move(bytes)});
}

/// What a browser's stream carried: HTTP/3 this side answers, the session
/// opening or ending, or the owner's bytes.
void arrivedOnWeb(Core& core, Connection& connection, Stream& stream, std::span<const std::byte> bytes, bool finished) {
    WebTransportServer::Arrived arrived = connection.web->receive(stream.id, bytes, finished);
    if (arrived.failure.has_value()) {
        core.shutDown(connection, CloseReason::PeerGone, *arrived.failure);
        return;
    }
    if (!arrived.reply.empty() && !sendOwn(core, connection, stream.handle, arrived.reply)) {
        core.shutDown(connection, CloseReason::PeerGone, kH3NoError);
        return;
    }
    if (arrived.opened) {
        connection.announced = true;
        core.deliver(connection, Event{.kind = EventKind::Accepted, .from = connection.source >> kInside});
    }
    if (!arrived.bytes.empty() && connection.announced) {
        deliverStreamBytes(core, connection, stream, std::move(arrived.bytes));
    }
    if (arrived.closed) {
        core.shutDown(connection, CloseReason::Closed, kH3NoError);
    }
}

/// Opens this side's HTTP/3 control stream and says its SETTINGS. It is a
/// one-way stream of this side's, numbered like the rest.
bool openControlStream(Core& core, Connection& connection) {
    const std::uint64_t kId = (connection.unidirectionalOpened << 2U) | 2U | 1U;
    auto stream = std::make_unique<Stream>(Stream{.core = &core, .connection = connection.id, .id = kId});
    if (QUIC_FAILED(core.api->StreamOpen(
            connection.handle, QUIC_STREAM_OPEN_FLAG_UNIDIRECTIONAL, &streamCallback, stream.get(), &stream->handle))) {
        return false;
    }
    if (QUIC_FAILED(core.api->StreamStart(
            stream->handle, QUIC_STREAM_START_FLAG_IMMEDIATE | QUIC_STREAM_START_FLAG_SHUTDOWN_ON_FAIL))) {
        core.api->StreamClose(stream->handle);
        return false;
    }
    ++connection.unidirectionalOpened;
    Stream* kept = stream.release();
    connection.streams.emplace(kId, kept);
    return sendOwn(core, connection, kept->handle, WebTransportServer::controlStream());
}

/// Why a connection the transport ended ended.
CloseReason transportReason(const QUIC_CONNECTION_EVENT& event) noexcept {
    if (event.SHUTDOWN_INITIATED_BY_TRANSPORT.Status == QUIC_STATUS_CONNECTION_REFUSED ||
        event.SHUTDOWN_INITIATED_BY_TRANSPORT.ErrorCode == kConnectionRefusedError) {
        return CloseReason::Refused;
    }
    if (event.SHUTDOWN_INITIATED_BY_TRANSPORT.Status == QUIC_STATUS_BAD_CERTIFICATE) {
        return CloseReason::Untrusted;
    }
    if (event.SHUTDOWN_INITIATED_BY_TRANSPORT.Status == QUIC_STATUS_CONNECTION_IDLE) {
        return CloseReason::Silent;
    }
    return CloseReason::PeerGone;
}

CloseReason peerReason(QUIC_UINT62 code) noexcept {
    switch (code) {
    case kQueueExhaustedCode:
        return CloseReason::QueueExhausted;
    case kGoneCode:
        return CloseReason::PeerGone;
    case kRefusedCode:
        return CloseReason::Refused;
    default:
        return CloseReason::Closed;
    }
}

/// MsQuic has finished with a connection: every stream is closed, and nothing
/// more arrives on it.
void finishConnection(Core& core, Connection& connection) noexcept {
    while (!connection.streams.empty()) {
        closeStream(core, connection.streams.begin()->second);
    }
    core.api->ConnectionClose(connection.handle);
    connection.handle = nullptr;
    core.end(connection, std::nullopt);
    std::erase(core.leaving, connection.id);
    --core.liveHandles;
    // The owner has yet to read that it ended, if it knew of it.
    if (connection.queuedEvents == 0) {
        core.connections.erase(connection.id);
    }
    core.finished.notify_all();
}

} // namespace

bool Core::makeRoom(std::uint64_t source) noexcept {
    if (holdsMost()) {
        return false;
    }
    if (open < profile.maximumConnections) {
        return true;
    }
    // None waits where the newest does not go first.
    if (waiting.empty()) {
        return false;
    }
    // Who holds the most, the one that asks counted with what it asks for; of
    // two that hold as many, who has the oldest. First by customer, then by home.
    struct Holder {
        std::uint64_t key = 0;
        std::size_t held = 0;
        std::uint64_t oldest = 0;
    };
    const auto kMost = [this, source](unsigned inside, std::optional<std::uint64_t> within) {
        std::optional<Holder> most;
        std::optional<Holder> at;
        const auto kWeigh = [&] {
            if (at.has_value() &&
                (!most.has_value() || at->held > most->held || (at->held == most->held && at->oldest < most->oldest))) {
                most = at;
            }
        };
        for (const auto& [kFrom, ids] : waiting) {
            if (within.has_value() && kFrom >> kInside != *within) {
                continue;
            }
            const std::uint64_t kKey = kFrom >> inside;
            if (!at.has_value() || at->key != kKey) {
                kWeigh();
                at = Holder{.key = kKey, .held = source >> inside == kKey ? 1U : 0U, .oldest = *ids.begin()};
            }
            at->held += ids.size();
            at->oldest = std::min(at->oldest, *ids.begin());
        }
        kWeigh();
        return *most;
    };
    const Holder kHome = kMost(0, kMost(kInside, std::nullopt).key);
    Connection* out = find(kHome.oldest);
    RAWFRAME_ASSERT(out != nullptr, "a waiting connection is one of the open ones");
    shutDown(*out, CloseReason::Refused, kRefusedCode);
    return true;
}

void releaseSending(Core& core, Sending* sending) noexcept {
    if (Connection* connection = core.find(sending->connection)) {
        connection->sendingBytes -= sending->bytes.size();
        if (sending->stream.has_value()) {
            if (const auto kStream = connection->streams.find(*sending->stream); kStream != connection->streams.end()) {
                kStream->second->sendingBytes -= sending->bytes.size();
            }
        }
    }
    core.sendingBytesInAll -= sending->bytes.size();
    delete sending;
}

/// Hands bytes this side sends of its own (HTTP/3's, not the owner's) to
/// MsQuic on `stream`. False if MsQuic refused them.
bool sendOwn(Core& core, Connection& connection, HQUIC stream, std::span<const std::byte> bytes) {
    auto* sending = new Sending{.connection = connection.id};
    const auto* kFirst = reinterpret_cast<const std::uint8_t*>(bytes.data());
    sending->bytes.assign(kFirst, kFirst + bytes.size());
    sending->buffer.Length = static_cast<std::uint32_t>(sending->bytes.size());
    sending->buffer.Buffer = sending->bytes.data();
    connection.sendingBytes += bytes.size();
    core.sendingBytesInAll += bytes.size();
    if (QUIC_FAILED(core.api->StreamSend(stream, &sending->buffer, 1, QUIC_SEND_FLAG_NONE, sending))) {
        releaseSending(core, sending);
        return false;
    }
    return true;
}

QUIC_STATUS streamCallback(HQUIC, void* context, QUIC_STREAM_EVENT* event) noexcept {
    auto* stream = static_cast<Stream*>(context);
    Core& core = *stream->core;
    const std::lock_guard kLock{core.mutex};
    switch (event->Type) {
    case QUIC_STREAM_EVENT_START_COMPLETE:
        // Streams are numbered in the order they start, which is the order
        // openStream started them in.
        RAWFRAME_CHECK(QUIC_FAILED(event->START_COMPLETE.Status) || event->START_COMPLETE.ID == stream->id,
                       "a QUIC stream started with another number than the one handed out");
        break;
    case QUIC_STREAM_EVENT_RECEIVE: {
        Connection* connection = core.find(stream->connection);
        if (connection == nullptr || !connection->open) {
            break;
        }
        auto taken = static_cast<std::size_t>(event->RECEIVE.TotalBufferLength);
        const std::size_t kRoom = stream->held ? 0 : core.roomToReceive(*connection);
        if (core.profile.receivingWaits && kRoom < taken) {
            // Taking less has MsQuic keep the rest, and say nothing more of the
            // stream until it is asked to.
            taken = kRoom;
            event->RECEIVE.TotalBufferLength = taken;
            stream->waits = true;
            if (taken == 0) {
                break;
            }
        }
        std::vector<std::byte> bytes;
        bytes.reserve(taken);
        for (std::uint32_t index = 0; index < event->RECEIVE.BufferCount && bytes.size() < taken; ++index) {
            const QUIC_BUFFER& kBuffer = event->RECEIVE.Buffers[index];
            const auto kBytes = std::as_bytes(std::span{kBuffer.Buffer, kBuffer.Length});
            const auto kWanted = kBytes.first(std::min(kBytes.size(), taken - bytes.size()));
            bytes.insert(bytes.end(), kWanted.begin(), kWanted.end());
        }
        if (connection->web != nullptr) {
            arrivedOnWeb(core, *connection, *stream, bytes, false);
            break;
        }
        deliverStreamBytes(core, *connection, *stream, std::move(bytes));
        break;
    }
    case QUIC_STREAM_EVENT_PEER_SEND_SHUTDOWN: {
        Connection* connection = core.find(stream->connection);
        if (connection != nullptr && connection->open && connection->web != nullptr) {
            arrivedOnWeb(core, *connection, *stream, {}, true);
        }
        break;
    }
    case QUIC_STREAM_EVENT_SEND_COMPLETE:
        releaseSending(core, static_cast<Sending*>(event->SEND_COMPLETE.ClientContext));
        break;
    case QUIC_STREAM_EVENT_SHUTDOWN_COMPLETE:
        closeStream(core, stream);
        break;
    default:
        break;
    }
    return QUIC_STATUS_SUCCESS;
}

/// What MsQuic holds of a stream that waits, as much as the queue does: a power
/// of two, as it asks.
std::uint32_t streamWindow(const network::ProviderProfile& profile) noexcept {
    return std::bit_floor(static_cast<std::uint32_t>(
        std::clamp<std::size_t>(profile.maximumQueuedBytes, std::size_t{64} << 10U, std::size_t{16} << 20U)));
}

QUIC_STATUS connectionCallback(HQUIC, void* context, QUIC_CONNECTION_EVENT* event) noexcept {
    auto* connection = static_cast<Connection*>(context);
    Core& core = *connection->core;
    const std::lock_guard kLock{core.mutex};
    switch (event->Type) {
    case QUIC_CONNECTION_EVENT_CONNECTED: {
        // MsQuic says whether datagrams may be sent only some packets after
        // the handshake; asked now, a datagram sent at once is not
        // dropped. The path's limit follows with its first state change.
        std::uint8_t sendEnabled = 0;
        std::uint32_t length = sizeof(sendEnabled);
        if (!connection->datagramsEnabled &&
            QUIC_SUCCEEDED(
                core.api->GetParam(connection->handle, QUIC_PARAM_CONN_DATAGRAM_SEND_ENABLED, &length, &sendEnabled)) &&
            sendEnabled != 0) {
            connection->datagramsEnabled = true;
            connection->datagramLimit = core.profile.maximumDatagram;
        }
        if (core.profile.receivingWaits) {
            // MsQuic doubles the window of a stream that is read fast while it is
            // smaller than its connection's, and then one that waits could take all
            // of it. What the connection has granted by now stays.
            QUIC_SETTINGS settings{};
            settings.ConnFlowControlWindow = streamWindow(core.profile);
            settings.IsSet.ConnFlowControlWindow = 1;
            if (QUIC_FAILED(
                    core.api->SetParam(connection->handle, QUIC_PARAM_CONN_SETTINGS, sizeof(settings), &settings))) {
                core.shutDown(*connection, CloseReason::PeerGone, 0);
                break;
            }
        }
        if (connection->open && !connection->connector &&
            std::string_view{reinterpret_cast<const char*>(event->CONNECTED.NegotiatedAlpn),
                             event->CONNECTED.NegotiatedAlpnLength} == kH3Alpn) {
            // A browser: announced once its session opens, not before.
            connection->web = std::make_unique<WebTransportServer>();
            if (!openControlStream(core, *connection)) {
                core.shutDown(*connection, CloseReason::PeerGone, kH3NoError);
            }
        } else if (connection->open) {
            connection->announced = true;
            core.deliver(*connection,
                         Event{.kind = connection->connector ? EventKind::Connected : EventKind::Accepted,
                               .from = connection->source >> kInside});
        }
        break;
    }
    case QUIC_CONNECTION_EVENT_PEER_CERTIFICATE_RECEIVED: {
        // Portable certificates: the DER bytes, which the pin is the SHA-256 of.
        const auto* certificate = static_cast<const QUIC_BUFFER*>(event->PEER_CERTIFICATE_RECEIVED.Certificate);
        const bool kPinned =
            certificate != nullptr && certificate->Length != 0 && core.settings->pin.has_value() &&
            base::sha256(std::as_bytes(std::span{certificate->Buffer, certificate->Length})) == *core.settings->pin;
        if (!kPinned) {
            connection->noteReason(CloseReason::Untrusted);
            return QUIC_STATUS_BAD_CERTIFICATE;
        }
        break;
    }
    case QUIC_CONNECTION_EVENT_SHUTDOWN_INITIATED_BY_TRANSPORT:
        connection->noteReason(transportReason(*event));
        core.end(*connection, std::nullopt);
        break;
    case QUIC_CONNECTION_EVENT_SHUTDOWN_INITIATED_BY_PEER:
        connection->noteReason(peerReason(event->SHUTDOWN_INITIATED_BY_PEER.ErrorCode));
        core.end(*connection, std::nullopt);
        break;
    case QUIC_CONNECTION_EVENT_SHUTDOWN_COMPLETE:
        finishConnection(core, *connection);
        break;
    case QUIC_CONNECTION_EVENT_PEER_STREAM_STARTED: {
        auto* stream =
            new Stream{.core = &core, .connection = connection->id, .handle = event->PEER_STREAM_STARTED.Stream};
        std::uint32_t length = sizeof(stream->id);
        QUIC_UINT62 id = 0;
        if (QUIC_FAILED(core.api->GetParam(stream->handle, QUIC_PARAM_STREAM_ID, &length, &id))) {
            delete stream;
            return QUIC_STATUS_INTERNAL_ERROR;
        }
        stream->id = id;
        connection->streams.emplace(stream->id, stream);
        core.api->SetCallbackHandler(stream->handle, reinterpret_cast<void*>(&streamCallback), stream);
        break;
    }
    case QUIC_CONNECTION_EVENT_DATAGRAM_STATE_CHANGED:
        connection->datagramsEnabled = event->DATAGRAM_STATE_CHANGED.SendEnabled != 0;
        connection->datagramLimit = event->DATAGRAM_STATE_CHANGED.MaxSendLength;
        break;
    case QUIC_CONNECTION_EVENT_DATAGRAM_RECEIVED: {
        const QUIC_BUFFER& kBuffer = *event->DATAGRAM_RECEIVED.Buffer;
        std::optional<std::span<const std::byte>> payload = std::as_bytes(std::span{kBuffer.Buffer, kBuffer.Length});
        if (connection->web != nullptr) {
            // A browser's datagram names its session first.
            payload = connection->web->datagram(*payload);
        }
        if (!connection->open || !connection->announced || !payload || !core.fits(*connection, payload->size())) {
            ++core.statistics.datagramsDropped;
            break;
        }
        core.deliver(*connection, Event{.kind = EventKind::Datagram, .bytes = {payload->begin(), payload->end()}});
        break;
    }
    case QUIC_CONNECTION_EVENT_DATAGRAM_SEND_STATE_CHANGED: {
        const QUIC_DATAGRAM_SEND_STATE kState = event->DATAGRAM_SEND_STATE_CHANGED.State;
        if (QUIC_DATAGRAM_SEND_STATE_IS_FINAL(kState)) {
            if (kState == QUIC_DATAGRAM_SEND_LOST_DISCARDED || kState == QUIC_DATAGRAM_SEND_CANCELED) {
                ++core.statistics.datagramsDropped;
            }
            releaseSending(core, static_cast<Sending*>(event->DATAGRAM_SEND_STATE_CHANGED.ClientContext));
        }
        break;
    }
    default:
        break;
    }
    return QUIC_STATUS_SUCCESS;
}

QUIC_STATUS listenerCallback(HQUIC, void* context, QUIC_LISTENER_EVENT* event) noexcept {
    if (event->Type != QUIC_LISTENER_EVENT_NEW_CONNECTION) {
        return QUIC_STATUS_SUCCESS;
    }
    Core& core = *static_cast<Core*>(context);
    const std::lock_guard kLock{core.mutex};
    // Refusing here sends CONNECTION_REFUSED, which the connector hears as
    // `Refused` before it was ever connected.
    const std::uint64_t kSource = sourceOf(*event->NEW_CONNECTION.Info->RemoteAddress);
    if (core.stopping || !core.makeRoom(kSource)) {
        return QUIC_STATUS_CONNECTION_REFUSED;
    }
    const HQUIC kHandle = event->NEW_CONNECTION.Connection;
    const QUIC_STATUS kStatus = core.api->ConnectionSetConfiguration(kHandle, core.serverConfiguration);
    if (QUIC_FAILED(kStatus)) {
        // MsQuic closes a connection its listener did not take, and with no
        // handler set, nothing about it reaches this provider.
        return kStatus;
    }
    auto connection = std::make_unique<Connection>();
    connection->core = &core;
    connection->id = core.nextConnection++;
    connection->handle = kHandle;
    connection->source = kSource;
    if (core.profile.newestFirst) {
        core.waiting[kSource].insert(connection->id);
    }
    core.api->SetCallbackHandler(kHandle, reinterpret_cast<void*>(&connectionCallback), connection.get());
    ++core.liveHandles;
    ++core.open;
    core.connections.emplace(connection->id, std::move(connection));
    return QUIC_STATUS_SUCCESS;
}

/// The provider's application protocol as its ALPN, and HTTP/3's after it
/// where a server accepts browsers.
std::array<QUIC_BUFFER, 2> alpnsFor(std::string_view application, bool browsers) noexcept {
    const auto kBuffer = [](std::string_view alpn) {
        return QUIC_BUFFER{static_cast<std::uint32_t>(alpn.size()),
                           reinterpret_cast<std::uint8_t*>(const_cast<char*>(alpn.data()))};
    };
    return {kBuffer(application), browsers ? kBuffer(kH3Alpn) : QUIC_BUFFER{}};
}

/// A configuration: ALPN, the settings a profile implies, and credentials.
HQUIC openConfiguration(const QUIC_API_TABLE& api,
                        HQUIC registration,
                        const QuicSettings& settings,
                        const network::ProviderProfile& profile,
                        const QUIC_CREDENTIAL_CONFIG& credential,
                        bool browsers) {
    QUIC_SETTINGS quic{};
    quic.IdleTimeoutMs = static_cast<std::uint64_t>(settings.idleTimeout.nanoseconds / 1'000'000);
    quic.IsSet.IdleTimeoutMs = 1;
    quic.KeepAliveIntervalMs = static_cast<std::uint32_t>(settings.keepAlive.nanoseconds / 1'000'000);
    quic.IsSet.KeepAliveIntervalMs = 1;
    const auto kStreams =
        static_cast<std::uint16_t>(std::min<std::size_t>(profile.maximumStreamsPerConnection, 65'535));
    quic.PeerBidiStreamCount = kStreams;
    quic.IsSet.PeerBidiStreamCount = 1;
    quic.PeerUnidiStreamCount =
        static_cast<std::uint16_t>(browsers ? std::min(kStreams + kH3PeerStreams, 65'535) : kStreams);
    quic.IsSet.PeerUnidiStreamCount = 1;
    if ((static_cast<unsigned>(credential.Flags) & static_cast<unsigned>(QUIC_CREDENTIAL_FLAG_CLIENT)) != 0) {
        // A client waits as long as MsQuic would have it; a server does not (askForProof).
        quic.HandshakeIdleTimeoutMs = 10'000;
        quic.IsSet.HandshakeIdleTimeoutMs = 1;
    }
    quic.DatagramReceiveEnabled = 1;
    quic.IsSet.DatagramReceiveEnabled = 1;
    if (profile.receivingWaits) {
        // Some more of the connection than of a stream, or one that waits would
        // stop all others.
        const std::uint32_t kStream = streamWindow(profile);
        quic.ConnFlowControlWindow = kStream + (std::uint32_t{64} << 10U);
        quic.IsSet.ConnFlowControlWindow = 1;
        quic.StreamRecvWindowBidiLocalDefault = kStream;
        quic.IsSet.StreamRecvWindowBidiLocalDefault = 1;
        quic.StreamRecvWindowBidiRemoteDefault = kStream;
        quic.IsSet.StreamRecvWindowBidiRemoteDefault = 1;
        quic.StreamRecvWindowUnidiDefault = kStream;
        quic.IsSet.StreamRecvWindowUnidiDefault = 1;
    }
    // A send is released once the peer has acknowledged it, not once MsQuic has
    // copied it: `pendingBytes` says what the peer has not received, which a
    // session's event bounds and a link's last records rely on.
    quic.SendBufferingEnabled = 0;
    quic.IsSet.SendBufferingEnabled = 1;
    // No resumption means no 0-RTT: nothing is accepted before a handshake.
    quic.ServerResumptionLevel = QUIC_SERVER_NO_RESUME;
    quic.IsSet.ServerResumptionLevel = 1;

    const std::array<QUIC_BUFFER, 2> kAlpns = alpnsFor(profile.application, browsers);
    HQUIC configuration = nullptr;
    if (QUIC_FAILED(api.ConfigurationOpen(
            registration, kAlpns.data(), browsers ? 2U : 1U, &quic, sizeof(quic), nullptr, &configuration))) {
        return nullptr;
    }
    if (QUIC_FAILED(api.ConfigurationLoadCredential(configuration, &credential))) {
        api.ConfigurationClose(configuration);
        return nullptr;
    }
    return configuration;
}

} // namespace rawframe::network_quic
