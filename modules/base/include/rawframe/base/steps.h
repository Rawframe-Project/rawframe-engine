#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace rawframe::base {

/// How long the steps a counter took back are remembered, in seconds of the
/// presented World's time. It is a choice: long enough for the usual
/// correction, short enough that a counter set back on purpose is not silent
/// for long. A step given again later than that is shown twice, as may happen
/// where a prediction runs further ahead.
inline constexpr double kStepsUndoneFor = 0.5;

/// Follows a counter of a component that shows something once for each step it
/// takes: a burst, a sound, an effect's start. A prediction that rolls back
/// takes steps back and may take them again. A step back shows nothing, and
/// neither does the same step taken again within `kStepsUndoneFor`. After that,
/// a counter that was set back counts on from where it is.
class Steps {
public:
    Steps() = default;
    /// What it counted before it was first seen is history.
    explicit Steps(std::uint32_t count) noexcept : count_(count) {
    }

    /// The steps to show for `count`, `seconds` after it was last taken.
    [[nodiscard]] std::uint32_t to(std::uint32_t count, double seconds) const noexcept {
        const std::uint32_t kForward = count - count_;
        return back(count) ? 0 : kForward - std::min(kForward, undoneAfter(seconds));
    }

    /// Goes on from `count`, `seconds` after it was last taken.
    void take(std::uint32_t count, double seconds) noexcept {
        const std::uint32_t kUndone = undoneAfter(seconds);
        left_ = std::max(left_ - seconds, 0.0);
        if (back(count)) {
            undone_ = kUndone + (count_ - count);
            left_ = kStepsUndoneFor;
        } else {
            undone_ = kUndone - std::min(kUndone, count - count_);
        }
        count_ = count;
    }

private:
    /// A counter runs on past its largest value, so the shorter way round
    /// says which way it went.
    [[nodiscard]] bool back(std::uint32_t count) const noexcept {
        return count - count_ > UINT32_MAX / 2;
    }
    [[nodiscard]] std::uint32_t undoneAfter(double seconds) const noexcept {
        return seconds < left_ ? undone_ : 0;
    }

    std::uint32_t count_ = 0;
    std::uint32_t undone_ = 0;
    double left_ = 0;
};

/// The seconds that what a view shows or lets hear goes on for in a frame: as
/// far as the presented World's time went, from `before` to `shown`, so it
/// keeps with what moves where the World is late; nought for the first, where
/// it went back, and where `elapsed` is, as in a view shown again. Where the
/// World has no time that runs, as an edited one, `shown` is none and it is
/// the Host's `elapsed`.
[[nodiscard]] inline double
secondsOn(const std::optional<double>& before, const std::optional<double>& shown, double elapsed) noexcept {
    if (!shown.has_value() || elapsed <= 0) {
        return elapsed;
    }
    return before.has_value() ? std::max(*shown - *before, 0.0) : 0.0;
}

} // namespace rawframe::base
