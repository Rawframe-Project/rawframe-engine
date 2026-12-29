#pragma once

// How far behind the others an entity is shown whose states had to wait for
// room, worked out by a client that shows it and by the server that casts a shot
// back to it: by one function of what the records say, so the two agree without
// a word more.
//
// Others are shown `behind` ticks behind the server, and a state counts as come
// half of that after its tick, which leaves the rest for a way that varies. One
// that waited for more says that its entity has been on its way for longer than
// that. So the entity stands where it was until then and is shown from there on,
// as far behind as that asks. For as long as its states come so late it stays so,
// and comes back slowly once they do not.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace rawframe::world_replication {

class LateStates {
public:
    /// Ticks behind the others an entity is shown at the most. One that waited
    /// for longer is gone to faster than it went, and never leapt to.
    static constexpr double kMost = 30;
    /// Ticks an entity stays as far behind as a state asked for, since the next
    /// may come as late.
    static constexpr double kStays = 30;
    /// How much faster than time it then comes back: little enough to be taken
    /// for its own motion.
    static constexpr double kReturns = 0.1;
    /// Ticks before the newest state that a moment is still asked for.
    static constexpr std::uint64_t kKept = 128;

    /// A value of the entity's state of `tick` waited for `waited` ticks; `after`
    /// is the tick of the entity's state before, of any of its values: it is on
    /// its way for no longer than since then, so its moment never goes back.
    void tell(std::uint64_t tick, std::uint64_t waited, std::uint64_t after, std::uint32_t behind) {
        if (State* const kHeld = of(tick); kHeld != nullptr) {
            kHeld->waited = std::max(kHeld->waited, waited);
        } else {
            states_.push_back({.tick = tick, .waited = waited, .after = after});
        }
        // One long past counts no more once a later one, past too, asks for as much.
        const std::uint64_t kPast = tick - std::min(tick, kKept);
        for (State& each : states_) {
            const bool kCounts = each.tick >= kPast || (asks(each, static_cast<double>(kPast), behind) > 0 &&
                                                        std::ranges::none_of(states_, [&](const State& later) {
                                                            return later.tick > each.tick && later.tick < kPast &&
                                                                   asks(later, comes(later, behind), behind) >=
                                                                       asks(each, comes(later, behind), behind);
                                                        }));
            each.waited = kCounts ? each.waited : 0;
        }
        std::erase_if(states_, [](const State& each) {
            return each.waited == 0;
        });
    }

    /// That value was its place, `before` the tick of the place shown before.
    void tellPlace(std::uint64_t tick, std::uint64_t waited, std::uint64_t before) noexcept {
        if (State* const kHeld = of(tick); kHeld != nullptr) {
            kHeld->placeWaited = waited;
            kHeld->before = before;
        }
    }

    /// Whether the state of `tick` never came: then who was to be shown the
    /// entity by it saw it stay as it was.
    void lost(std::uint64_t tick, bool never) noexcept {
        if (State* const kHeld = of(tick); kHeld != nullptr) {
            kHeld->lost = never;
        }
    }

    /// The moment the entity is shown at where the others are at `common`. It
    /// never goes back as that goes on.
    [[nodiscard]] double momentOf(double common, std::uint32_t behind) const noexcept {
        double further = 0;
        double stands = std::numeric_limits<double>::infinity();
        for (const State& each : states_) {
            if (each.lost) {
                continue;
            }
            if (common >= comes(each, behind)) {
                further = std::max(further, asks(each, common, behind));
            } else {
                stands = std::min(stands, setsOut(each.tick, waitOf(each, each.waited), behind));
            }
        }
        return std::min(common - further, stands);
    }

    /// The moment an entity sets out for its state of `tick` that is on its way
    /// for so long.
    [[nodiscard]] static double setsOut(std::uint64_t tick, std::uint64_t waited, std::uint32_t behind) noexcept {
        return static_cast<double>(tick) - std::min(static_cast<double>(waited), comesAfter(behind) + kMost);
    }

    /// Between which ticks the entity's place was shown at `moment`, and how far
    /// along the way.
    struct Way {
        std::uint64_t from = 0;
        std::uint64_t to = 0;
        double along = 0;
    };
    /// The way to a late state, or none if it was on none.
    [[nodiscard]] std::optional<Way> wayAt(double moment, std::uint32_t behind) const noexcept {
        std::optional<Way> stood;
        for (const State& each : states_) {
            const std::uint64_t kFrom = each.placeWaited > 0 ? shownFrom(each) : each.tick;
            if (moment < static_cast<double>(kFrom) || moment >= static_cast<double>(each.tick)) {
                continue;
            }
            if (each.lost) {
                stood = Way{.from = kFrom, .to = each.tick};
                continue;
            }
            const double kOut = setsOut(each.tick, waitOf(each, each.placeWaited), behind);
            return Way{.from = kFrom,
                       .to = each.tick,
                       .along = std::max(moment - kOut, 0.0) / (static_cast<double>(each.tick) - kOut)};
        }
        return stood;
    }

    [[nodiscard]] bool empty() const noexcept {
        return states_.empty();
    }
    [[nodiscard]] std::size_t heldBytes() const noexcept {
        return states_.capacity() * sizeof(State);
    }

private:
    struct State {
        std::uint64_t tick = 0;
        std::uint64_t waited = 0;
        std::uint64_t after = 0;
        /// Of its place, nought where that did not wait.
        std::uint64_t placeWaited = 0;
        std::uint64_t before = 0;
        bool lost = false;
    };
    [[nodiscard]] State* of(std::uint64_t tick) noexcept {
        const auto kFound = std::ranges::find(states_, tick, &State::tick);
        return kFound != states_.end() ? &*kFound : nullptr;
    }
    /// The state of `tick`, if it was lost.
    [[nodiscard]] const State* lostAt(std::uint64_t tick) const noexcept {
        const auto kFound = std::ranges::find(states_, tick, &State::tick);
        return kFound != states_.end() && kFound->lost ? &*kFound : nullptr;
    }
    /// How long the entity is on its way to the state by a value of it that
    /// waited so long.
    [[nodiscard]] std::uint64_t waitOf(const State& state, std::uint64_t waited) const noexcept {
        return lostAt(state.after) != nullptr ? waited
                                              : std::min(waited, state.tick - std::min(state.after, state.tick));
    }
    /// The tick of the place the entity was last seen at before that: past every
    /// one before it that was lost.
    [[nodiscard]] std::uint64_t shownFrom(const State& state) const noexcept {
        const State* from = &state;
        for (const State* before = lostAt(from->before);
             before != nullptr && before->placeWaited > 0 && before->tick < from->tick;
             before = lostAt(from->before)) {
            from = before;
        }
        return from->tick - std::min(from->placeWaited, from->tick - std::min(from->before, from->tick));
    }
    [[nodiscard]] static double comesAfter(std::uint32_t behind) noexcept {
        return static_cast<double>(behind - (behind / 2));
    }
    /// The common moment at which a state counts as come.
    [[nodiscard]] static double comes(const State& state, std::uint32_t behind) noexcept {
        return static_cast<double>(state.tick) - comesAfter(behind);
    }
    /// How far behind the others it asks for the entity to be at `common`, once
    /// it came.
    [[nodiscard]] double asks(const State& state, double common, std::uint32_t behind) const noexcept {
        const double kAsked = std::min(static_cast<double>(waitOf(state, state.waited)) - comesAfter(behind), kMost);
        return kAsked - (kReturns * std::max(common - comes(state, behind) - kStays, 0.0));
    }

    std::vector<State> states_;
};

} // namespace rawframe::world_replication
