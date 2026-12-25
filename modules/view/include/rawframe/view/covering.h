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

    void tell(bool covers) noexcept {
        covers_.store(covers, std::memory_order_release);
    }
    [[nodiscard]] bool covers() const noexcept {
        return covers_.load(std::memory_order_acquire);
    }

private:
    std::atomic<bool> covers_{false};
};

inline constexpr composition::Capability<Covering> kCovering{"rawframe.view.covering"};

} // namespace rawframe::view
