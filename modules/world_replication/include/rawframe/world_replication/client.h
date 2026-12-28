#pragma once

// The receiving side of replication: a client World that mirrors what the
// server replicates, and the client's input sent as input windows. Mapped
// entities are made and removed between local ticks, as the server declares
// and retires them; a state datagram is decoded whole and staged before any
// of it is applied, and a value older than the one already applied is not.
// Remote entities' interpolated components are shown a little in the past,
// between two received states, and what else changes tick by tick a tick
// late, between its last two values (interpolation.h).

#include "rawframe/network/session.h"
#include "rawframe/result/result.h"
#include "rawframe/world/world.h"
#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/fastening.h"
#include "rawframe/world_replication/interpolation.h"
#include "rawframe/world_replication/joining.h"
#include "rawframe/world_replication/messages.h"
#include "rawframe/world_replication/prediction.h"
#include "rawframe/world_replication/records.h"
#include "rawframe/world_replication/server.h"
#include "rawframe/world_replication/shown_instead.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace rawframe::world_replication {

struct ClientReplicationSettings {
    /// The same table the server replicates with.
    ReplicationTable table;
    /// The input component's codec, when the game takes input.
    std::optional<ComponentCodec> input;
    /// Each command carries the moment shown when it was given: the one
    /// interpolation shows, or the newest state without it.
    bool perception = false;
    /// Entities mirrored at once.
    std::size_t maximumMapped = kMappedByDefault;
    /// Predicting the player's own components from its own input; none
    /// shows the server's state only.
    std::optional<PredictionSettings> prediction;
    /// Showing remote entities between states; none shows each state as
    /// it arrives.
    std::optional<InterpolationSettings> interpolation;
    /// Showing the player's own values between their last two ticks, and,
    /// with no interpolation, every entity's; none shows each as it arrives
    /// or is predicted.
    std::optional<TickBlendSettings> tickBlend;
    /// Where the game's messages go, when it sends any; the sessions
    /// must declare its lane. Outlives the client.
    MessageSink* messages = nullptr;
    /// How each of the game's messages and commands travels, by its place
    /// among them; one past the end is guaranteed.
    std::vector<Delivery> messageDeliveries;
    std::vector<Delivery> commandDeliveries;
    /// The kinds of attachment among what replicates, as the server has them.
    std::vector<Fastening> fastenings;
};

struct ClientReplicationStatistics {
    std::uint64_t stateDatagrams = 0;
    std::uint64_t recordsApplied = 0;
    /// Older than what was already applied for that entity and component.
    std::uint64_t recordsStale = 0;
    /// Poses of what hangs on another, worked out in place of being sent.
    std::uint64_t posesWorkedOut = 0;
    /// Naming an entity with no live mapping: never buffered.
    std::uint64_t recordsUnmapped = 0;
    /// Refused whole: wrong epoch or malformed.
    std::uint64_t datagramsRefused = 0;
    std::uint64_t inputWindowsSent = 0;
    /// Input samples left unlabelled to bring input that arrives far early
    /// back toward the target lead.
    std::uint64_t samplesHeldBack = 0;
    std::uint64_t acknowledgementsSent = 0;
    /// Game messages received.
    std::uint64_t messagesReceived = 0;
    /// Unreliable game messages dropped: already taken, older than the
    /// newest of an ordered kind, of a kind not sent unreliably, or
    /// malformed.
    std::uint64_t messagesDropped = 0;
    /// The player's commands sent on the game's command lane.
    std::uint64_t commandsSent = 0;
};

class ReplicationClient {
public:
    /// `sessions` is a client's; `world` is the mirror, whose registry holds
    /// every table component. Both must outlive this.
    [[nodiscard]] static result::Result<std::unique_ptr<ReplicationClient>>
    create(network::Sessions& sessions, world::World& world, ClientReplicationSettings settings);
    ~ReplicationClient();

    /// Asks `endpoint` to admit this client; asked again after a refusal or
    /// the end of a session, what the server said then is forgotten, and a
    /// session it admits starts as the first did.
    [[nodiscard]] result::Status connect(const network::Endpoint& endpoint, const network::Hello& hello);

    /// Between local ticks: drains the session and applies what arrived.
    void pump();

    /// What a picture shows in the stead of the mirrored entities' own values,
    /// put back before anything is heard, sampled or predicted.
    [[nodiscard]] ShownInstead& instead() noexcept;

    [[nodiscard]] bool admitted() const noexcept;
    /// What the server granted, once admitted.
    [[nodiscard]] const std::optional<network::Accept>& accept() const noexcept;
    /// Why the server refused this client, if it did.
    [[nodiscard]] std::optional<network::RejectReason> rejection() const noexcept;
    /// What the server said beside it, empty for nothing: a stranger's words.
    [[nodiscard]] std::string_view rejectionSaid() const noexcept;
    /// Whether the server said it is stopping.
    [[nodiscard]] bool serverStopping() const noexcept;
    /// Why the server ended this session, if it did.
    [[nodiscard]] const std::optional<network::Termination>& termination() const noexcept;
    /// Whether the session is over, admitted or not.
    [[nodiscard]] bool ended() const noexcept;
    /// The mirror of the entity this client plays, once declared.
    [[nodiscard]] world::EntityHandle owned() const noexcept;
    /// How much of the World it joined is on its way still.
    [[nodiscard]] Joining joining() const noexcept;
    /// The newest server tick applied.
    [[nodiscard]] std::uint64_t serverTick() const noexcept;
    /// The server tick the World is shown at, as of the last pump: the one
    /// remote entities are shown at with interpolation, or the newest
    /// applied. Never past the newest applied, as when a paused server sends
    /// none, and never back within a session; nought before the first.
    [[nodiscard]] std::uint64_t shownTick() const noexcept;
    /// The same with its part of a tick, as of the last pump, which placed
    /// the remote entities at it. Never back within a session: it stands, as
    /// they do, when interpolation finds the network slower than it was, or
    /// the server paused. None before the
    /// session's first state, whose tick may be hours into the game.
    [[nodiscard]] std::optional<double> shownMoment() const noexcept;

    /// The newest tick whose input the server has played, sent or not, and
    /// whether or not the player had an input component to take it.
    [[nodiscard]] std::uint64_t consumedInputTick() const noexcept;
    /// Whether the server has said how early this session's input arrives.
    [[nodiscard]] bool paced() const noexcept;
    /// The tick the next input sampled is for.
    [[nodiscard]] std::uint64_t nextInputTick() const noexcept;
    /// No input is sampled for the ticks before `tick`: a client
    /// that knows its next command would reach the server after the tick it
    /// is for leaves those ticks out, and the server holds its last command
    /// over them. A tick at or before the next changes nothing.
    void skipInputTo(std::uint64_t tick) noexcept;

    /// The input for the next input tick, as a value of the input component
    /// (its in-memory bytes), sent with every command not yet consumed:
    /// `sampleInput`, then `sendInputWindow`.
    [[nodiscard]] result::Status submitInput(std::span<const std::byte> value);
    /// The input for the next input tick, labelled and predicted, not sent:
    /// a frame covering many ticks samples each and sends one window for
    /// them.
    [[nodiscard]] result::Status sampleInput(std::span<const std::byte> value);
    /// Every command not yet consumed, at most `kMaximumInputWindow`, in
    /// one input window; nothing when none waits.
    [[nodiscard]] result::Status sendInputWindow();
    /// One of the player's commands, on the game's command lane, which the
    /// sessions must declare; in the order sent, after the input it was
    /// sampled with.
    [[nodiscard]] result::Status sendCommand(const PostedCommand& command);

    [[nodiscard]] ClientReplicationStatistics statistics() const noexcept;
    /// All zero without prediction.
    [[nodiscard]] PredictionStatistics predictionStatistics() const noexcept;
    /// With `captureChecksums`, the latest checksum records sent, oldest
    /// first; else none.
    [[nodiscard]] std::vector<ChecksumCapture> checksumCaptures() const;
    /// The server tick remote entities are shown at, fractional; none
    /// without interpolation or before the first state.
    [[nodiscard]] std::optional<double> perceivedTick() const noexcept;
    /// All zero without interpolation and tick blending.
    [[nodiscard]] InterpolationStatistics interpolationStatistics() const noexcept;

    struct State;
    explicit ReplicationClient(std::unique_ptr<State> state) noexcept;

private:
    std::unique_ptr<State> state_;
};

} // namespace rawframe::world_replication
