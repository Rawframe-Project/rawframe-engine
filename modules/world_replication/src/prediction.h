#pragma once

// The client's prediction bookkeeping: commands by input tick, predicted
// state by input tick, comparison, rollback, and resimulation.

#include "rawframe/world_replication/prediction.h"

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::world_replication {

/// What a state says of one predicted component: nothing, its value, or that the
/// player does not have it.
using Told = std::optional<std::optional<std::span<const std::byte>>>;

class Prediction {
public:
    /// `inputAt` is the input among the predicted components, none where it is
    /// not one of them.
    Prediction(PredictionSettings settings, std::size_t inputSize, std::optional<std::size_t> inputAt = std::nullopt);

    /// The command for input `tick`: kept for resimulation and, once the
    /// player's state is known, predicted with every tick before it.
    void command(std::uint64_t tick, std::span<const std::byte> value);
    /// The server's values for some predicted components of the player,
    /// after consuming input `consumed`, in `predicted` order. With `whole`, the
    /// server says one that is not in this state is as it was last heard, which
    /// is compared too.
    /// True when they confirmed the prediction, whose state is then
    /// `confirmed()`.
    bool authoritative(std::uint64_t consumed, std::span<const Told> values, bool whole);
    /// Every predicted component's value, in memory layout, at the last
    /// confirmed input tick, and none for one the player did not have. After a confirmation of the whole state, it is
    /// the server's there: what a checksum record hashes.
    [[nodiscard]] const std::vector<std::optional<std::vector<std::byte>>>& confirmed() const noexcept {
        return confirmed_;
    }
    /// What is predicted of the `index`th predicted component; nothing before the
    /// prediction has started.
    [[nodiscard]] Told current(std::size_t index) const;
    [[nodiscard]] std::size_t count() const noexcept {
        return settings_.predicted.size();
    }
    void reset();
    /// Input ticks in a second, told on admission, for the rollback alarm.
    void ticksPerSecond(std::uint64_t ticks) noexcept {
        ticksPerSecond_ = ticks == 0 ? 1 : ticks;
    }
    /// Called when prediction starts and before every resimulation, to
    /// give the predictor the neighborhood as last heard.
    void neighbors(std::function<void()> place) {
        place_ = std::move(place);
    }

    [[nodiscard]] const PredictionStatistics& statistics() const noexcept {
        return statistics_;
    }

private:
    /// Each predicted component's value, and none where the player has none.
    using State = std::vector<std::optional<std::vector<std::byte>>>;

    /// What the server applies at `tick`: its command, the last command held
    /// for up to `holdLast` ticks, or neutral.
    [[nodiscard]] std::vector<std::byte> commandFor(std::uint64_t tick) const;
    [[nodiscard]] State read() const;
    void write(const State& state);
    /// Predicts every tick after the newest predicted one through `through`.
    void advance(std::uint64_t through);
    /// The effect ledger: the last step's effects at `tick`,
    /// delivered, held, or recognized as already delivered.
    void emitted(std::uint64_t tick);
    /// Done with every effect at or before `tick`: those held for
    /// confirmation delivered if `confirmed`, dropped if not.
    void settle(std::uint64_t tick, bool confirmed);
    /// After a resimulation from `from`: what it no longer emitted is taken
    /// back.
    void takeBack(std::uint64_t from);
    void deliver(const PredictedEffect& effect);

    PredictionSettings settings_;
    std::size_t inputSize_;
    std::optional<std::size_t> inputAt_;
    std::map<std::uint64_t, std::vector<std::byte>> commands_;
    std::map<std::uint64_t, State> history_;
    /// What was last heard of each predicted component, if anything was.
    std::vector<std::optional<State::value_type>> known_;
    bool started_ = false;
    std::uint64_t predictedTick_ = 0;
    std::uint64_t newestCommand_ = 0;
    PredictionStatistics statistics_;
    State confirmed_;
    std::uint64_t ticksPerSecond_ = 60;
    /// The second of input ticks the rollback alarm counts in, its
    /// rollbacks, those by a command, and whether it has raised the alarm.
    std::uint64_t alarmSecond_ = 0;
    std::uint64_t secondRollbacks_ = 0;
    std::uint64_t secondByCommand_ = 0;
    bool alarmed_ = false;
    std::function<void()> place_;
    struct Ledgered {
        bool confirmedOnly = false;
        bool delivered = false;
        /// The resimulation pass that last emitted it.
        std::uint64_t pass = 0;
    };
    std::map<PredictedEffect, Ledgered> ledger_;
    std::uint64_t pass_ = 0;
};

} // namespace rawframe::world_replication
