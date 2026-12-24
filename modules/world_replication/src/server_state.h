#pragma once

// The replication server's state, private to it: what it keeps of each
// connection and of the World between ticks. Input and admission are in
// server.cpp, publishing committed state to every connection in publish.cpp.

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
/// the entity's name and the component's.
inline constexpr std::size_t kRecordHead = 10;

struct ReplicationServer::State {
    network::Sessions* sessions = nullptr;
    ServerReplicationSettings settings;
    std::map<std::uint64_t, Peer> peers;
    ServerReplicationStatistics statistics;
    /// The tick the last pump told, which input arriving then is before.
    std::uint64_t pumpTick = 0;
    std::uint32_t lastViewer = 0;
    std::vector<network::SessionEvent> events;

    // Resolved once the registry is frozen.
    std::vector<schema::ComponentRuntimeId> table;
    std::vector<schema::ComponentRuntimeId> playerComponents;
    std::optional<schema::ComponentRuntimeId> input;
    std::optional<schema::ComponentRuntimeId> perception;
    std::vector<world::ColumnQuery> queries;
    std::optional<world::ColumnQuery> positions;
    std::size_t positionSize = 0;
    std::vector<schema::ComponentRuntimeId> reads;
    std::vector<std::unique_ptr<world::System>> systems;
    std::vector<schema::ComponentRuntimeId> inputWrites;
    /// Each predicted component's replication table index, in the game's
    /// order, and the fingerprint of that scope.
    std::vector<std::size_t> predicted;
    std::uint64_t scope = 0;
    std::vector<Divergence> divergences;
    std::vector<std::span<const std::byte>> scopeValues;
    /// Players' commands checked and not yet taken by the game, and
    /// each one's connection: one gone by then is no one's to act on.
    std::vector<ReceivedCommand> commands;
    std::vector<std::uint64_t> commandConnections;

    // Scratch reused every tick. Every replicated value is encoded once per
    // tick, in entity then component order, and copied to each connection.
    struct PresentValue {
        world::EntityHandle entity;
        std::size_t component = 0;
        std::size_t offset = 0;
        std::size_t length = 0;
        /// The value in memory, while publish runs, and its row there.
        const std::byte* source = nullptr;
        std::size_t row = 0;
        /// Taken from the publish before, its block untouched since: the
        /// same value, neither encoded nor compared again.
        bool dormant = false;
    };
    std::vector<PresentValue> present;
    /// The values as the queries gave them, before they are in order, and
    /// the publish before's.
    std::vector<PresentValue> gathered;
    std::vector<PresentValue> previousGathered;
    /// Each replicated component's blocks of rows as a publish found them, in
    /// table, archetype, then row order: the version the World gave, and the
    /// run of `gathered` its values took. One whose version has not moved
    /// since the publish before is dormant: its values are that publish's.
    struct BlockSeen {
        std::size_t component = 0;
        std::size_t archetype = 0;
        std::size_t block = 0;
        std::uint64_t version = 0;
        std::size_t first = 0;
        std::size_t count = 0;
    };
    std::vector<BlockSeen> blocks;
    std::vector<BlockSeen> previousBlocks;
    /// Where each slot's values start in `present`, and one past the last
    /// slot; and the next place for each while they are put in order.
    std::vector<std::size_t> valuesAt;
    std::vector<std::size_t> filling;
    std::vector<std::byte> encoded;
    /// The publish before's values, to find which changed; the
    /// publishes counted; and for each of the last few, the entities with
    /// a value that changed or appeared in it, or that names entities, in
    /// entity order. A connection looks at those and at what it was not
    /// yet known to hold, not at every value it holds.
    std::vector<PresentValue> previousPresent;
    std::vector<std::byte> previousEncoded;
    std::uint64_t publishes = 0;
    struct Changed {
        std::uint64_t publish = 0;
        std::vector<world::EntityHandle> entities;
        /// The entities that appeared and that were gone in it.
        std::vector<world::EntityHandle> appeared;
        std::vector<world::EntityHandle> gone;
    };
    /// The publish before's entities, in slot order.
    std::vector<world::EntityHandle> previousEntities;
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
    /// Which go beside `world::Jumps`, itself among them, and where that is;
    /// none where the game does not count jumps.
    std::vector<std::uint8_t> withJumps;
    std::optional<std::size_t> jumps;
    /// Every positioned entity, when interest is spatial, and where each is
    /// in it by slot.
    struct Located {
        world::EntityHandle entity;
        std::array<double, 3> at{};
    };
    std::vector<Located> located;
    std::vector<std::size_t> locatedAt;
    /// Every entity with a replicated value, in entity order, and where it
    /// is: what each connection's mappings are walked along.
    struct PresentEntity {
        world::EntityHandle entity;
        bool located = false;
        std::array<double, 3> at{};
        /// How far its shape reaches from `at`, as the game's InterestReach
        /// says; nought for a point.
        double reach = 0;
    };
    std::vector<PresentEntity> entities;
    /// Where each slot's entity is in `entities`, or nowhere.
    std::vector<std::size_t> entityAt;
    /// Positioned entities by interest cell, when interest is spatial:
    /// cells as wide as the entering radius and the reach a cell holds, so
    /// everything a viewer may enter is in the cells around its own. Cells are hashed into
    /// buckets; `bucketed` holds indices into `entities`, bucket by bucket
    /// and in entity order within one, and `bucketAt` where each bucket
    /// starts, with one past the last. A bucket may hold several cells.
    std::vector<std::size_t> bucketed;
    std::vector<std::size_t> bucketAt;
    std::vector<std::size_t> bucketOf;
    std::size_t bucketMask = 0;
    /// Indices into `entities` of those no cell holds: those without a
    /// position, in every connection's interest, and those whose position
    /// is not finite or whose shape reaches farther than a cell holds,
    /// looked at by every connection.
    std::vector<std::size_t> unplaced;
    /// The district each entity is of, by slot, or kNowhere.
    std::vector<std::size_t> unitAt;
    /// One connection's entities that may enter, by bucket, and those that
    /// do.
    std::vector<std::size_t> reachable;
    std::vector<std::size_t> entering;
    /// Which entities the connection being published to holds: those
    /// marked `markNow`, which counts connections through a tick.
    std::vector<std::uint64_t> heldMark;
    std::uint64_t markNow = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> inDatagram;
    struct Candidate {
        std::uint64_t priority = 0;
        std::size_t present = 0;
        /// Where a value that names entities was encoded for this
        /// connection in `named`.
        std::size_t named = 0;
        /// What its record takes.
        std::size_t bytes = 0;
        Mapping* mapping = nullptr;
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
    };
    std::vector<EntityWaiting> entitiesWaiting;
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
    static void lose(Peer& peer, SentState& sent);
    /// The state bytes the connection may be sent this publish: its budget,
    /// or what is left of its window, but always a datagram's worth, so a
    /// client that answers nothing for a while still has its player's state
    /// the moment it is back.
    [[nodiscard]] std::size_t allowed(const Peer& peer) const noexcept;
    /// The ticks after which a value sent and unanswered goes again: as long
    /// as this connection's answers take, by the usual smoothing.
    [[nodiscard]] std::uint64_t waitOf(const Peer& peer) const noexcept;
    [[nodiscard]] std::uint64_t ticksASecond(const Peer& peer) const noexcept;
    /// How many ticks back `peer` may claim to have seen.
    [[nodiscard]] double furthestOf(const Peer& peer) const noexcept;

    void onInput(Peer& peer, const network::SessionEvent& event);

    void applyInputs(world::World& world);
    /// The input age at the peer's tick rate: the server
    /// ticks a command may wait from its arrival, rounded up.
    [[nodiscard]] std::uint64_t maximumAgeTicks(const Peer& peer) const noexcept;

    /// A consumed command's moment, checked when it arrived, kept within the
    /// skew of the lag its connection's claims have shown.
    [[nodiscard]] Perception
    perceived(Peer& peer, std::span<const std::byte> command, std::size_t wire, std::uint64_t arrived);

    void publish(world::World& world, world::TickIndex tick);

    /// Keeps which entities' values changed since the publish before,
    /// and which appeared and were gone, as `changed`'s
    /// newest.
    void noteChanges();

    void locate(world::World& world);

    /// Files `entities` into `cells` and `unplaced`.
    void cellEntities();

    /// Fills `reachable` with what a connection whose player is at `viewer`
    /// may enter, in no order: what its player's cell and those around it
    /// hold, and every entity no cell holds.
    void reach(const std::array<double, 3>& viewer);

    /// Which districts are in a connection's interest whose player is at
    /// `viewer`: a persistent one always, another while its player is near
    /// any of its entities' shapes.
    void unitsFor(Peer& peer, const std::array<double, 3>* viewer);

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

    /// Where `entity` is in `entities` this tick, or kNowhere.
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
    void onUnreliableCommand(Peer& peer, const network::SessionEvent& event);

    /// The server's own checksum of the connection's predicted scope at the
    /// tick it publishes: its player's values as this tick encoded them.
    void keepChecksum(Peer& peer, world::TickIndex tick);

    void publishTo(Peer& peer, world::TickIndex tick);
    /// Where the count of jumps waits among one entity's values, puts beside
    /// it what a client shows between two states, to go in one datagram or not
    /// at all: a count without its pose tells of the jump too early, and a pose
    /// without its count is slid to. Not where they take more than `room`,
    /// which no publish would ever send.
    void tieJumps(std::span<Candidate> values, std::size_t room) const;
};

} // namespace rawframe::world_replication
