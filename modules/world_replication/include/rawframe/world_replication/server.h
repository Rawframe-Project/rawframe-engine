#pragma once

// The authoritative side of replication: authority, the tick model, and
// input consumption. Each admitted connection gets a player entity;
// its input window is decoded outside the tick and consumed exactly once per
// input tick in `apply_inputs`; committed state is read in `replication` and
// sent as self-sufficient state datagrams for entities whose mapping the
// client has acknowledged, for the entities in that connection's interest.

#include "rawframe/network/session.h"
#include "rawframe/result/result.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/world.h"
#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/fastening.h"
#include "rawframe/world_replication/messages.h"
#include "rawframe/world_replication/perception.h"
#include "rawframe/world_replication/records.h"
#include "rawframe/world_runtime/players.h"
#include "rawframe/world_runtime/simulation.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::world_replication {

/// What replicates, in wire order: the index of a codec here is its
/// component's number in every state record. Both sides hold the same table.
struct ReplicationTable {
    std::vector<ComponentCodec> components;
};

/// Spatial interest. A
/// connection's own player is always in its interest, before any other rule
/// or bound. Another entity with the position component enters when it lies
/// within `radius` of the player and leaves beyond `leaveRadius`, so one at
/// the edge does not come and go every tick; one without the component is
/// in every connection's interest. A player without a position sees only
/// itself and what has none. An entity that leaves is retired from the
/// connection, as though it were gone, and one that comes back is declared
/// afresh under a new ID.
struct InterestSettings {
    schema::ComponentTypeId position;
    /// One to three coordinates, each an F32 or F64 field of the component.
    std::vector<WireField> axes;
    double radius = 0;
    double leaveRadius = 0;
};

/// Where an entity stands, for the order in which one who joins is sent the
/// World: a replicated component and one to three coordinates of it, each an F32
/// or F64 field.
struct PlaceSettings {
    schema::ComponentTypeId position;
    std::vector<WireField> axes;
};

/// A district of a large world streamed as one: under
/// spatial interest its entities enter a connection's interest together,
/// while the connection's player is within the entering radius of any of
/// them, and stay while one is within the leaving radius; a persistent one
/// is in every connection's interest always.
struct StreamedUnit {
    bool persistent = false;
    std::vector<world::EntityHandle> entities;
};

/// A game's districts as its scenes spawned them, read at every publish;
/// `version` moves on whenever they change.
class StreamedUnits {
public:
    StreamedUnits() = default;
    StreamedUnits(const StreamedUnits&) = delete;
    StreamedUnits& operator=(const StreamedUnits&) = delete;
    virtual ~StreamedUnits() = default;

    [[nodiscard]] virtual std::span<const StreamedUnit> units() const noexcept = 0;
    [[nodiscard]] virtual std::uint64_t version() const noexcept = 0;
};

/// How far each entity's shape reaches from its position, read under spatial
/// interest when the entity moves and when `version` does: an entity is near a player while any of
/// it is, so a floor eighty meters across stays in the interest of a player
/// standing at its edge, far from its middle.
class InterestReach {
public:
    InterestReach() = default;
    InterestReach(const InterestReach&) = delete;
    InterestReach& operator=(const InterestReach&) = delete;
    virtual ~InterestReach() = default;

    /// The radius about the entity's position that holds all of it, in the
    /// interest's units; nought for a point, or an entity it does not know.
    [[nodiscard]] virtual double reach(world::EntityHandle entity) const noexcept = 0;
    /// Moves on whenever the reach of any entity may have changed.
    [[nodiscard]] virtual std::uint64_t version() const noexcept = 0;
};

/// What `ticket` holds behind `own`, or none where it does not begin with it:
/// how long that takes to tell says nothing of `own`.
[[nodiscard]] std::optional<std::span<const std::byte>> behindOwn(std::span<const std::byte> ticket,
                                                                  std::span<const std::byte> own) noexcept;

struct ServerReplicationSettings {
    ReplicationTable table;
    /// Components a client shows between two states, `world::Jumps` among them
    /// where the game counts jumps. While a client is not known to hold an
    /// entity's count, all of these it is not known to hold go in one datagram
    /// or not at all, where one holds them: a pose without its count would be
    /// slid to.
    std::vector<schema::ComponentTypeId> interpolated;
    /// Components a player entity starts with, zeroed.
    std::vector<schema::ComponentTypeId> playerComponents;
    /// The component a connection's input commands are written into, one of
    /// the player's; none for a game without input.
    std::optional<ComponentCodec> input;
    /// Each command carries the moment its client saw, which is written
    /// into the player's Perception (perception.h), a player component.
    bool perception = false;
    /// The perception_skew_max: ticks a claimed moment may lie from
    /// the lag the server measures for its connection (the smoothed lag of
    /// earlier claims behind their arrival) before it is clamped.
    double perceptionSkew = 6;
    /// How much of a connection's lag a claimed moment may make up for: no
    /// more than its own round trip as the server measures it by its answers,
    /// and never more than this, which alone holds against one that answers
    /// everything late. A claim goes back at most so far, and the ticks its client
    /// shows others behind (`perceptionBehind`).
    std::uint64_t perceptionMaximumLagMilliseconds = 250;
    /// The ticks a client shows others behind the server, as its
    /// `InterpolationSettings::delay`.
    std::uint32_t perceptionBehind = 6;
    /// Every entity is in every connection's interest without one.
    std::optional<InterestSettings> interest;
    /// The game's districts, where it has any; read only under interest,
    /// and outliving the server.
    const StreamedUnits* units = nullptr;
    /// How far entities reach from their positions, where the game knows;
    /// read only under interest, and outliving the server. Without it, each
    /// entity is measured from its position alone.
    const InterestReach* reach = nullptr;
    /// Entities one connection may have mapped at once.
    std::size_t maximumMapped = kMappedByDefault;
    /// Input ticks a command may run ahead of the newest consumed one.
    std::uint64_t inputFutureWindow = 32;
    /// Ticks the last command is held for when the next has not arrived,
    /// before the input goes neutral (zero).
    std::uint32_t inputHoldLast = 4;
    /// A client not heard for longer than this stalled, and what its lead was
    /// meanwhile paces it nowhere. Never less than the ticks the server lets a
    /// client be ahead (`targetInputLead` and `kInputLeadSlack`), which are
    /// longer than this in a World of few ticks a second. What a command waits
    /// for its tick past this is not taken back in what its player saw.
    std::uint64_t inputSilenceMilliseconds = 100;
    /// How many ticks ahead of consumption input should arrive, and how
    /// often each connection is told how far ahead its input stood at the
    /// least.
    std::uint64_t targetInputLead = 2;
    std::uint64_t paceInterval = 10;
    /// Ticks from one publish of state to a connection to its next:
    /// The current-state production cadence. Connections are
    /// spread across a period's ticks, so each tick publishes to about a
    /// period's share of them. One publishes to every connection every
    /// tick.
    std::uint32_t statePeriod = 1;
    /// State bytes one connection is sent per publish, datagram framing
    /// included and the transport's own not. When more has changed than
    /// fits, the connection's own player goes first, then the value that has
    /// waited longest of those that find room beside the player's, with all
    /// that changed of its entity where that fits, then other entities that fit
    /// whole. A value that finds none beside the player's goes before them once
    /// it waited a second and longer than all that do, and never in two
    /// publishes in a row. A server is not made with a component whose value
    /// no publish or no datagram holds. The default is 64 KiB/s at 60 publishes
    /// a second. A connection is sent less while what it was sent and has not
    /// said it received fills its window: two seconds of this budget, and no
    /// more than its transport holds unread beside the mappings.
    std::size_t stateBytesPerPublish = 1092;
    /// State bytes a tick for entities that have not arrived at a connection,
    /// each until it answered for them, beside what it is sent per publish, and
    /// for all connections together: who went longest without goes first. Of
    /// them the nearest to the connection's player go first, by `place` or the
    /// interest's position; before them those that stand nowhere; at one
    /// distance by entity. Each connection has a datagram of them a second at
    /// the least, and is sent them as fast as it answers: never more is under way
    /// than `kJoinWindow` and what it has answered for since it began. Nought
    /// sends them out of the budget above, in the order of the longest wait.
    std::size_t joinBytesPerTick = 0;
    std::optional<PlaceSettings> place;
    /// The kinds of attachment among what replicates. A pose that is, bit for
    /// bit, the one its attachment gives is not sent: the client, which must
    /// have the same here, works it out.
    std::vector<Fastening> fastenings;
    /// What a player of whoever runs this server puts before their ticket, and
    /// the bytes such a connection is sent per publish in place of the above:
    /// what it takes crosses no network. Only who made the server can know it,
    /// so nobody else can claim to be one; empty for none.
    std::vector<std::byte> ownTicket;
    std::size_t ownStateBytesPerPublish = 0;
    /// Bytes of mapping retirements and declarations one connection is sent
    /// per publish, frames included, retirements first: mappings past it
    /// are retired or declared at its next publishes, its own player always
    /// declared first. A join in view of many entities, or a mass removal,
    /// never sends more at once than the client's transport holds between
    /// its reads. At least one declaration's, and at most
    /// kMostMappingBytesPerPublish.
    std::size_t mappingBytesPerPublish = kMappingBytesPerPublish;
    /// Entities one connection is declared per publish, its own player
    /// among them: what its client makes in one pump. 1 to
    /// kMostMappingsPerPublish.
    std::size_t mappingsPerPublish = kMappingsPerPublish;
    /// The least ticks after which a value sent and unanswered is sent again,
    /// though it has not changed: longer where the connection's answers take
    /// longer, at once where an acknowledgement shows that it was lost. A change
    /// of what a player's client predicts goes to it in the next state too.
    std::uint64_t resendAfter = 6;
    /// Told of each player with an identity (a session asked for) as their
    /// entity is made and before it goes; none tells no one.
    world_runtime::PlayerPresence* presence = nullptr;
    /// The player's components clients predict, in the game's order, all
    /// replicated: the scope a client's checksum records are of. None takes
    /// no checksum records.
    std::vector<schema::ComponentTypeId> predicted;
    /// The checksum_rate_max: records looked at per connection per
    /// second; the rest are dropped unread.
    std::uint32_t checksumsPerSecond = 8;
    /// The development capture: each published tick's
    /// predicted scope is kept with its checksum, and a divergence carries
    /// the server's side of it. Never in a shipping build.
    bool captureDivergences = false;
    /// The input ceilings per connection a second: payload bytes on
    /// the input lane, and input windows, at most one a tick by default
    /// (nought). What passes either is dropped unread.
    std::size_t inputBytesPerSecond = 65'536;
    std::uint64_t inputWindowsPerSecond = 0;
    /// The form of each of the game's commands, by its place among them; a
    /// record of another kind or size, or not `wellFormed`, strikes its
    /// connection. None for a game without commands.
    std::vector<ValueForm> commandForms;
    /// How each of the game's commands and messages travels, by its place
    /// among them; one past the end is guaranteed. A command arriving the
    /// other way strikes its connection.
    std::vector<Delivery> commandDeliveries;
    std::vector<Delivery> messageDeliveries;
    /// Commands one connection may send a tick: a sample's eight in each of
    /// the four ticks a client late by a burst catches up at once. Past
    /// them a guaranteed one waits for a later tick in its turn, and an
    /// unreliable one is dropped and counted. At most 1,024 wait, or 256 KiB
    /// of them: one more is lost, as after a World or a server that stood, and
    /// a connection that loses some in every tick for a second ends.
    std::size_t commandsPerTick = 32;
    /// Replicated components sent only to the connection whose player holds
    /// them, never to another (the visibility, held by the
    /// replication projection): a player's input, a tracked pose in it,
    /// reaches no other client unless the game makes something of it that
    /// replicates (the pose visibility, off unless the server says).
    std::vector<schema::ComponentTypeId> own;
};

/// The `prediction_divergence`: a connection's checksum of its
/// predicted scope at a tick the server published was not the server's.
struct Divergence {
    network::ConnectionId connection;
    /// How many this connection has had, this one among them. Without
    /// `captureDivergences` only the first is given, and then each that doubles
    /// the count.
    std::uint64_t count = 0;
    std::uint64_t tick = 0;
    std::uint64_t scope = 0;
    std::uint64_t expected = 0;
    std::uint64_t received = 0;
    /// With `captureDivergences`, each predicted component's wire form as
    /// the server committed it at `tick`, in the scope's order; else none.
    std::vector<std::vector<std::byte>> committed;
};

/// A connection whose changed values have waited longer than a client shows
/// others behind, and for more than four publishes, for a second: its player sees things
/// late, and what belongs together of several moments. Not before it was sent the
/// World whole once, or for thirty seconds.
struct FallenBehind {
    network::ConnectionId connection;
    /// The ticks the value that waits longest has waited.
    std::uint64_t waited = 0;
    /// What waits now, whole, and what the publish could hold of it.
    std::size_t waitingBytes = 0;
    std::size_t publishBytes = 0;
    /// Whether most publishes since could hold less than the budget, as the
    /// client had not answered for so much: a larger budget does not help it.
    bool unanswered = false;
    /// It is not late but joins still: not all of the World arrived there within
    /// ten seconds, and what waits is of that.
    bool joining = false;
    /// The components with the most of it, the most first, and their bytes.
    struct Part {
        schema::ComponentTypeId component;
        std::size_t bytes = 0;
    };
    std::vector<Part> most;
};

/// What the server counted.
struct ServerReplicationStatistics {
    std::uint64_t stateDatagrams = 0;
    /// Their payload bytes, all connections together.
    std::uint64_t stateBytes = 0;
    /// State records sent, and values left out because the client held
    /// them, counted where its values were looked at.
    std::uint64_t recordsSent = 0;
    std::uint64_t recordsHeld = 0;
    /// Of those sent, the ones sent before unchanged: lost on the way,
    /// dropped where the client could not hold them, or unanswered for
    /// longer than its answers take. A change of what a client predicts goes
    /// twice, and its second time counts in `recordsSent` alone.
    std::uint64_t recordsResent = 0;
    /// Of those, the ones the first of which had arrived: its answer was
    /// late, or the network turned the order around. A player's own values
    /// never wait for a far client's answer, so where one takes longer than
    /// `resendAfter`, each time that player comes to rest counts here too.
    std::uint64_t recordsResentNeedlessly = 0;
    /// Values looked at to decide whether to send them: what changed, and
    /// what a client was not yet known to hold.
    std::uint64_t valuesLookedAt = 0;
    /// Left for a later tick by the per-connection byte budget.
    std::uint64_t recordsDeferred = 0;
    std::uint64_t acknowledgementsRefused = 0;
    /// Mappings retired because the entity left a connection's interest.
    std::uint64_t interestLeft = 0;
    /// Input windows read, and their payload bytes, all connections
    /// together.
    std::uint64_t inputWindows = 0;
    std::uint64_t inputBytes = 0;
    std::uint64_t inputsConsumed = 0;
    std::uint64_t inputsHeld = 0;
    std::uint64_t inputsNeutral = 0;
    std::uint64_t inputsRefused = 0;
    /// Claimed moments moved to within the skew.
    std::uint64_t perceptionsClamped = 0;
    /// Checksum records that matched, that could not be checked (another
    /// scope, a tick no longer kept), that did not match, and that were
    /// dropped by the rate limit.
    std::uint64_t checksumsVerified = 0;
    std::uint64_t checksumsUnverifiable = 0;
    std::uint64_t checksumsDiverged = 0;
    std::uint64_t checksumsLimited = 0;
    /// Malformed payloads struck against their connections.
    std::uint64_t strikes = 0;
    /// Input-lane records dropped unread past the input ceilings.
    std::uint64_t inputsLimited = 0;
    /// Replicated values a publish encoded, and those it took from the
    /// publish before because nothing wrote their block of rows since: dormant.
    std::uint64_t valuesEncoded = 0;
    std::uint64_t valuesDormant = 0;
    /// Game messages sent, on the game's lane or each in a datagram, one
    /// for each connection reached; and those that went nowhere: one to a
    /// player not connected, or a record a connection could not keep.
    std::uint64_t messagesSent = 0;
    std::uint64_t messagesUndelivered = 0;
    /// Sessions ended by the game or an operator.
    std::uint64_t terminated = 0;
    /// Players' commands taken for the game's systems, and those dropped past
    /// `commandsPerTick`: unreliable ones, and guaranteed ones that found no
    /// room to wait.
    std::uint64_t commandsTaken = 0;
    std::uint64_t commandsLimited = 0;
    /// Unreliable commands dropped as already taken, or older than the
    /// newest of an ordered kind.
    std::uint64_t commandsStale = 0;
};

/// One connection's replication so far, for a tool's profile: the
/// server's totals, counted for it alone, and what it holds now.
struct ConnectionTraffic {
    network::ConnectionId connection;
    /// Its player's entity.
    world::EntityHandle player;
    /// Entities its client is told of now.
    std::size_t mapped = 0;
    std::uint64_t stateDatagrams = 0;
    std::uint64_t stateBytes = 0;
    std::uint64_t recordsSent = 0;
    std::uint64_t recordsResent = 0;
    std::uint64_t recordsResentNeedlessly = 0;
    std::uint64_t recordsDeferred = 0;
    /// The ticks the changed value that waits longest has waited, its own
    /// player's and those never sent it left out: a few where all is well.
    std::uint64_t waitsTicks = 0;
    std::uint64_t inputWindows = 0;
    std::uint64_t inputBytes = 0;
    /// Of the state datagrams it keeps for acknowledgement, those not yet
    /// acknowledged.
    std::size_t unacknowledged = 0;
    /// Ticks its claimed moments lag their arrival, smoothed; none before
    /// the first claim.
    std::optional<double> lagTicks;
    /// Its checksum records that did not match.
    std::uint64_t divergences = 0;
};

class ReplicationServer final : public world_runtime::SystemContributor, public InterestHistory {
public:
    /// `sessions` is a server's and must outlive this.
    [[nodiscard]] static result::Result<std::unique_ptr<ReplicationServer>> create(network::Sessions& sessions,
                                                                                   ServerReplicationSettings settings);
    ~ReplicationServer() override;

    /// Contributes `rawframe.replication.apply_inputs` (apply_inputs) and
    /// `rawframe.replication.publish` (replication).
    [[nodiscard]] result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                std::vector<world::SystemDeclaration>& systems) noexcept override;

    /// Between ticks: drains the sessions, admits players (creating their
    /// entities directly, since no system runs), takes mapping
    /// acknowledgements, and stores input windows. `tick` is the next tick
    /// the World will run, told to new connections as their origin.
    void pump(world::World& world, world::TickIndex tick);

    /// The World was replaced (a checkpoint restore): every connection's
    /// entities and mappings named the old one, so every connection is
    /// closed and its players reconnect into the new World (a
    /// remap is a new epoch, never a partial one).
    void forgetWorld() noexcept;

    [[nodiscard]] ServerReplicationStatistics statistics() const noexcept;
    /// Bytes it holds for its connections and its publishing, at the
    /// capacity each table has grown to, counting a node-based container's
    /// entries by their size: the replication attribution.
    [[nodiscard]] std::size_t heldBytes() const noexcept;
    /// Admitted connections, each with its player.
    [[nodiscard]] std::size_t connections() const noexcept;
    /// Tells every admitted connection the server is stopping: one `graceful_close` each, once. Play goes on.
    /// Asked again, it tells only those not told yet: a connection whose
    /// admission a tick took in after the first asking.
    void noticeStopping() noexcept;
    /// Whether a connection is playing as `identity` now.
    [[nodiscard]] bool playing(world_runtime::PlayerIdentity identity) const noexcept;
    /// The server is stopping: each player with an identity is told of as
    /// leaving, their entity still there.
    void leaveAll(world::World& world) noexcept;
    /// A game message to each connection its audience reaches in `world`
    /// now, once each, on the game's lane, which the sessions must declare;
    /// after the tick that sent it, never during one. None goes to a player
    /// not connected.
    void post(const world::World& world, const PostedMessage& message) noexcept;
    /// Ends the session of the player whose entity `player` is:
    /// its termination goes on the engine's lane, the connection is held
    /// only for that to arrive, and the player leaves the World at once, as
    /// if it had gone. False for a player not connected.
    bool terminate(world::World& world, world::EntityHandle player, const network::Termination& termination) noexcept;
    /// Appends the commands players sent since last asked, checked, in the
    /// order they arrived, each for the tick the pump that took it was at.
    /// On the Host thread between ticks.
    void takeCommands(std::vector<ReceivedCommand>& into);
    /// The player entity of an admitted connection, or the null handle.
    [[nodiscard]] world::EntityHandle player(network::ConnectionId connection) const noexcept;
    /// Divergences found since last asked, the oldest first, at most 64; a
    /// detection, never a response.
    [[nodiscard]] std::vector<Divergence> takeDivergences();
    /// The connections that lost a guaranteed command for want of room since
    /// last asked, each once.
    [[nodiscard]] std::vector<network::ConnectionId> takeCommandsLost();
    /// The connections that fell behind since last asked, each once until it
    /// has been well for thirty seconds.
    [[nodiscard]] std::vector<FallenBehind> takeFallenBehind();
    /// Each admitted connection's replication so far, in connection order.
    [[nodiscard]] std::vector<ConnectionTraffic> connectionTraffic() const;
    /// How many of a connection's checksum records did not match.
    [[nodiscard]] std::uint64_t divergences(network::ConnectionId connection) const noexcept;

    [[nodiscard]] std::optional<std::uint64_t>
    sentSince(std::uint32_t viewer, world::EntityHandle entity, std::uint64_t tick) const noexcept override;
    [[nodiscard]] StatesSeen statesSeen(const Perception& seen) const noexcept override;
    [[nodiscard]] std::optional<StatesSeen> lateStatesSeen(const Perception& seen,
                                                           world::EntityHandle entity) const noexcept override;
    [[nodiscard]] world::EntityHandle playerOf(std::uint32_t viewer) const noexcept override;

    struct State;
    explicit ReplicationServer(std::unique_ptr<State> state) noexcept;

private:
    std::unique_ptr<State> state_;
};

} // namespace rawframe::world_replication
