#include "rawframe/network/admission.h"

#include "rawframe/base/sha256.h"
#include "rawframe/network/errors.h"

#include <cstdint>
#include <limits>

namespace rawframe::network {

namespace {

std::unexpected<result::Error> malformed(std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kNetworkDomain, code(NetworkError::Malformed), why);
}

result::Status writeFingerprint(Writer& writer, const Fingerprint& fingerprint) {
    return writer.bytes(fingerprint.bytes);
}

result::Status readFixed(Reader& reader, std::span<std::byte> into) {
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, reader.bytes(into.size()));
    std::copy(kBytes.begin(), kBytes.end(), into.begin());
    return {};
}

result::Status writeCompatibility(Writer& writer, const Compatibility& compatibility) {
    for (const Fingerprint* fingerprint : {&compatibility.protocol,
                                           &compatibility.game,
                                           &compatibility.package,
                                           &compatibility.schema,
                                           &compatibility.profile}) {
        RAWFRAME_TRY(writeFingerprint(writer, *fingerprint));
    }
    return {};
}

result::Result<Compatibility> readCompatibility(Reader& reader) {
    Compatibility compatibility;
    for (Fingerprint* fingerprint : {&compatibility.protocol,
                                     &compatibility.game,
                                     &compatibility.package,
                                     &compatibility.schema,
                                     &compatibility.profile}) {
        RAWFRAME_TRY(readFixed(reader, fingerprint->bytes));
    }
    return compatibility;
}

/// A length-prefixed run of at most `maximum` bytes.
result::Status writeBounded(Writer& writer, std::span<const std::byte> bytes) {
    RAWFRAME_TRY(writer.varint(bytes.size()));
    return writer.bytes(bytes);
}

result::Result<std::vector<std::byte>> readBounded(Reader& reader, std::size_t maximum) {
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kLength, reader.varintAtMost(maximum));
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, reader.bytes(kLength));
    return std::vector<std::byte>{kBytes.begin(), kBytes.end()};
}

result::Status finished(const Reader& reader) {
    if (reader.remaining() != 0) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kNetworkDomain,
                            code(NetworkError::TrailingBytes),
                            "an admission payload continues past its last field");
    }
    return {};
}

} // namespace

// Chosen again when a state record came to say that a component is gone.
Fingerprint protocolFingerprint() noexcept {
    constexpr std::array<unsigned char, 32> kBytes = {0x4e, 0x94, 0x64, 0x09, 0xbb, 0x07, 0x0c, 0x95, 0xd6, 0x75, 0xc0,
                                                      0x45, 0x13, 0x9f, 0xa5, 0xa8, 0x1a, 0xc2, 0xed, 0xe9, 0xff, 0x8f,
                                                      0xc9, 0x11, 0xd2, 0x12, 0xb7, 0xe9, 0xaf, 0x6e, 0xed, 0x53};
    Fingerprint fingerprint;
    for (std::size_t index = 0; index < kBytes.size(); ++index) {
        fingerprint.bytes[index] = static_cast<std::byte>(kBytes[index]);
    }
    return fingerprint;
}

std::string_view engineVersion() noexcept {
    return RAWFRAME_ENGINE_VERSION;
}

Fingerprint engineFingerprint(std::string_view version) noexcept {
    base::Sha256 hasher;
    hasher.update("rawframe.engine ");
    hasher.update(version);
    return {.bytes = hasher.finish()};
}

result::Status encodeHello(Writer& writer, const Hello& hello) {
    if (hello.requestedSession.size() > kMaximumSessionBytes ||
        hello.ticket.size() > kOwnPlayerBytes + kMaximumTicketBytes) {
        return malformed("a hello's session or ticket is over its bound");
    }
    RAWFRAME_TRY(writer.varint(hello.generation));
    RAWFRAME_TRY(writeCompatibility(writer, hello.compatibility));
    RAWFRAME_TRY(writer.varint(hello.requiredFeatures));
    RAWFRAME_TRY(writer.varint(hello.availableFeatures));
    RAWFRAME_TRY(writeBounded(writer, hello.requestedSession));
    RAWFRAME_TRY(writeBounded(writer, hello.ticket));
    RAWFRAME_TRY(writer.bytes(hello.nonce));
    RAWFRAME_TRY(writer.varint(hello.maximumDatagram));
    return writer.varint(hello.maximumFrame);
}

result::Result<Hello> decodeHello(std::span<const std::byte> payload) {
    Reader reader{payload};
    Hello hello;
    RAWFRAME_TRY_ASSIGN(hello.generation, reader.varint());
    RAWFRAME_TRY_ASSIGN(hello.compatibility, readCompatibility(reader));
    RAWFRAME_TRY_ASSIGN(hello.requiredFeatures, reader.varint());
    RAWFRAME_TRY_ASSIGN(hello.availableFeatures, reader.varint());
    RAWFRAME_TRY_ASSIGN(hello.requestedSession, readBounded(reader, kMaximumSessionBytes));
    RAWFRAME_TRY_ASSIGN(hello.ticket, readBounded(reader, kOwnPlayerBytes + kMaximumTicketBytes));
    RAWFRAME_TRY(readFixed(reader, hello.nonce));
    RAWFRAME_TRY_ASSIGN(hello.maximumDatagram, reader.varint());
    RAWFRAME_TRY_ASSIGN(hello.maximumFrame, reader.varint());
    RAWFRAME_TRY(finished(reader));
    return hello;
}

result::Status encodeAccept(Writer& writer, const Accept& accept) {
    if (accept.session.size() > kMaximumSessionBytes) {
        return malformed("an accept's session is over its bound");
    }
    RAWFRAME_TRY(writeCompatibility(writer, accept.compatibility));
    RAWFRAME_TRY(writer.varint(accept.features));
    RAWFRAME_TRY(writeBounded(writer, accept.session));
    for (const std::uint64_t kValue : {accept.connection,
                                       accept.connectionEpoch,
                                       accept.inputEpoch,
                                       accept.replicationEpoch,
                                       accept.tickRateTicks,
                                       accept.tickRateSeconds,
                                       accept.tickOrigin,
                                       accept.maximumDatagram,
                                       accept.maximumFrame}) {
        RAWFRAME_TRY(writer.varint(kValue));
    }
    return writer.bytes(accept.nonce);
}

result::Result<Accept> decodeAccept(std::span<const std::byte> payload) {
    Reader reader{payload};
    Accept accept;
    RAWFRAME_TRY_ASSIGN(accept.compatibility, readCompatibility(reader));
    RAWFRAME_TRY_ASSIGN(accept.features, reader.varint());
    RAWFRAME_TRY_ASSIGN(accept.session, readBounded(reader, kMaximumSessionBytes));
    for (std::uint64_t* value : {&accept.connection,
                                 &accept.connectionEpoch,
                                 &accept.inputEpoch,
                                 &accept.replicationEpoch,
                                 &accept.tickRateTicks,
                                 &accept.tickRateSeconds,
                                 &accept.tickOrigin,
                                 &accept.maximumDatagram,
                                 &accept.maximumFrame}) {
        RAWFRAME_TRY_ASSIGN(*value, reader.varint());
    }
    RAWFRAME_TRY(readFixed(reader, accept.nonce));
    RAWFRAME_TRY(finished(reader));
    if (accept.inputEpoch == 0 || accept.replicationEpoch == 0 || accept.connectionEpoch == 0 ||
        accept.tickRateTicks == 0 || accept.tickRateSeconds == 0) {
        return malformed("an accept's epochs and tick rate are nonzero");
    }
    // A World's tick rate is two 32-bit parts (world::TickRate): a server
    // telling a larger one is hostile, and a client's arithmetic on it
    // could wrap to a division by nought.
    if (accept.tickRateTicks > std::numeric_limits<std::uint32_t>::max() ||
        accept.tickRateSeconds > std::numeric_limits<std::uint32_t>::max()) {
        return malformed("an accept's tick rate is a World's, two 32-bit parts");
    }
    return accept;
}

result::Status encodeReject(Writer& writer, const Reject& reject) {
    if (reject.message.size() > kMaximumRejectText) {
        return malformed("a reject's message is over its bound");
    }
    RAWFRAME_TRY(writer.varint(static_cast<std::uint64_t>(reject.reason)));
    RAWFRAME_TRY(writer.varint(reject.message.size()));
    return writer.bytes(std::as_bytes(std::span{reject.message}));
}

result::Result<Reject> decodeReject(std::span<const std::byte> payload) {
    Reader reader{payload};
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kReason, reader.varint());
    if (kReason == 0 || kReason > kLastRejectReason) {
        return malformed("a reject gives no reason this generation knows");
    }
    RAWFRAME_TRY_ASSIGN(const std::vector<std::byte> kText, readBounded(reader, kMaximumRejectText));
    RAWFRAME_TRY(finished(reader));
    Reject reject{.reason = static_cast<RejectReason>(kReason), .message = {}};
    for (const std::byte kByte : kText) {
        reject.message.push_back(static_cast<char>(kByte));
    }
    return reject;
}

std::optional<RejectReason>
compare(const Hello& hello, const Compatibility& expected, std::uint64_t serverFeatures) noexcept {
    if (hello.generation != kProtocolGeneration || hello.compatibility.protocol != expected.protocol) {
        return RejectReason::ProtocolMismatch;
    }
    // Before the game: another engine's cook makes other content of the same
    // game, and the engine is what to update.
    if (hello.compatibility.profile != expected.profile) {
        return RejectReason::ProfileMismatch;
    }
    if (hello.compatibility.game != expected.game) {
        return RejectReason::GameMismatch;
    }
    if (hello.compatibility.package != expected.package) {
        return RejectReason::PackageMismatch;
    }
    if (hello.compatibility.schema != expected.schema) {
        return RejectReason::SchemaMismatch;
    }
    if ((hello.requiredFeatures & ~serverFeatures) != 0) {
        return RejectReason::FeatureMissing;
    }
    return std::nullopt;
}

} // namespace rawframe::network
