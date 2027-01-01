#pragma once

// The replication server's state, private to it: what it keeps of each
// connection and of the World between ticks. Input and admission are in
// server.cpp, publishing committed state to every connection in publish.cpp.

#include "changed_rows.h"
#include "kept.h"
#include "peers.h"
#include "rawframe/network/close.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world_replication/errors.h"
#include "rawframe/world_replication/perception.h"
#include "rawframe/world_replication/server.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::world_replication {

/// State datagrams remembered per connection for acknowledgement, at most.
/// None is forgotten to make room, or an answer that takes longer than the
/// room lasts would never find what it answers: past them a datagram goes
/// out unremembered, and what it carried counts as unanswered. Room for a
/// window of full ones, kAckOutOfOrder behind the newest heard, and a second
/// of one a publish while nothing is heard.
inline constexpr std::size_t kSentWindow = 512;

/// A state acknowledgement covers its newest sequence and the 64 before it.
inline constexpr std::uint64_t kAckBits = 64;
/// How far behind the newest sequence heard a datagram is still waited for: a
/// client says a large publish in several acknowledgements, and the network
/// may turn their order around. No fewer than a window of full ones.
inline constexpr std::uint64_t kAckOutOfOrder = 3 * kAckBits;
/// One an acknowledgement leaves out is lost once it is this far behind the
/// newest there: nearer, the network may only have turned their order around.
inline constexpr std::uint64_t kReordered = 3;
/// The seconds of its budget a connection may have under way unanswered.
inline constexpr std::uint64_t kWindowSeconds = 2;
/// The least a mapping budget leaves free of state in what a client holds.
inline constexpr std::size_t kHeldForMappings = std::size_t{64} << 10U;
/// The most ticks an unanswered value waits before it goes again.
inline constexpr std::uint64_t kLongestWait = 128;

/// What a connection's own player gains per tick: always more than anything
/// else can have waited.
inline constexpr std::uint64_t kOwnedPriority = std::uint64_t{1} << 40U;

/// Ticks of retired mappings the victim gate remembers: the most a physics
/// history keeps.
inline constexpr std::uint64_t kInterestKept = 1024;
/// The states lost one after another that a moment seen is still taken over,
/// from the one before them to the one after. At a tenth of all states lost, a
/// client shows four moments of a thousand in a longer gap.
inline constexpr std::uint64_t kLostInARow = 2;
/// The tombstones per connection: retired mappings remembered at
/// most, the oldest forgotten past them.
inline constexpr std::size_t kMaximumTombstones = 16'384;
/// Declarations a connection may leave unacknowledged before it is
/// declared nothing more: a second of publishes at 60 a second.
inline constexpr std::size_t kMostUnacknowledgedDeclarations = 64;
/// No place in a table by slot.
inline constexpr std::size_t kNowhere = SIZE_MAX;
/// Guaranteed commands of one connection that wait for a later tick, and the
/// bytes of their values: as many bytes as the transport takes in of one
/// connection while the server stands still.
inline constexpr std::size_t kMaximumCommandsWaiting = network::kMaximumQueuedEventRecords;
inline constexpr std::size_t kMaximumCommandBytesWaiting = kClientHolds;
/// The most bytes a declaration frame takes: its type and length, the
/// epoch, the first ID and the count as varints of up to eight bytes, and
/// whether the first is owned.
inline constexpr std::size_t kLargestDeclarationFrame = 1 + 1 + 8 + 8 + 8 + 1;
/// The least frame payload a connection may take: a declaration's, or a
/// retirement's epoch and one run, whatever their values.
inline constexpr std::size_t kLeastFramePayload = 8 + 8 + 8 + 1;

/// A control frame's bytes as the session writes it: its type, its length
/// and its payload.
[[nodiscard]] inline std::size_t frameBytes(network::ControlFrame type, std::size_t payload) noexcept {
    return network::varintSize(static_cast<std::uint64_t>(type)) + network::varintSize(payload) + payload;
}

/// Bytes a state datagram's framing takes around its payload, at most.
inline constexpr std::size_t kStateHeaderRoom = 4 * 8;
/// The most a state record's head takes before its value: two varints,
/// the entity's name and the component's, and the ticks it waited.
inline constexpr std::size_t kRecordHead = 11;

struct ReplicationServer::State {
    network::Sessions* sessions = nullptr;
    ServerReplicationSettings settings;
    std::map<std::uint64_t, Peer> peers;
    ServerReplicationStatistics statistics;
    /// The tick the last pump told, which input arriving then is before.
    std::uint64_t pumpTick = 0;
    /// The one the pumps told before it: the same tick is told until the World
    /// has run it, for as long as it stands.
    std::uint64_t tickBefore = 0;
    /// How long the pumps have found the World at `pumpTick`, and when the last did.
    execution::MonotonicDuration stood{};
    execution::MonotonicInstant pumped;
    std::uint32_t lastViewer = 0;
    std::vector<network::SessionEvent> events;

    // Resolved once the registry is frozen.
    std::vector<schema::ComponentRuntimeId> table;
    std::vector<schema::ComponentRuntimeId> playerComponents;
    std::optional<schema::ComponentRuntimeId> input;
    std::optional<schema::ComponentRuntimeId> perception;
    /// The rows of each table component, and those of the position interest
    /// goes by.
    std::vector<ChangedRows> rows;
    std::optional<ChangedRows> positions;
    std::size_t positionSize = 0;
    std::vector<schema::ComponentRuntimeId> reads;
    std::vector<std::unique_ptr<world::System>> systems;
    std::vector<schema::ComponentRuntimeId> inputWrites;
    /// Each predicted component's replication table index, in the game's
    /// order, and the fingerprint of that scope.
    std::vector<std::size_t> predicted;
    std::uint64_t scope = 0;
    std::vector<Divergence> divergences;
    std::vector<FallenBehind> fallenBehind;
    std::vector<std::span<const std::byte>> scopeValues;
    /// Players' commands checked and not yet taken by the game, and
    /// each one's connection: one gone by then is no one's to act on.
    std::vector<ReceivedCommand> commands;
    std::vector<std::uint64_t> commandConnections;
    /// Whose guaranteed commands were lost for want of room, each once.
    std::vector<network::ConnectionId> commandsLost;

    /// Every replicated value, encoded once and copied to each connection.
    KeptValues kept;
    /// The publishes counted, and what each of the last few found changed. A
    /// connection looks at that and at what it was not yet known to hold, not
    /// at every value it holds.
    std::uint64_t publishes = 0;
    struct Changed : KeptValues::Changes {
        std::uint64_t publish = 0;
        /// With interest, the entities that appeared, are elsewhere, or reach
        /// farther or less far.
        std::vector<world::EntityHandle> moved;
    };

    // Scratch reused every tick.
    /// One connection's entities gone or appeared since its last turn.
    std::vector<world::EntityHandle> comings;
    /// One connection's mappings to retire, by ID, and those retired.
    std::vector<std::pair<std::uint32_t, world::EntityHandle>> leaving;
    std::vector<world::EntityHandle> retiredNow;
    MappingRetirement retirement;
    std::deque<Changed> changed;
    /// The entities one connection's values are looked at for, and those
    /// it is still not known to hold all of.
    std::vector<world::EntityHandle> looking;
    std::vector<world::EntityHandle> unsettling;
    /// Values that name entities, encoded again for one connection.
    std::vector<std::byte> named;
    /// Whether each table component's codec names entities, known once.
    std::vector<std::uint8_t> naming;
    /// Whether each table component goes to its holder's connection alone.
    std::vector<std::uint8_t> ownOnly;
    /// Whether a client predicts it for its own player.
    std::vector<std::uint8_t> foretold;
    /// Which go beside `world::Jumps`, itself among them, and where that is;
    /// none where the game does not count jumps.
    std::vector<std::uint8_t> withJumps;
    std::optional<std::size_t> jumps;
    /// Where each slot's entity is, when interest is spatial, and the publish
    /// that last found it there.
    struct Place {
        world::EntityHandle entity;
        std::array<double, 3> at{};
        std::uint64_t seen = 0;
    };
    std::vector<Place> places;
    /// The version of the shapes' reach that `entities` holds.
    std::optional<std::uint64_t> reachVersion;
    /// The slots whose entity, or its place, is not what it was.
    SlotSet moved;
    /// The entity with replicated values in each slot, null where there is
    /// none, and where it is.
    struct PresentEntity {
        world::EntityHandle entity;
        bool located = false;
        std::array<double, 3> at{};
        /// How far its shape reaches from `at`, as the game's InterestReach
        /// says; nought for a point.
        double reach = 0;
    };
    std::vector<PresentEntity> entities;
    /// Present entities by interest cell, when interest is spatial:
    /// cells as wide as the entering radius and the reach a cell holds, so
    /// everything a viewer may enter is in the cells around its own. Cells are
    /// hashed into buckets, each a list of slots in no order, and one more
    /// bucket past the last holds those no cell does: those without a
    /// position, in every connection's interest, and those whose position is
    /// not finite or whose shape reaches farther than a cell holds. A bucket
    /// may hold several cells.
    struct Filed {
        std::size_t bucket = kNowhere;
        std::size_t next = kNowhere;
        std::size_t previous = kNowhere;
    };
    std::vector<Filed> filed;
    std::vector<std::size_t> buckets;
    std::size_t filedCount = 0;
    /// The district each slot's entity is of, and the version of the districts
    /// that says so.
    struct UnitMember {
        world::EntityHandle entity;
        std::size_t unit = kNowhere;
    };
    std::vector<UnitMember> unitAt;
    std::optional<std::uint64_t> unitsVersion;
    /// One connection's entities that may enter, by bucket, and those that
    /// do.
    std::vector<std::size_t> reachable;
    /// Those it has to ask about, where it need not ask about all.
    std::vector<world::EntityHandle> asked;
    std::vector<std::size_t> entering;
    /// Which entities the connection being published to holds: those
    /// marked `markNow`, which counts the connections published to.
    std::vector<std::uint64_t> heldMark;
    std::uint64_t markNow = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> inDatagram;
    /// Of those in the datagram, what is shown between two states and hangs on
    /// nothing; and who is shown late by it all.
    struct Between {
        Mapping* mapping = nullptr;
        bool place = false;
        std::uint64_t waited = 0;
        std::uint64_t before = 0;
    };
    std::vector<Between> betweenInDatagram;
    std::vector<std::uint32_t> lateInDatagram;
    std::vector<Hangers::Shown> hungShown;
    struct Candidate {
        std::uint64_t priority = 0;
        /// Its place in `kept`.
        std::size_t present = 0;
        /// Where a value that names entities was encoded for this
        /// connection in `named`.
        std::size_t named = 0;
        /// What its record takes.
        std::size_t bytes = 0;
        Mapping* mapping = nullptr;
        Says says = Says::Value;
        /// As its record says.
        std::uint64_t waited = 0;
        /// How many from this one on go in one datagram or not at all, for the
        /// first of them.
        std::size_t together = 1;
    };
    std::vector<Candidate> candidates;
    /// One entity's values that wait for their answer and may go again.
    std::vector<Candidate> resting;
    /// An entity's waiting values, next to one another among the candidates:
    /// sent together, so a client shows the entity from one tick.
    struct EntityWaiting {
        /// The longest wait among those that can go beside the player's.
        std::uint64_t priority = 0;
        std::size_t first = 0;
        std::size_t count = 0;
        /// What their records take.
        std::size_t bytes = 0;
        /// Of one that has not arrived, `Mapping::apart`.
        double apart = 0;
    };
    std::vector<EntityWaiting> entitiesWaiting;
    /// Those that have not arrived, where they go beside its budget.
    std::vector<EntityWaiting> unsentWaiting;
    /// What `joinBytesPerTick` has left: less than nought after a datagram
    /// larger than that, which the next ticks make up for.
    std::int64_t joinLeft = 0;
    /// How often any connection took of it.
    std::uint64_t joinTurns = 0;
    /// The connections in the order they are published to.
    std::vector<Peer*> turns;
    /// The kinds of attachment by their components' places in the table; and of
    /// each slot and kind, what `fits` found in which publish.
    struct Fastened {
        std::size_t attachment = 0;
        std::size_t pose = 0;
        Fastening rule;
    };
    std::vector<Fastened> fastened;
    struct Fit {
        std::uint64_t publish = 0;
        bool fits = false;
    };
    std::vector<Fit> fit;
    /// Where the entity's place is among the replicated components, and a value
    /// of it.
    std::optional<std::size_t> placeAt;
    std::vector<std::byte> placed;
    /// The values a publish sends, in order, and which begin a datagram.
    struct Laid {
        const Candidate* candidate = nullptr;
        bool begins = false;
    };
    std::vector<Laid> laid;
    std::vector<std::byte> records;
    std::vector<std::byte> datagram;
    std::vector<std::byte> frame;

    /// The frame's bytes, as the session writes it.
    std::size_t sendDeclaration(Peer& peer, MappingRun run, bool ownedFirst);
    std::size_t sendRetirement(Peer& peer);
    /// Retires `leaving` in ID order within the mapping budget, and leaves
    /// the rest retiring; the bytes sent, and whether any was left.
    std::size_t retireLeaving(Peer& peer, world::TickIndex tick, bool& unretired);

    void onFrame(world::World& world, Peer& peer, const network::SessionEvent& event);

    /// A strike against a peer whose payload was malformed; the one that strikes it out leaves it gone.
    void strike(Peer& peer);

    /// A connection that ended or was closed: its player leaves the World.
    void forget(world::World& world, std::map<std::uint64_t, Peer>::iterator peer);

    void onStateAck(Peer& peer, const network::SessionEvent& event);
    /// Counts a remembered datagram as lost: its values may go again, and it
    /// no longer fills the connection's window. A late answer still counts.
    void lose(Peer& peer, SentState& sent) const;
    /// The state bytes the connection may be sent this publish: its budget,
    /// or what is left of its window, but always a datagram's worth, so a
    /// client that answers nothing for a while still has its player's state
    /// the moment it is back.
    [[nodiscard]] std::size_t allowed(const Peer& peer) const noexcept;
    /// The most that may be under way to any connection.
    [[nodiscard]] std::size_t mostUnderWay() const noexcept;
    /// The ticks after which a value sent and unanswered goes again: as long
    /// as this connection's answers take, by the usual smoothing.
    [[nodiscard]] std::uint64_t waitOf(const Peer& peer) const noexcept;
    [[nodiscard]] std::uint64_t ticksASecond(const Peer& peer) const noexcept;
    /// How many ticks back `peer` may claim to have seen.
    /// The ticks of a player's lag that are made up for at the most.
    [[nodiscard]] double mostLagOf(const Peer& peer) const noexcept;
    [[nodiscard]] double furthestOf(const Peer& peer) const noexcept;

    void onInput(Peer& peer, const network::SessionEvent& event);

    void applyInputs(world::World& world);
    /// `inputSilenceMilliseconds` at the peer's tick rate, rounded up: how long
    /// a client is quiet before it counts as stalled, and how long the wait of a
    /// command for its tick is made up for in what it shoots at.
    [[nodiscard]] std::uint64_t silenceTicks(const Peer& peer) const noexcept;

    /// A consumed command's moment, checked when it arrived, kept within the
    /// skew of the lag its connection's claims have shown.
    [[nodiscard]] Perception
    perceived(Peer& peer, std::span<const std::byte> command, std::size_t wire, std::uint64_t arrived);

    /// Another World's values and places are no earlier state of the next
    /// one's.
    void forgetValues() noexcept;

    void publish(world::World& world, world::TickIndex tick);

    /// Brings `entities` up to the World: those `newest` says appeared or were
    /// gone, and those that are elsewhere than the publish before found them.
    void locate(world::World& world, Changed& newest);
    /// Reads the places of the rows that changed into `places`.
    void readPlaces(world::World& world);

    /// Files a slot's entity into the bucket its cell is in, or takes it out.
    void file(std::size_t slot);

    /// Reads which district each entity is of, once they changed.
    void readUnits();

    /// Fills `reachable` with what a connection whose player is at `viewer`
    /// may enter, in no order: what its player's cell and those around it
    /// hold, and every entity no cell holds.
    void reach(const std::array<double, 3>& viewer);

    /// The interest cell `at` is in.
    [[nodiscard]] std::array<std::int64_t, 3> cellAt(const std::array<double, 3>& at) const noexcept;

    /// Fills `asked` with every entity whose being in the reach of a
    /// connection may have changed since its last look, in entity order; false
    /// where that may be any.
    bool askFew(Peer& peer, const std::array<double, 3>* viewer, bool unitsChanged);

    /// Notes when each entity asked about has to be asked about again: those
    /// `asked`, or with `everything` all it holds and all in `reachable`.
    void noteNearness(Peer& peer, const std::array<double, 3>* viewer, bool everything);

    /// Which districts are in a connection's interest whose player is at
    /// `viewer`: a persistent one always, another while its player is near
    /// any of its entities' shapes.
    bool unitsFor(Peer& peer, const std::array<double, 3>* viewer);

    /// The district `entity` is of, or kNowhere.
    [[nodiscard]] std::size_t unitOf(world::EntityHandle entity) const noexcept;

    /// Where a connection's player is, if it has a position.
    [[nodiscard]] const std::array<double, 3>* locationOf(world::EntityHandle entity) const noexcept;

    /// Whether `entity` is in the interest of a connection whose player is
    /// at `viewer`; `mapped` says whether it already is, and so whether it
    /// is held to the leaving radius or the entering one.
    [[nodiscard]] bool relevant(const Peer& peer,
                                const std::array<double, 3>* viewer,
                                const PresentEntity& entity,
                                bool mapped) const noexcept;

    [[nodiscard]] bool isPresent(world::EntityHandle entity) const noexcept;

    /// Where `entity` is in `entities`, which is its slot, or kNowhere.
    [[nodiscard]] std::size_t presentIndex(world::EntityHandle entity) const noexcept;

    void sendPace(Peer& peer);

    /// The checksum record: looked at only within the rate
    /// limit, checked against the server's own checksum at its tick, and a
    /// mismatch recorded and counted, never acted on.
    void onChecksum(Peer& peer, const network::SessionEvent& event);
    /// A record on the game's command lane: checked by kind and size, and
    /// held for the game unless the connection has too many waiting.
    /// A command from the game's lane, or `unreliable` from a datagram;
    /// one that came the way its kind does not travel strikes.
    void onCommand(Peer& peer, std::uint64_t kind, std::vector<std::byte> value, bool unreliable);
    /// Whether this tick takes one more command of `peer`.
    [[nodiscard]] bool takesCommand(Peer& peer) const noexcept;
    void takeCommand(Peer& peer, PostedCommand command);
    /// What waited for its turn, before anything that arrives now.
    void takeWaitingCommands();
    /// A guaranteed command that finds no room to wait is lost.
    void loseCommand(Peer& peer);
    /// Tells the sessions how many more commands of each connection there is room for.
    void limitCommands();
    void onUnreliableCommand(Peer& peer, const network::SessionEvent& event);

    /// The server's own checksum of the connection's predicted scope at the
    /// tick it publishes: its player's values as this tick encoded them.
    void keepChecksum(Peer& peer, world::TickIndex tick);

    void publishTo(Peer& peer, world::TickIndex tick);
    /// The pose, by its place in the table, that is just what the entity's
    /// attachment gives and what the connection can work out; and whether it is
    /// left to it: once it was heard to hold an attachment to the same carrier,
    /// and to know that the pose hangs.
    struct Hanging {
        std::size_t pose = 0;
        bool left = false;
    };
    [[nodiscard]] std::optional<Hanging> hangs(const Peer& peer, world::EntityHandle entity, const Mapping& held);
    /// A value goes out: where it is an attachment, the carrier it names to the
    /// client is noted, and since when.
    void noteCarrier(const Peer& peer, Mapping& mapping, const KeptValues::Value& value, world::TickIndex tick) const;
    /// Notes what the client shows late once the datagram laid out is there, as
    /// it does that itself (`Hangers`, `LateStates`).
    void noteLate(Peer& peer, world::TickIndex tick);
    /// How long the entity's pose waited, for one whose client has it by what it
    /// hangs on: since that one's changed, or since its own is another, but the
    /// client was told of either since.
    [[nodiscard]] std::uint64_t
    waitsHungSince(const Peer& peer, const Mapping& held, std::size_t pose, std::uint64_t since) const;
    /// Whether the entity's pose is the one its attachment gives, in the bytes
    /// a client is sent. Asked once a publish, whoever asks.
    [[nodiscard]] bool fits(world::EntityHandle entity, std::size_t kind);
    /// How far the entity stands from the player, squared: less than nought for
    /// one that stands nowhere, and beyond all for one whose place is no number.
    [[nodiscard]] double apartOf(world::EntityHandle entity, world::EntityHandle player);
    [[nodiscard]] std::optional<std::array<double, 3>> standsAt(world::EntityHandle entity);
    /// What of entities that have not arrived a publish may take to the
    /// connection.
    [[nodiscard]] std::size_t joinRoom(const Peer& peer, std::uint64_t waited) const noexcept;
    /// What a publish that held `allowed` bytes left waiting, if it did, and
    /// whether the connection is behind.
    void noteWaiting(Peer& peer, world::TickIndex tick, std::size_t allowed, bool deferred);
    /// Where the count of jumps waits among one entity's values, puts beside
    /// it what a client shows between two states, to go in one datagram or not
    /// at all: a count without its pose tells of the jump too early, and a pose
    /// without its count is slid to. Not where they take more than `room`,
    /// which no publish would ever send.
    void tieJumps(std::span<Candidate> values, std::size_t room) const;
};

} // namespace rawframe::world_replication
