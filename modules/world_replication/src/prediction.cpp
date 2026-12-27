#include "prediction.h"

#include <algorithm>
#include <iterator>

namespace rawframe::world_replication {

namespace {

std::optional<std::vector<std::byte>> owned(std::optional<std::span<const std::byte>> value) {
    return value.has_value() ? std::optional{std::vector<std::byte>{value->begin(), value->end()}} : std::nullopt;
}

std::optional<std::span<const std::byte>> viewed(const std::optional<std::vector<std::byte>>& value) {
    return value.has_value() ? std::optional{std::span<const std::byte>{*value}} : std::nullopt;
}

} // namespace

Prediction::Prediction(PredictionSettings settings, std::size_t inputSize, std::optional<std::size_t> inputAt)
    : settings_(std::move(settings)), inputSize_(inputSize), inputAt_(inputAt), known_(settings_.predicted.size()) {
}

void Prediction::reset() {
    ledger_.clear();
    commands_.clear();
    history_.clear();
    known_.assign(settings_.predicted.size(), {});
    started_ = false;
    predictedTick_ = 0;
    newestCommand_ = 0;
}

std::vector<std::byte> Prediction::commandFor(std::uint64_t tick) const {
    const auto kAfter = commands_.upper_bound(tick);
    if (kAfter != commands_.begin()) {
        const auto kAt = std::prev(kAfter);
        if (kAt->first == tick || tick - kAt->first <= settings_.holdLast) {
            return kAt->second;
        }
    }
    return std::vector<std::byte>(inputSize_, std::byte{0});
}

Prediction::State Prediction::read() const {
    State state;
    for (const schema::ComponentTypeId kComponent : settings_.predicted) {
        state.push_back(owned(settings_.predictor->get(kComponent)));
    }
    return state;
}

void Prediction::write(const State& state) {
    for (std::size_t index = 0; index < state.size(); ++index) {
        static_cast<void>(settings_.predictor->set(settings_.predicted[index], viewed(state[index])));
    }
}

void Prediction::advance(std::uint64_t through) {
    while (predictedTick_ < through) {
        if (history_.size() >= settings_.window) {
            ++statistics_.stalled;
            return;
        }
        const std::uint64_t kTick = predictedTick_ + 1;
        // The command labelled `kTick` is the one the server's World takes
        // in the run it numbers `kTick - 1`: a label names the tick a run
        // completes, a run is numbered by the ticks before it.
        if (!settings_.predictor->step(commandFor(kTick), world::TickIndex{kTick - 1}).has_value()) {
            ++statistics_.failedSteps;
            return;
        }
        predictedTick_ = kTick;
        history_[kTick] = read();
        ++statistics_.predictedTicks;
        emitted(kTick);
    }
}

void Prediction::deliver(const PredictedEffect& effect) {
    ++statistics_.effectsDelivered;
    if (settings_.effects != nullptr) {
        settings_.effects->deliver(effect);
    }
}

void Prediction::emitted(std::uint64_t tick) {
    for (const StepEffect& step : settings_.predictor->effects()) {
        const PredictedEffect kEffect{.tick = tick, .system = step.system, .kind = step.kind, .ordinal = step.ordinal};
        const auto kKnown = ledger_.find(kEffect);
        if (kKnown != ledger_.end()) {
            // Emitted again by a resimulation: already delivered or held.
            kKnown->second.pass = pass_;
            ++statistics_.effectsSuppressed;
            continue;
        }
        const bool kConfirmedOnly = step.kind < settings_.effectClasses.size() &&
                                    settings_.effectClasses[step.kind] == EffectClass::ConfirmedOnly;
        ledger_[kEffect] = Ledgered{.confirmedOnly = kConfirmedOnly, .delivered = !kConfirmedOnly, .pass = pass_};
        if (!kConfirmedOnly) {
            deliver(kEffect);
        }
    }
    // Ring semantics: past the bound, the oldest is forgotten.
    while (ledger_.size() > std::max<std::size_t>(settings_.effectLedger, 1)) {
        statistics_.effectsDropped += ledger_.begin()->second.delivered ? 0 : 1;
        ledger_.erase(ledger_.begin());
    }
}

void Prediction::settle(std::uint64_t tick, bool confirmed) {
    while (!ledger_.empty() && ledger_.begin()->first.tick <= tick) {
        const auto kFirst = ledger_.begin();
        if (!kFirst->second.delivered) {
            if (confirmed) {
                deliver(kFirst->first);
            } else {
                ++statistics_.effectsDropped;
            }
        }
        ledger_.erase(kFirst);
    }
}

void Prediction::takeBack(std::uint64_t from) {
    for (auto at = ledger_.lower_bound(PredictedEffect{.tick = from + 1}); at != ledger_.end();) {
        if (at->second.pass == pass_) {
            ++at;
            continue;
        }
        // No longer emitted: cancelled if presentation heard of it, and
        // simply let go if it was held.
        if (at->second.delivered) {
            ++statistics_.effectsCancelled;
            if (settings_.effects != nullptr) {
                settings_.effects->cancel(at->first);
            }
        } else {
            ++statistics_.effectsDropped;
        }
        at = ledger_.erase(at);
    }
}

void Prediction::command(std::uint64_t tick, std::span<const std::byte> value) {
    commands_[tick].assign(value.begin(), value.end());
    newestCommand_ = std::max(newestCommand_, tick);
    if (started_) {
        advance(newestCommand_);
    }
}

bool Prediction::authoritative(std::uint64_t consumed, std::span<const Told> given, bool whole) {
    for (std::size_t index = 0; index < given.size() && index < known_.size(); ++index) {
        if (given[index].has_value()) {
            known_[index].emplace(owned(*given[index]));
        }
    }
    // A whole state's missing values are those last heard: compared like
    // the rest, so a misprediction of a value the server holds still is
    // caught, not confirmed.
    std::vector<Told> values(given.begin(), given.end());
    if (whole) {
        values.resize(known_.size());
        for (std::size_t index = 0; index < known_.size(); ++index) {
            if (!values[index].has_value() && known_[index].has_value()) {
                values[index].emplace(viewed(*known_[index]));
            }
        }
    }
    if (!started_) {
        // Start once every predicted component has been heard of. In a whole
        // state, one never heard of is one the player does not have.
        State start;
        for (auto& known : known_) {
            if (!known.has_value()) {
                if (!whole) {
                    return false;
                }
                known.emplace(std::nullopt);
            }
            start.push_back(*known);
        }
        write(start);
        if (place_) {
            place_();
        }
        started_ = true;
        predictedTick_ = consumed;
        history_.clear();
        advance(newestCommand_);
        return false;
    }
    const auto kPredicted = history_.find(consumed);
    if (kPredicted == history_.end() && consumed <= predictedTick_) {
        // Already compared and released, or older than the window: nothing
        // this state can say about what is predicted now.
        return false;
    }
    bool equal = kPredicted != history_.end();
    State base = equal ? kPredicted->second : read();
    // A tick the server played before this client had a command for it.
    bool sameCommand = equal;
    for (std::size_t index = 0; index < values.size() && index < base.size(); ++index) {
        if (values[index].has_value()) {
            std::optional<std::vector<std::byte>> heard = owned(*values[index]);
            equal = equal && base[index] == heard;
            sameCommand = sameCommand && (index != inputAt_ || base[index] == heard);
            base[index] = std::move(heard);
        }
    }
    // Commands the server is done with are only needed to hold the last one.
    if (consumed > settings_.holdLast) {
        commands_.erase(commands_.begin(), commands_.lower_bound(consumed - settings_.holdLast));
    }
    if (equal) {
        ++statistics_.confirmed;
        settle(consumed, true);
        history_.erase(history_.begin(), history_.upper_bound(consumed));
        confirmed_ = std::move(base);
        return true;
    }
    // Back to the server's state at `consumed`, then every later input again.
    ++statistics_.rollbacks;
    statistics_.rollbacksByCommand += sameCommand ? 0 : 1;
    if (consumed / ticksPerSecond_ != alarmSecond_) {
        alarmSecond_ = consumed / ticksPerSecond_;
        secondRollbacks_ = 0;
        secondByCommand_ = 0;
        alarmed_ = false;
    }
    secondByCommand_ += sameCommand ? 0 : 1;
    if (++secondRollbacks_ > settings_.rollbackAlarm && !alarmed_) {
        alarmed_ = true;
        statistics_.alarmByCommand = secondByCommand_;
        ++statistics_.rollbackAlarms;
    }
    const std::uint64_t kThrough = std::max(predictedTick_, consumed);
    write(base);
    if (place_) {
        place_();
    }
    history_.clear();
    predictedTick_ = consumed;
    // What was predicted through `consumed` is past: the server's state
    // there differs, so what waited on it is not confirmed.
    settle(consumed, false);
    ++pass_;
    const std::uint64_t kBefore = statistics_.predictedTicks;
    advance(kThrough);
    takeBack(consumed);
    statistics_.resimulatedTicks += statistics_.predictedTicks - kBefore;
    statistics_.predictedTicks = kBefore;
    return false;
}

Told Prediction::current(std::size_t index) const {
    if (!started_ || index >= settings_.predicted.size()) {
        return std::nullopt;
    }
    return Told{std::in_place, settings_.predictor->get(settings_.predicted[index])};
}

} // namespace rawframe::world_replication
