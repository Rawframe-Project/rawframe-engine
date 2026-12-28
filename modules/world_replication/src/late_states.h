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

    /// The entity's state of `tick` waited for `waited` ticks.
    void tell(std::uint64_t tick, std::uint64_t waited, std::uint32_t behind) {
        const auto kHeld = std::ranges::find(states_, tick, &State::tick);
        if (kHeld != states_.end()) {
            kHeld->waited = std::max(kHeld->waited, waited);
        } else {
            states_.push_back({.tick = tick, .waited = waited});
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

    /// The moment the entity is shown at where the others are at `common`. It
    /// never goes back as that goes on.
    [[nodiscard]] double momentOf(double common, std::uint32_t behind) const noexcept {
        double further = 0;
        double stands = std::numeric_limits<double>::infinity();
        for (const State& each : states_) {
            if (common >= comes(each, behind)) {
                further = std::max(further, asks(each, common, behind));
            } else {
                stands = std::min(stands, setsOut(each.tick, each.waited, behind));
            }
        }
        return std::min(common - further, stands);
    }

    /// The moment an entity sets out for its state of `tick` that waited so long.
    [[nodiscard]] static double setsOut(std::uint64_t tick, std::uint64_t waited, std::uint32_t behind) noexcept {
        return static_cast<double>(tick) - std::min(static_cast<double>(waited), comesAfter(behind) + kMost);
    }

    struct State {
        std::uint64_t tick = 0;
        std::uint64_t waited = 0;
    };
    /// The late state the entity was waiting for or on its way to at `moment`.
    [[nodiscard]] std::optional<State> at(double moment) const noexcept {
        const auto kFound = std::ranges::find_if(states_, [moment](const State& each) {
            return moment < static_cast<double>(each.tick) &&
                   moment >= static_cast<double>(each.tick) - static_cast<double>(each.waited);
        });
        return kFound != states_.end() ? std::optional{*kFound} : std::nullopt;
    }

    [[nodiscard]] bool empty() const noexcept {
        return states_.empty();
    }
    [[nodiscard]] std::size_t heldBytes() const noexcept {
        return states_.capacity() * sizeof(State);
    }

private:
    [[nodiscard]] static double comesAfter(std::uint32_t behind) noexcept {
        return static_cast<double>(behind - (behind / 2));
    }
    /// The common moment at which a state counts as come.
    [[nodiscard]] static double comes(const State& state, std::uint32_t behind) noexcept {
        return static_cast<double>(state.tick) - comesAfter(behind);
    }
    /// How far behind the others it asks for the entity to be at `common`, once
    /// it came.
    [[nodiscard]] static double asks(const State& state, double common, std::uint32_t behind) noexcept {
        const double kAsked = std::min(static_cast<double>(state.waited) - comesAfter(behind), kMost);
        return kAsked - (kReturns * std::max(common - comes(state, behind) - kStays, 0.0));
    }

    std::vector<State> states_;
};

} // namespace rawframe::world_replication
