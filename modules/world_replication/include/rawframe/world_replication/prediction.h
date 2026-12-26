#pragma once

// Client prediction: a client runs the game's
// predicted systems over its own player from its own input, ahead of the
// server, and compares what it predicted with the server's state for the same
// input tick, bit for bit. Equal, the prediction is confirmed; unequal, the
// player goes back to the server's values and every later input is simulated
// again. There is no correction message: corrections are the ordinary state
// records, and the dedicated server predicts nothing.

#include "rawframe/result/result.h"
#include "rawframe/schema/component.h"
#include "rawframe/world/time.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::world_replication {

/// One value of another entity the client mirrors, by its NetEntityId.
struct NeighborValue {
    std::uint32_t entity = 0;
    schema::ComponentTypeId component;
    std::span<const std::byte> value;
};

/// A presentation effect a predicted system emitted in one step: its kind, by its place among the game's effect
/// kinds; the stable identity of the system that emitted it; and its place
/// among that system's emissions in the step.
struct StepEffect {
    std::uint32_t kind = 0;
    std::uint32_t system = 0;
    std::uint32_t ordinal = 0;
};

/// The effect identity: a step's effect at the input tick it was
/// predicted for. An exact resimulation emits the same identities.
struct PredictedEffect {
    std::uint64_t tick = 0;
    std::uint32_t system = 0;
    std::uint32_t kind = 0;
    std::uint32_t ordinal = 0;

    friend auto operator<=>(const PredictedEffect&, const PredictedEffect&) = default;
};

/// When presentation hears of an effect: at once, and told if a
/// resimulation takes it back; or only once the server's state confirms its
/// tick, and never taken back.
enum class EffectClass : std::uint8_t {
    Predicted,
    ConfirmedOnly,
};

/// Where a client's predicted effects go: each delivered once however many
/// times resimulation emits it, and a delivered one that a resimulation no
/// longer emits cancelled once. Presentation decides what either means.
class EffectSink {
public:
    EffectSink() = default;
    EffectSink(const EffectSink&) = delete;
    EffectSink& operator=(const EffectSink&) = delete;
    virtual ~EffectSink() = default;

    virtual void deliver(const PredictedEffect& effect) noexcept = 0;
    virtual void cancel(const PredictedEffect& effect) noexcept = 0;
};

/// A game's predicted systems over one entity, the connection's own player.
/// Values are in memory layout.
class Predictor {
public:
    Predictor() = default;
    Predictor(const Predictor&) = delete;
    Predictor& operator=(const Predictor&) = delete;
    virtual ~Predictor() = default;

    /// The player's value of `component`, which has no bytes for a tag; none if
    /// the player does not have it.
    [[nodiscard]] virtual std::optional<std::span<const std::byte>>
    get(schema::ComponentTypeId component) const noexcept = 0;
    /// Gives the player this value of `component`, or with none takes it off.
    [[nodiscard]] virtual result::Status set(schema::ComponentTypeId component,
                                             std::optional<std::span<const std::byte>> value) = 0;
    /// Tick `tick`: `input` into the input component, then every predicted
    /// system in schedule order, as the server runs that tick, numbered as
    /// it numbers it, so a system reading the tick reads the same.
    [[nodiscard]] virtual result::Status step(std::span<const std::byte> input, world::TickIndex tick) = 0;
    /// The server's tick rate, told on admission before any step: what a
    /// tick's length is, for systems that integrate over time.
    virtual void rate(world::TickRate rate) noexcept = 0;
    /// The other entities the client mirrors, as last heard: their values of
    /// the neighborhood components, in entity then component order. They
    /// replace what the predictor held of other entities; the player's
    /// steps meet them, and they are never compared.
    [[nodiscard]] virtual result::Status place(std::span<const NeighborValue> values) = 0;
    /// The effects the last step emitted, in the order its systems emitted
    /// them; none by default.
    [[nodiscard]] virtual std::span<const StepEffect> effects() const noexcept {
        return {};
    }
};

struct PredictionSettings {
    /// Owned by the caller; outlives the client.
    Predictor* predictor = nullptr;
    /// The player's components the client predicts, all replicated.
    std::vector<schema::ComponentTypeId> predicted;
    /// Predicted ticks kept for comparison. At the cap the client stops
    /// predicting further ahead until the server catches up; it never
    /// extrapolates.
    std::size_t window = 64;
    /// Ticks the server holds the last command when the next is missing,
    /// before input goes neutral: the server's `inputHoldLast`.
    std::uint32_t holdLast = 4;
    /// Components of the other entities the client mirrors that the
    /// predictor is given, as last heard, when prediction starts and before
    /// every resimulation: what the player's own entity may meet.
    /// Replicated components; none gives the predictor nothing else.
    std::vector<schema::ComponentTypeId> neighborhood;
    /// The checksum_interval: a checksum record of the whole
    /// predicted scope every so many confirmed ticks; nought sends
    /// none.
    std::uint32_t checksumInterval = 60;
    /// The rollback_rate_alarm: rollbacks in one second of input
    /// ticks past which the second is counted as pathological.
    /// Rollback itself is normal; this marks a client rolling back far more
    /// than predicting.
    std::uint32_t rollbackAlarm = 30;
    /// Where effects go, owned by the caller and outliving the client; none
    /// sends them nowhere. Each kind's class, by kind, the kinds past it
    /// being predicted.
    EffectSink* effects = nullptr;
    std::vector<EffectClass> effectClasses;
    /// The effect_ledger_max: effect identities remembered, the
    /// oldest forgotten past it. At least the prediction window's.
    std::size_t effectLedger = 1024;
    /// The divergence drill, for development builds only: one bit of
    /// every state hashed is flipped, so the server must find each record
    /// diverged.
    bool divergenceDrill = false;
    /// The development capture: the latest checksum records
    /// are kept with what they hashed, to be set beside the server's side
    /// of a divergence. Never in a shipping build.
    bool captureChecksums = false;
};

/// A checksum record as the client made it, kept for a development capture.
struct ChecksumCapture {
    std::uint64_t tick = 0;
    std::uint64_t checksum = 0;
    /// Each predicted component's wire form as hashed, in the scope's order.
    std::vector<std::vector<std::byte>> values;
};

/// Checksum records kept for a capture: the latest, the oldest dropped.
inline constexpr std::size_t kChecksumsCaptured = 64;

struct PredictionStatistics {
    std::uint64_t predictedTicks = 0;
    /// Server states that matched the prediction for their input tick.
    std::uint64_t confirmed = 0;
    /// Server states that did not, and the ticks simulated again after them.
    std::uint64_t rollbacks = 0;
    /// Those where the server had not played the client's command for the tick:
    /// it came too late, was lost, or was not made yet. The others are what the
    /// two computed differently. Told apart where the game predicts its input
    /// component.
    std::uint64_t rollbacksByCommand = 0;
    std::uint64_t resimulatedTicks = 0;
    /// Commands not predicted because the window was full.
    std::uint64_t stalled = 0;
    /// Steps a predicted system refused; the player then waits for the server.
    std::uint64_t failedSteps = 0;
    /// Checksum records sent.
    std::uint64_t checksumsSent = 0;
    /// Seconds of input ticks with more rollbacks than the alarm allows.
    std::uint64_t rollbackAlarms = 0;
    /// Of the rollbacks that raised the last alarm, those by a command.
    std::uint64_t alarmByCommand = 0;
    /// Effects delivered, emitted again by a resimulation and so not,
    /// cancelled, and held for confirmation then dropped unconfirmed or
    /// forgotten past the ledger's bound.
    std::uint64_t effectsDelivered = 0;
    std::uint64_t effectsSuppressed = 0;
    std::uint64_t effectsCancelled = 0;
    std::uint64_t effectsDropped = 0;
};

} // namespace rawframe::world_replication
