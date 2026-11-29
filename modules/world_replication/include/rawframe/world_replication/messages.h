#pragma once

// A game's guaranteed messages: a server system sends a player, or many, a
// value of a type the game declares; it arrives in the order sent, on the
// game's event lane, once the tick that sent
// it has committed. Messages to a player who is not connected are counted
// and go nowhere: the promise is to a connection, not to an identity.

#include "rawframe/network/close.h"
#include "rawframe/network/session.h"
#include "rawframe/schema/stable_id.h"
#include "rawframe/world/entity.h"
#include "rawframe/world/time.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rawframe::world_replication {

/// How a game's message or command travels.
enum class Delivery : std::uint8_t {
    /// On its event lane: in order, and never lost while the connection
    /// lasts.
    Guaranteed,
    /// In a datagram of its own: lost when the datagram is, never repeated,
    /// and taken at most once.
    Unreliable,
    /// As Unreliable, and one older than the newest of its kind taken is
    /// dropped: the newest value wins.
    UnreliableOrdered,
};

/// The game's event lane. Lane nought is kept for the engine's own.
inline constexpr std::uint64_t kGameMessageLane = 1;

/// The lane both sides declare for a game whose largest message is `record`
/// bytes, 1 to network::kMaximumEventRecord.
[[nodiscard]] inline network::EventLaneDeclaration gameMessageLane(std::size_t record) noexcept {
    return {.id = kGameMessageLane, .fromServer = true, .maximumRecord = record};
}

/// The game's command lane: a client's commands to the server, on
/// the lane both sides declare when the game has commands, whose records
/// are at most the largest command.
inline constexpr std::uint64_t kGameCommandLane = 2;

[[nodiscard]] inline network::EventLaneDeclaration gameCommandLane(std::size_t record) noexcept {
    return {.id = kGameCommandLane, .fromServer = false, .maximumRecord = record};
}

/// A command a client's sample sent in a tick: which of the game's
/// commands, by its place among them, and its value's bytes.
struct PostedCommand {
    std::uint32_t kind = 0;
    std::vector<std::byte> value;
};

/// A command a server took from a player's connection, checked: whose,
/// which, its value, and the tick whose systems first read it.
struct ReceivedCommand {
    world::EntityHandle player;
    std::uint32_t kind = 0;
    std::vector<std::byte> value;
    world::TickIndex tick;
};

/// The engine's own lane, which both sides always declare: a session's
/// termination.
[[nodiscard]] inline network::EventLaneDeclaration engineLane() noexcept {
    return {.id = network::kEngineLane, .fromServer = true, .maximumRecord = network::kMaximumEngineRecord};
}

/// A session a server's systems ended: whose, and the words for them.
struct PostedTermination {
    world::EntityHandle player;
    std::string note;
};

/// Whom a game message goes to. Each connection it reaches gets it once.
enum class Audience : std::uint8_t {
    /// The player whose entity is `player`.
    Player,
    /// Every connected player.
    Everyone,
    /// Every player whose connection holds the entity `player` in its
    /// interest, and that entity's own player if it is one.
    Seeing,
    /// Every connected player whose entity holds the component `holding`.
    Holding,
};

/// What a server's systems sent in a tick: to whom, which of the
/// game's messages, by its place among them, and its value's bytes.
struct PostedMessage {
    world::EntityHandle player;
    std::uint32_t kind = 0;
    std::vector<std::byte> value;
    Audience audience = Audience::Player;
    schema::ComponentTypeId holding;
};

struct ReceivedMessage {
    std::uint32_t kind = 0;
    std::vector<std::byte> value;
};

/// Where a client's received messages go, in the order they arrived.
class MessageSink {
public:
    MessageSink() = default;
    MessageSink(const MessageSink&) = delete;
    MessageSink& operator=(const MessageSink&) = delete;
    virtual ~MessageSink() = default;

    virtual void deliver(ReceivedMessage message) noexcept = 0;
};

} // namespace rawframe::world_replication
