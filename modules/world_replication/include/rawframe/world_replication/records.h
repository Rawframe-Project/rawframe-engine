#pragma once

// Replication payloads, generation 1: the mapping protocol, the input window
// and the state header. Mapping frames ride the control stream;
// state and input ride their datagram lanes. Every decoder is exact.

#include "rawframe/network/wire.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::world_replication {

/// Entities one connection may have mapped at once unless its game asks
/// for more, and the most a game may ask for.
inline constexpr std::size_t kMappedByDefault = 4096;
inline constexpr std::size_t kMostMapped = std::size_t{1} << 16U;

/// What a client's transport holds of what arrived and it has not read yet.
/// State past it is dropped; mappings past it end the connection.
inline constexpr std::size_t kClientHolds = std::size_t{256} << 10U;

/// The bytes of mapping retirements and declarations one connection is
/// sent per publish unless its game says otherwise: a sixteenth of the
/// 256 KiB a client's transport holds unread, so a client that misses
/// sixteen publishes still holds all they sent. A publish's declarations
/// are one frame of a few bytes; its retirements cost a byte or two an
/// ID, and what was declared together a few bytes in all.
inline constexpr std::size_t kMappingBytesPerPublish = std::size_t{16} << 10U;
/// The most a game may ask for: half of what a client's transport holds
/// unread, past which one publish could end a connection that stalls once.
inline constexpr std::size_t kMostMappingBytesPerPublish = std::size_t{128} << 10U;

/// The entities one connection is declared per publish unless its game
/// says otherwise, and the most it may ask for. A declaration's frame does
/// not grow with its count, so the count is what is bounded: the client
/// makes an entity for each in one pump, about a microsecond each on a
/// desktop processor (docs/internals/networking.md). The default is a few
/// milliseconds there, so a join of kMappedByDefault takes one publish and
/// of kMostMapped sixteen; the most is about one 60 Hz frame there, and
/// several on a phone.
inline constexpr std::size_t kMappingsPerPublish = 4096;
inline constexpr std::size_t kMostMappingsPerPublish = 16'384;

/// A connection-local name for a replicated entity: never zero, never reused
/// within its replication epoch, never an EntityHandle's bits.
struct NetEntityId {
    std::uint32_t value = 0;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return value != 0;
    }
    friend constexpr bool operator==(NetEntityId, NetEntityId) noexcept = default;
    friend constexpr auto operator<=>(NetEntityId, NetEntityId) noexcept = default;
};

/// Payload types on the state lane (server to client).
inline constexpr std::uint64_t kStatePayload = 1;
inline constexpr std::uint64_t kPacePayload = 2;
/// A game message sent unreliably.
inline constexpr std::uint64_t kGameMessagePayload = 3;
/// Payload types on the input lane (client to server).
inline constexpr std::uint64_t kInputWindowPayload = 1;
inline constexpr std::uint64_t kStateAckPayload = 2;
inline constexpr std::uint64_t kChecksumPayload = 3;
/// A game command sent unreliably.
inline constexpr std::uint64_t kGameCommandPayload = 4;

/// Consecutive mapping IDs, the first of them and how many.
struct MappingRun {
    NetEntityId first;
    std::uint32_t count = 0;

    friend constexpr bool operator==(const MappingRun&, const MappingRun&) noexcept = default;
};

/// `mapping_declare` and `mapping_ack`: one run. A publish declares what
/// enters under the next IDs in turn, so its declarations are one run
/// whatever their count, and a client acknowledges each declaration whole.
/// `ownedFirst` is set only on a declaration whose first is the entity the
/// receiving connection plays.
struct MappingDeclaration {
    std::uint64_t replicationEpoch = 0;
    MappingRun run;
    bool ownedFirst = false;
};

[[nodiscard]] result::Status encodeMappingDeclaration(network::Writer& writer, const MappingDeclaration& declaration);
[[nodiscard]] result::Result<MappingDeclaration> decodeMappingDeclaration(std::span<const std::byte> payload);

/// `mapping_retire`: the mappings let go, as runs in ascending order with a
/// gap between each and the next, so one set of IDs has one spelling.
/// After the first, a run is written as the gap from the end of the one
/// before: what a removal scatters costs a byte or two an ID, and what was
/// declared together one run. A retirement is not acknowledged: it
/// travels on the ordered control stream, so a client has let a mapping go
/// before it reads any later declaration, and IDs are never reused in an
/// epoch.
struct MappingRetirement {
    std::uint64_t replicationEpoch = 0;
    std::vector<MappingRun> runs;
};

[[nodiscard]] result::Status encodeMappingRetirement(network::Writer& writer, const MappingRetirement& retirement);
[[nodiscard]] result::Result<MappingRetirement> decodeMappingRetirement(std::span<const std::byte> payload);

/// The start of every state payload.
struct StateHeader {
    /// The committed tick the state was read at.
    std::uint64_t serverTick = 0;
    /// The newest input tick consumed for this connection by then.
    std::uint64_t consumedInputTick = 0;
    /// Every value of the client's player at `serverTick` is either here or
    /// one the client holds, so its player's state there is known whole,
    /// even with no record of the player here.
    bool playerWhole = false;
    std::uint64_t recordCount = 0;
};

[[nodiscard]] result::Status encodeStateHeader(network::Writer& writer, const StateHeader& header);
[[nodiscard]] result::Result<StateHeader> decodeStateHeader(network::Reader& reader);

/// What a state record says of a component.
enum class Says : std::uint8_t {
    /// Its value, which follows in its codec's wire form.
    Value,
    /// The entity has it no more. Nothing follows.
    Gone,
    /// Of a pose: its value, which follows, and from now on where the entity's
    /// attachment has it, which the client works out (fastening.h) until a
    /// record says otherwise.
    Hangs,
};

/// Each state record: which entity, which row of the replication table, and
/// what it says of it.
struct StateRecordHead {
    NetEntityId entity;
    std::uint64_t component = 0;
    Says says = Says::Value;
    /// Of one that had to wait for room, how many ticks before it the entity was
    /// last seen as the record before says; else nought. By the ticks alone a
    /// client cannot tell what moved all the while from what rested and set out.
    std::uint64_t waited = 0;
};

/// The longest wait a record tells of, the most that one byte does: longer than
/// a client shows anything behind. One that waited longer says this.
inline constexpr std::uint64_t kMaximumWaited = 63;

/// What a record's head takes.
[[nodiscard]] std::size_t stateRecordHeadSize(const StateRecordHead& head, std::size_t componentCount) noexcept;
[[nodiscard]] result::Status
encodeStateRecordHead(network::Writer& writer, const StateRecordHead& head, std::size_t componentCount);
[[nodiscard]] result::Result<StateRecordHead> decodeStateRecordHead(network::Reader& reader,
                                                                    std::size_t componentCount);

/// The pace signal: how far ahead of consumption this connection's
/// newest input stood at the least since the last signal, how far
/// the server wants it, and the farthest a command may lead: one past that is
/// refused.
struct Pace {
    std::int64_t measuredLead = 0;
    std::uint64_t targetLead = 0;
    std::uint64_t greatestLead = 0;
};

/// How many ticks past the lead it is asked for a client's input may be before
/// it is held back. A command so far ahead is still played.
inline constexpr std::uint64_t kInputLeadSlack = 2;

/// The farthest lead a pace signal may name: a minute of ticks at the
/// fastest rate a World ticks.
inline constexpr std::uint64_t kMaximumPaceLead = 1U << 16U;

[[nodiscard]] result::Status encodePace(network::Writer& writer, const Pace& pace);
[[nodiscard]] result::Result<Pace> decodePace(std::span<const std::byte> payload);

/// The most commands one input window carries, and the most bytes each.
inline constexpr std::size_t kMaximumInputWindow = 16;
inline constexpr std::size_t kMaximumInputCommand = 256;

/// The input window: the newest input tick, the commands for the
/// consecutive ticks ending there, oldest first, and the state the client
/// has applied.
struct InputWindow {
    std::uint64_t newestInputTick = 0;
    std::uint64_t ackedStateSequence = 0;
    std::uint64_t ackedServerTick = 0;
    std::vector<std::span<const std::byte>> commands;
};

/// Which state datagrams a client received (the highest sequence and
/// selective bitmap): the newest sequence, and a bit for each of the 64
/// before it, bit i for `latest - 1 - i`. It chooses what the server sends
/// next and is not reliability: a lost acknowledgement costs only a resend.
struct StateAck {
    std::uint64_t latest = 0;
    std::uint64_t earlier = 0;
};

[[nodiscard]] result::Status encodeStateAck(network::Writer& writer, const StateAck& ack);
[[nodiscard]] result::Result<StateAck> decodeStateAck(std::span<const std::byte> payload);

/// The PerceptionContext: the moment a client showed when it gave a
/// command, as the server tick of the older of the two states it showed
/// between and 65536ths of the way to the next. Follows the command's own
/// bytes in its entry, for a game whose input is perceived.
struct PerceptionContext {
    std::uint64_t baseTick = 0;
    std::uint16_t fraction = 0;
};

/// A perception context's bytes at most: a varint and two bytes.
inline constexpr std::size_t kMaximumPerceptionBytes = 10;

[[nodiscard]] result::Status encodePerception(network::Writer& writer, const PerceptionContext& perception);
/// Everything in `bytes` must be the context.
[[nodiscard]] result::Result<PerceptionContext> decodePerception(std::span<const std::byte> bytes);

/// A claimed moment as the server keeps it (perception_skew_max),
/// and whether it was moved.
struct KeptPerception {
    PerceptionContext moment;
    bool clamped = false;
};

/// A connection's round trip as a server measures it, in ticks: the least
/// that any of its latest answers took, so one that answers now and then late
/// gains nothing by it, and one has to answer everything late to look far off.
class RoundTrip {
public:
    /// Something went out at `tick` that the connection is to answer.
    void sent(std::uint64_t tick) noexcept;
    /// It answered at `now` what went out at `sentAt`; answers older than
    /// `window` ticks count no more, once there is a newer one.
    void answered(std::uint64_t sentAt, std::uint64_t now, std::uint64_t window);
    /// The least of them. None before the first answer; nought for a
    /// connection that has answered nothing for more than `window` ticks of
    /// what it was sent.
    [[nodiscard]] std::optional<std::uint64_t> least(std::uint64_t now, std::uint64_t window) const noexcept;

private:
    struct Answer {
        std::uint64_t at = 0;
        std::uint64_t took = 0;
    };
    /// Oldest first, each longer than the ones before it.
    std::deque<Answer> answers_;
    /// When the first went out that it has answered nothing since.
    std::optional<std::uint64_t> silentSince_;
};

/// Keeps a moment claimed by a command that arrived before tick `arrived`
/// within `skew` ticks of `lag`, how far a connection's claims have lagged
/// their arrival, and at most `most` ticks back whatever they did before. It
/// folds it into `lag` a sixty-fourth at a time: a claim moves it by a
/// sixty-fourth of the skew at most, so one cannot pick a different moment for
/// each shot. The first claim starts `lag`; a moment of tick nought saw
/// nothing and is kept, touching nothing.
[[nodiscard]] KeptPerception keepPerception(
    PerceptionContext claimed, std::uint64_t arrived, double skew, double most, std::optional<double>& lag) noexcept;

/// The checksum record: a client's hash of its whole predicted scope
/// at a confirmed server tick (checksum.h), and the fingerprint of the scope
/// it hashed.
struct ChecksumRecord {
    std::uint64_t tick = 0;
    std::uint64_t scope = 0;
    std::uint64_t checksum = 0;
};

[[nodiscard]] result::Status encodeChecksum(network::Writer& writer, const ChecksumRecord& record);
[[nodiscard]] result::Result<ChecksumRecord> decodeChecksum(std::span<const std::byte> payload);

[[nodiscard]] result::Status encodeInputWindow(network::Writer& writer, const InputWindow& window);
/// The decoded commands borrow from `payload`.
[[nodiscard]] result::Result<InputWindow> decodeInputWindow(std::span<const std::byte> payload);

/// The most bytes of a game message's or command's value sent unreliably:
/// with its kind, it fits one datagram's payload.
inline constexpr std::size_t kMaximumUnreliableValue = 1024;

/// A game message or command sent unreliably, in one datagram: which of the
/// game's kinds, by its place among them, and its value's bytes, which run
/// to the end of the payload.
struct GameRecord {
    std::uint32_t kind = 0;
    std::span<const std::byte> value;
};

[[nodiscard]] result::Status encodeGameRecord(network::Writer& writer, const GameRecord& record);
/// The decoded value borrows from `payload`.
[[nodiscard]] result::Result<GameRecord> decodeGameRecord(std::span<const std::byte> payload);

/// Which unreliable sequences a receiver has taken, so a duplicated datagram
/// is taken once: the newest, and a bit for each of the 64 before it. One
/// older than those is taken as never seen too late to tell, so it is
/// refused.
class SequenceWindow {
public:
    /// Whether `sequence` is new, marking it seen.
    [[nodiscard]] bool take(std::uint64_t sequence) noexcept;

private:
    std::uint64_t newest_ = 0;
    std::uint64_t earlier_ = 0;
};

} // namespace rawframe::world_replication
