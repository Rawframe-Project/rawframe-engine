#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <utility>

namespace rawframe::world_replication {

/// The moment something is shown at, in ticks. It runs at the World's rate and
/// is drawn toward where it should be by a part of the time that goes by, so a
/// picture owes nothing to when a tick was seen: none goes back, none leaps, and
/// none stands while time goes on, but where there is nothing newer to show.
///
/// Where it should be is told by the ticks heard of: each says how far its tick
/// was from the time it came at, and the least delayed of the last two seconds
/// how far it is without the way.
class ShownClock {
public:
    /// At this tick rate; nought where there is none.
    void admitted(double ticksPerNanosecond) noexcept {
        ticksPerNanosecond_ = ticksPerNanosecond;
    }
    void reset() noexcept;

    /// `tick` came at `now`. One later than the least delayed by more than
    /// `latest` ticks is a pause of who counts them and not of the way: what
    /// came before it says nothing any more.
    void heard(std::uint64_t tick, std::int64_t now, double latest);

    /// Goes on to `now`, `behind` ticks behind the estimate, and no further than
    /// the newest tick heard or than `through`, where what is shown ends later;
    /// the moment, or none before the first tick.
    std::optional<double> advance(std::int64_t now, double behind, double through) noexcept;

    /// The moment last gone on to.
    [[nodiscard]] std::optional<double> shown() const noexcept {
        return at_.has_value() ? std::optional{shown_} : std::nullopt;
    }
    /// How many ticks the most delayed of the last two seconds came later than
    /// the least.
    [[nodiscard]] double spread() const noexcept {
        return least_.empty() ? 0 : least_.front().second - most_.front().second;
    }

    double rfShould(std::int64_t now) const noexcept {
        return least_.empty() ? 0 : (static_cast<double>(now) * ticksPerNanosecond_) + least_.front().second;
    }
    double rfNewest() const noexcept {
        return newest_;
    }

private:
    double ticksPerNanosecond_ = 0;
    /// A tick less the time it came at in ticks, by when: the greatest first,
    /// and the smallest first.
    std::deque<std::pair<std::int64_t, double>> least_;
    std::deque<std::pair<std::int64_t, double>> most_;
    double newest_ = 0;
    double shown_ = 0;
    /// When it was last gone on to.
    std::optional<std::int64_t> at_;
};

} // namespace rawframe::world_replication
