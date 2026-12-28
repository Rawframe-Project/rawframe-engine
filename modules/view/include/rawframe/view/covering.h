#pragma once

// Whether something the engine draws covers a game, so that nobody can see what
// a press would land on.

#include "rawframe/composition/participant.h"

#include <atomic>

namespace rawframe::view {

/// Lent by a program with a window, told by what draws over the game, on
/// whichever thread that draws: while it covers, the program hands the player's
/// presses and motion to neither the game nor its UI.
class Covering {
public:
    Covering() = default;
    Covering(const Covering&) = delete;
    Covering& operator=(const Covering&) = delete;

    /// `share` is how far what the player waits for is, from nought to one.
    void tell(bool covers, float share) noexcept {
        share_.store(share, std::memory_order_relaxed);
        covers_.store(covers, std::memory_order_release);
        told_.store(true, std::memory_order_release);
    }
    /// Whether anything told it yet, that it covers or that it does not.
    [[nodiscard]] bool told() const noexcept {
        return told_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool covers() const noexcept {
        return covers_.load(std::memory_order_acquire);
    }
    [[nodiscard]] float share() const noexcept {
        return share_.load(std::memory_order_relaxed);
    }

private:
    std::atomic<bool> covers_{false};
    std::atomic<bool> told_{false};
    std::atomic<float> share_{0};
};

inline constexpr composition::Capability<Covering> kCovering{"rawframe.view.covering"};

} // namespace rawframe::view
