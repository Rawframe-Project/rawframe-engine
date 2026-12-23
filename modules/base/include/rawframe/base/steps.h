#pragma once

#include <algorithm>
#include <cstdint>

namespace rawframe::base {

/// How long the steps a counter took back are remembered, in seconds: longer
/// than a client waits for the server's word on what it predicted.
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

} // namespace rawframe::base
