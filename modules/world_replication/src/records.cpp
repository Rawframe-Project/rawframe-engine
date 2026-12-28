#include "rawframe/world_replication/records.h"

#include "rawframe/world_replication/errors.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace rawframe::world_replication {

namespace {

std::unexpected<result::Error> malformed(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kReplicationDomain, code(ReplicationError::Malformed), why);
}

/// How many things a record can say of a component.
constexpr std::uint64_t kSaid = 3;

/// The number a record's head names its component and what it says by.
std::uint64_t rowOf(const StateRecordHead& head, std::size_t componentCount) noexcept {
    return head.component + (componentCount * (static_cast<std::uint64_t>(head.says) + (head.waited > 0 ? kSaid : 0)));
}

result::Result<NetEntityId> readEntity(network::Reader& reader) {
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kValue, reader.varintAtMost(std::numeric_limits<std::uint32_t>::max()));
    if (kValue == 0) {
        return malformed("net entity zero names nothing");
    }
    return NetEntityId{static_cast<std::uint32_t>(kValue)};
}

} // namespace

result::Status encodeMappingDeclaration(network::Writer& writer, const MappingDeclaration& declaration) {
    RAWFRAME_TRY(writer.varint(declaration.replicationEpoch));
    RAWFRAME_TRY(writer.varint(declaration.run.first.value));
    RAWFRAME_TRY(writer.varint(declaration.run.count));
    return writer.varint(declaration.ownedFirst ? 1 : 0);
}

result::Result<MappingDeclaration> decodeMappingDeclaration(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    MappingDeclaration declaration;
    RAWFRAME_TRY_ASSIGN(declaration.replicationEpoch, reader.varint());
    RAWFRAME_TRY_ASSIGN(declaration.run.first, readEntity(reader));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kCount, reader.varintAtMost(std::numeric_limits<std::uint32_t>::max()));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kOwned, reader.varintAtMost(1));
    declaration.run.count = static_cast<std::uint32_t>(kCount);
    declaration.ownedFirst = kOwned == 1;
    if (declaration.replicationEpoch == 0 || kCount == 0 || reader.remaining() != 0) {
        return malformed("a mapping declaration has a zero epoch or count, or bytes past its end");
    }
    // Its last ID is an ID too.
    if (declaration.run.first.value - 1 + kCount > std::numeric_limits<std::uint32_t>::max()) {
        return malformed("a mapping declaration runs past the last ID");
    }
    return declaration;
}

result::Status encodeMappingRetirement(network::Writer& writer, const MappingRetirement& retirement) {
    RAWFRAME_TRY(writer.varint(retirement.replicationEpoch));
    std::uint64_t after = 0;
    for (const MappingRun& kRun : retirement.runs) {
        RAWFRAME_TRY(writer.varint(kRun.first.value - after));
        RAWFRAME_TRY(writer.varint(kRun.count));
        after = std::uint64_t{kRun.first.value} + kRun.count;
    }
    return {};
}

result::Result<MappingRetirement> decodeMappingRetirement(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    MappingRetirement retirement;
    RAWFRAME_TRY_ASSIGN(retirement.replicationEpoch, reader.varint());
    if (retirement.replicationEpoch == 0) {
        return malformed("a mapping retirement has a zero epoch");
    }
    // Where the run before ended, one past its last ID: zero before the
    // first, so the first gap is the first ID, never zero.
    std::uint64_t after = 0;
    while (reader.remaining() != 0) {
        // A run that ends at the last ID is the last run: past it, the
        // bounds below would wrap and name a small ID again.
        if (after > std::numeric_limits<std::uint32_t>::max()) {
            return malformed("a retired run follows one that ends at the last ID");
        }
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kGap, reader.varint());
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kCount, reader.varint());
        if (kGap == 0 || kCount == 0) {
            return malformed("a retired run touches the one before it, or is empty");
        }
        if (kGap > std::numeric_limits<std::uint32_t>::max() - after ||
            kCount - 1 > std::numeric_limits<std::uint32_t>::max() - (after + kGap)) {
            return malformed("a retired run runs past the last ID");
        }
        retirement.runs.push_back(MappingRun{.first = NetEntityId{static_cast<std::uint32_t>(after + kGap)},
                                             .count = static_cast<std::uint32_t>(kCount)});
        after += kGap + kCount;
    }
    if (retirement.runs.empty()) {
        return malformed("a mapping retirement retires nothing");
    }
    return retirement;
}

result::Status encodeStateHeader(network::Writer& writer, const StateHeader& header) {
    RAWFRAME_TRY(writer.varint(header.serverTick));
    RAWFRAME_TRY(writer.varint(header.consumedInputTick));
    RAWFRAME_TRY(writer.varint(header.playerWhole ? 1 : 0));
    return writer.varint(header.recordCount);
}

result::Result<StateHeader> decodeStateHeader(network::Reader& reader) {
    StateHeader header;
    RAWFRAME_TRY_ASSIGN(header.serverTick, reader.varint());
    RAWFRAME_TRY_ASSIGN(header.consumedInputTick, reader.varint());
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kWhole, reader.varintAtMost(1));
    header.playerWhole = kWhole == 1;
    // Every record is at least two bytes, which bounds the count by what is
    // left before anything is read for it.
    RAWFRAME_TRY_ASSIGN(header.recordCount, reader.varintAtMost(reader.remaining() / 2));
    return header;
}

std::size_t stateRecordHeadSize(const StateRecordHead& head, std::size_t componentCount) noexcept {
    return network::varintSize(head.entity.value) + network::varintSize(rowOf(head, componentCount)) +
           (head.waited > 0 ? network::varintSize(std::min(head.waited, kMaximumWaited)) : 0);
}

result::Status encodeStateRecordHead(network::Writer& writer, const StateRecordHead& head, std::size_t componentCount) {
    RAWFRAME_TRY(writer.varint(head.entity.value));
    RAWFRAME_TRY(writer.varint(rowOf(head, componentCount)));
    return head.waited > 0 ? writer.varint(std::min(head.waited, kMaximumWaited)) : result::Status{};
}

result::Result<StateRecordHead> decodeStateRecordHead(network::Reader& reader, std::size_t componentCount) {
    StateRecordHead head;
    RAWFRAME_TRY_ASSIGN(head.entity, readEntity(reader));
    RAWFRAME_TRY_ASSIGN(head.component, reader.varint());
    // Past the table, its components once more: those that are gone; and once
    // more: those that hang. Past these, all three again: those that waited.
    if (componentCount != 0 && head.component < 2 * kSaid * std::uint64_t{componentCount}) {
        const std::uint64_t kSays = head.component / componentCount;
        head.says = static_cast<Says>(kSays % kSaid);
        head.component %= componentCount;
        if (kSays >= kSaid) {
            RAWFRAME_TRY_ASSIGN(head.waited, reader.varintAtMost(kMaximumWaited));
            if (head.waited == 0) {
                return result::fail(result::ErrorClass::InvalidArgument,
                                    kReplicationDomain,
                                    code(ReplicationError::Malformed),
                                    "a state record that waited says that it did not");
            }
        }
    } else {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kReplicationDomain,
                            code(ReplicationError::UnknownComponent),
                            "a state record names a component outside the replication table");
    }
    return head;
}

result::Status encodePace(network::Writer& writer, const Pace& pace) {
    // A signed value as a varint, by zigzag: 0, -1, 1, -2, ... to 0, 1, 2, 3.
    const auto kZigzag =
        (static_cast<std::uint64_t>(pace.measuredLead) << 1U) ^ static_cast<std::uint64_t>(pace.measuredLead >> 63);
    RAWFRAME_TRY(writer.varint(kZigzag));
    RAWFRAME_TRY(writer.varint(pace.targetLead));
    return writer.varint(pace.greatestLead);
}

result::Result<Pace> decodePace(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kZigzag, reader.varint());
    Pace pace;
    pace.measuredLead = static_cast<std::int64_t>(kZigzag >> 1U) ^ -static_cast<std::int64_t>(kZigzag & 1U);
    RAWFRAME_TRY_ASSIGN(pace.targetLead, reader.varintAtMost(kMaximumInputWindow));
    RAWFRAME_TRY_ASSIGN(pace.greatestLead, reader.varintAtMost(kMaximumPaceLead));
    if (reader.remaining() != 0) {
        return malformed("a pace signal has bytes past its end");
    }
    return pace;
}

result::Status encodeStateAck(network::Writer& writer, const StateAck& ack) {
    if (ack.latest == 0) {
        return malformed("a state acknowledgement names a sequence, and sequences start at one");
    }
    RAWFRAME_TRY(writer.varint(ack.latest));
    std::array<std::byte, 8> bits{};
    for (std::size_t index = 0; index < bits.size(); ++index) {
        bits[index] = static_cast<std::byte>((ack.earlier >> (8U * (7 - index))) & 0xFFU);
    }
    return writer.bytes(bits);
}

result::Result<StateAck> decodeStateAck(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    StateAck ack;
    RAWFRAME_TRY_ASSIGN(ack.latest, reader.varint());
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBits, reader.bytes(8));
    for (const std::byte kByte : kBits) {
        ack.earlier = (ack.earlier << 8U) | std::to_integer<std::uint64_t>(kByte);
    }
    if (ack.latest == 0 || reader.remaining() != 0) {
        return malformed("a state acknowledgement names sequence zero or has bytes past its end");
    }
    return ack;
}

result::Status encodeChecksum(network::Writer& writer, const ChecksumRecord& record) {
    RAWFRAME_TRY(writer.varint(record.tick));
    std::array<std::byte, 16> words{};
    for (std::size_t index = 0; index < 8; ++index) {
        words[index] = static_cast<std::byte>((record.scope >> (8U * (7 - index))) & 0xFFU);
        words[8 + index] = static_cast<std::byte>((record.checksum >> (8U * (7 - index))) & 0xFFU);
    }
    return writer.bytes(words);
}

result::Result<ChecksumRecord> decodeChecksum(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    ChecksumRecord record;
    RAWFRAME_TRY_ASSIGN(record.tick, reader.varint());
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kWords, reader.bytes(16));
    for (std::size_t index = 0; index < 8; ++index) {
        record.scope = (record.scope << 8U) | std::to_integer<std::uint64_t>(kWords[index]);
        record.checksum = (record.checksum << 8U) | std::to_integer<std::uint64_t>(kWords[8 + index]);
    }
    if (reader.remaining() != 0) {
        return malformed("a checksum record has bytes past its end");
    }
    return record;
}

result::Status encodePerception(network::Writer& writer, const PerceptionContext& perception) {
    RAWFRAME_TRY(writer.varint(perception.baseTick));
    const std::array<std::byte, 2> kFraction = {static_cast<std::byte>(perception.fraction >> 8U),
                                                static_cast<std::byte>(perception.fraction & 0xFFU)};
    return writer.bytes(kFraction);
}

result::Result<PerceptionContext> decodePerception(std::span<const std::byte> bytes) {
    network::Reader reader{bytes};
    PerceptionContext perception;
    RAWFRAME_TRY_ASSIGN(perception.baseTick, reader.varint());
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kFraction, reader.bytes(2));
    if (reader.remaining() != 0) {
        return malformed("a perception context is followed by more bytes");
    }
    perception.fraction = static_cast<std::uint16_t>((std::to_integer<unsigned>(kFraction[0]) << 8U) |
                                                     std::to_integer<unsigned>(kFraction[1]));
    return perception;
}

result::Status encodeInputWindow(network::Writer& writer, const InputWindow& window) {
    if (window.commands.empty() || window.commands.size() > kMaximumInputWindow ||
        window.newestInputTick + 1 < window.commands.size()) {
        return malformed("an input window carries one to kMaximumInputWindow commands, all at real ticks");
    }
    RAWFRAME_TRY(writer.varint(window.newestInputTick));
    RAWFRAME_TRY(writer.varint(window.commands.size()));
    RAWFRAME_TRY(writer.varint(window.ackedStateSequence));
    RAWFRAME_TRY(writer.varint(window.ackedServerTick));
    for (const std::span<const std::byte> kCommand : window.commands) {
        if (kCommand.size() > kMaximumInputCommand) {
            return malformed("an input command is over its bound");
        }
        RAWFRAME_TRY(writer.varint(kCommand.size()));
        RAWFRAME_TRY(writer.bytes(kCommand));
    }
    return {};
}

result::Result<InputWindow> decodeInputWindow(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    InputWindow window;
    RAWFRAME_TRY_ASSIGN(window.newestInputTick, reader.varint());
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kCount, reader.varintAtMost(kMaximumInputWindow));
    RAWFRAME_TRY_ASSIGN(window.ackedStateSequence, reader.varint());
    RAWFRAME_TRY_ASSIGN(window.ackedServerTick, reader.varint());
    if (kCount == 0 || window.newestInputTick + 1 < kCount) {
        return malformed("an input window carries at least one command, all at real ticks");
    }
    for (std::uint64_t index = 0; index < kCount; ++index) {
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kLength, reader.varintAtMost(kMaximumInputCommand));
        RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kCommand, reader.bytes(kLength));
        window.commands.push_back(kCommand);
    }
    if (reader.remaining() != 0) {
        return malformed("an input window has bytes past its last command");
    }
    return window;
}

void RoundTrip::sent(std::uint64_t tick) noexcept {
    silentSince_ = silentSince_.value_or(tick);
}

void RoundTrip::answered(std::uint64_t sentAt, std::uint64_t now, std::uint64_t window) {
    silentSince_.reset();
    const std::uint64_t kTook = now - std::min(sentAt, now);
    while (!answers_.empty() && answers_.back().took >= kTook) {
        answers_.pop_back();
    }
    answers_.push_back({.at = now, .took = kTook});
    while (answers_.size() > 1 && answers_.front().at + window < now) {
        answers_.pop_front();
    }
}

std::optional<std::uint64_t> RoundTrip::least(std::uint64_t now, std::uint64_t window) const noexcept {
    if (silentSince_.has_value() && *silentSince_ + window < now) {
        return 0;
    }
    return answers_.empty() ? std::nullopt : std::optional{answers_.front().took};
}

KeptPerception keepPerception(
    PerceptionContext claimed, std::uint64_t arrived, double skew, double most, std::optional<double>& lag) noexcept {
    if (claimed.baseTick == 0) {
        return KeptPerception{.moment = claimed};
    }
    const double kClaimed = static_cast<double>(claimed.baseTick) + (claimed.fraction / 65536.0);
    const double kLag = static_cast<double>(arrived) - kClaimed;
    const double kFurthest = lag.has_value() ? std::min(*lag + skew, most) : most;
    const double kNearest = lag.has_value() ? std::min(*lag - skew, kFurthest) : std::min(kLag, kFurthest);
    const double kKept = std::clamp(kLag, kNearest, kFurthest);
    lag = std::min(lag.has_value() ? *lag + ((kKept - *lag) / 64) : kKept, most);
    if (kKept == kLag) {
        return KeptPerception{.moment = claimed};
    }
    const double kAt = std::max(static_cast<double>(arrived) - kKept, 0.0);
    const double kBase = std::floor(kAt);
    return KeptPerception{
        .moment = PerceptionContext{.baseTick = static_cast<std::uint64_t>(kBase),
                                    .fraction = static_cast<std::uint16_t>(std::min((kAt - kBase) * 65536.0, 65535.0))},
        .clamped = true};
}

result::Status encodeGameRecord(network::Writer& writer, const GameRecord& record) {
    if (record.value.size() > kMaximumUnreliableValue) {
        return malformed("an unreliable game record's value is at most 1024 bytes");
    }
    RAWFRAME_TRY(writer.varint(record.kind));
    return writer.bytes(record.value);
}

result::Result<GameRecord> decodeGameRecord(std::span<const std::byte> payload) {
    network::Reader reader{payload};
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kKind, reader.varintAtMost(std::numeric_limits<std::uint32_t>::max()));
    if (reader.remaining() > kMaximumUnreliableValue) {
        return malformed("an unreliable game record's value is at most 1024 bytes");
    }
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kValue, reader.bytes(reader.remaining()));
    return GameRecord{.kind = static_cast<std::uint32_t>(kKind), .value = kValue};
}

bool SequenceWindow::take(std::uint64_t sequence) noexcept {
    // Senders start their sequences at one.
    if (sequence == 0) {
        return false;
    }
    if (sequence > newest_) {
        const std::uint64_t kShift = sequence - newest_;
        if (newest_ == 0 || kShift > 64) {
            earlier_ = 0;
        } else {
            // The old newest becomes bit `kShift - 1`; what slides past 64
            // is forgotten.
            earlier_ = (kShift == 64 ? 0 : earlier_ << kShift) | (std::uint64_t{1} << (kShift - 1));
        }
        newest_ = sequence;
        return true;
    }
    const std::uint64_t kBack = newest_ - sequence;
    if (kBack == 0 || kBack > 64) {
        return false;
    }
    const std::uint64_t kBit = std::uint64_t{1} << (kBack - 1);
    if ((earlier_ & kBit) != 0) {
        return false;
    }
    earlier_ |= kBit;
    return true;
}

} // namespace rawframe::world_replication
