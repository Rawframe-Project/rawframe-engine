#pragma once

#include "rawframe/composition/participant.h"
#include "rawframe/network/admission.h"
#include "rawframe/schema/component.h"
#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/fastening.h"
#include "rawframe/world_replication/messages.h"
#include "rawframe/world_replication/perception.h"
#include "rawframe/world_replication/prediction.h"
#include "rawframe/world_replication/server.h"

#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace rawframe::world_replication {

/// What a game replicates, as the participant that loaded the game says:
/// every component (so a client World can hold the same registry), the
/// replication table, what a player starts with, where its input goes, its
/// interest, and the game's exact identity for admission.
class ReplicationPlan {
public:
    ReplicationPlan() = default;
    ReplicationPlan(const ReplicationPlan&) = delete;
    ReplicationPlan& operator=(const ReplicationPlan&) = delete;
    virtual ~ReplicationPlan() = default;

    [[nodiscard]] virtual std::span<const schema::ComponentDescriptor> components() const noexcept = 0;
    [[nodiscard]] virtual const ReplicationTable& table() const noexcept = 0;
    [[nodiscard]] virtual std::span<const schema::ComponentTypeId> playerComponents() const noexcept = 0;
    [[nodiscard]] virtual const std::optional<ComponentCodec>& input() const noexcept = 0;
    [[nodiscard]] virtual network::Fingerprint game() const noexcept = 0;
    /// The player's components a client predicts; empty for a game that
    /// predicts nothing.
    [[nodiscard]] virtual std::span<const schema::ComponentTypeId> predictedComponents() const noexcept = 0;
    /// Components of other entities a predicting client steps its player
    /// among; empty for none.
    [[nodiscard]] virtual std::span<const schema::ComponentTypeId> nearbyComponents() const noexcept = 0;
    /// A predictor for one client, running the game's predicted systems;
    /// `unsupported` for a game that predicts nothing.
    [[nodiscard]] virtual result::Result<std::unique_ptr<Predictor>> predictor() const = 0;
    /// Each effect kind's class, by kind, for a predicting client's ledger;
    /// none for a game without effects.
    [[nodiscard]] virtual std::span<const EffectClass> effectClasses() const noexcept {
        return {};
    }
    /// The largest of the game's messages, in bytes, or nought for a game
    /// that sends none.
    [[nodiscard]] virtual std::size_t messageRecord() const noexcept {
        return 0;
    }
    /// Appends the messages the game's systems sent since last asked, in
    /// the order sent. Asked on the Host thread between ticks.
    virtual void takeMessages(std::vector<PostedMessage>& into) noexcept {
        static_cast<void>(into);
    }
    /// Appends the sessions the game's systems ended since last asked.
    /// Asked on the Host thread between ticks.
    virtual void takeTerminations(std::vector<PostedTermination>& into) noexcept {
        static_cast<void>(into);
    }
    /// Each of the game's commands' exact size, by its place among them,
    /// which a server checks every command it takes by; none for a game
    /// without commands.
    [[nodiscard]] virtual std::span<const std::size_t> commandSizes() const noexcept {
        return {};
    }
    /// How each of the game's messages and commands travels, by its place
    /// among them; empty for every one guaranteed.
    [[nodiscard]] virtual std::span<const Delivery> messageDeliveries() const noexcept {
        return {};
    }
    [[nodiscard]] virtual std::span<const Delivery> commandDeliveries() const noexcept {
        return {};
    }
    /// Hands the game's systems the commands a server took from its
    /// players, checked, each for the tick it names. On the Host thread
    /// between ticks.
    virtual void deliverCommands(std::span<const ReceivedCommand> commands) noexcept {
        static_cast<void>(commands);
    }
    /// The replicated components sent only to the connection whose player
    /// holds them; empty for a game that keeps none to its holder.
    [[nodiscard]] virtual std::span<const schema::ComponentTypeId> ownComponents() const noexcept {
        return {};
    }
    /// The components a client shows remote entities' values of between
    /// states; empty for a game that shows every state as it arrives.
    [[nodiscard]] virtual std::span<const schema::ComponentTypeId> interpolatedComponents() const noexcept = 0;
    /// What the game sets a `replication.*` key to, where the process is not
    /// configured with it; none for a key it leaves alone.
    [[nodiscard]] virtual std::optional<std::uint64_t> setting(std::string_view key) const noexcept {
        static_cast<void>(key);
        return std::nullopt;
    }
    /// Whether each command carries the moment its client saw.
    [[nodiscard]] virtual bool perceivedInput() const noexcept = 0;
    /// Who is sent what: none for a game whose every entity every
    /// connection sees.
    [[nodiscard]] virtual const std::optional<InterestSettings>& interest() const noexcept = 0;
    /// Where the game's entities stand, with an interest or without; none where
    /// none of what it replicates says so.
    [[nodiscard]] virtual std::optional<PlaceSettings> place() const {
        return std::nullopt;
    }
    /// The kinds of attachment among what the game replicates: none where it
    /// replicates none, or not the pose beside it.
    [[nodiscard]] virtual std::vector<Fastening> fastenings() const {
        return {};
    }
    /// The game's districts streamed as units, alive while the plan
    /// is; none for a game without them.
    [[nodiscard]] virtual const StreamedUnits* streamedUnits() const noexcept {
        return nullptr;
    }
    /// How far the game's entities reach from their positions, alive
    /// while the plan is; none for a game whose entities interest measures
    /// as points.
    [[nodiscard]] virtual const InterestReach* interestReach() const noexcept {
        return nullptr;
    }
    /// Entities one connection may have mapped at once, on both sides: a
    /// game every client sees whole may need more than most.
    [[nodiscard]] virtual std::size_t maximumMapped() const noexcept {
        return kMappedByDefault;
    }
    /// What the game's compensated queries gate by, from the server made
    /// for it until that server goes (null).
    virtual void attach(const InterestHistory* history) noexcept = 0;
    /// The game's own admission rule, asked on the Host thread
    /// after the engine's checks: a rejection, or none to admit.
    [[nodiscard]] virtual std::optional<network::Reject> admit(const network::Hello& hello,
                                                               std::uint64_t from) noexcept = 0;
};

inline constexpr composition::Capability<ReplicationPlan> kReplicationPlan{"rawframe.replication.plan"};

/// The fingerprint of a replication table: every component's identity, size,
/// and fields in order. Both sides must replicate exactly the same way.
[[nodiscard]] network::Fingerprint tableFingerprint(const ReplicationTable& table) noexcept;

} // namespace rawframe::world_replication
