#pragma once

// Whether a game's picture is whole yet: the one place that says so, for the
// screen over a loading and for whoever counts pictures.

#include "rawframe/execution/time.h"

#include <cstdint>
#include <optional>

namespace rawframe::render {

/// What one that draws lacks for a whole picture of what it shows.
struct Lacking {
    /// How many things are on their way. Nought where it has them all, where it
    /// never shows anything, and where nothing more can come.
    std::uint32_t things = 0;
    /// How much has come so far, in any unit: a count that only grows.
    std::uint64_t come = 0;
    /// Whether some of it is being made at this moment, such as a pipeline a
    /// slow machine compiles for longer than `Loading::kLongestForNothing`.
    bool making = false;
    /// Whether it is the World that is lacked, a view in which nothing has been
    /// seen yet: more comes only as its time goes on, so a film's does not
    /// stand for it.
    bool worlds = false;
};

/// One loading, from the first iteration to the first whole picture. It is over
/// once nobody lacks anything, or once nothing has come or been in the making for
/// `kLongestForNothing` while something is lacked: a mesh that cannot be read, or
/// a server that does not answer, holds a picture back no longer. Once over it
/// stays so.
class Loading {
public:
    static constexpr execution::MonotonicDuration kLongestForNothing = execution::MonotonicDuration::fromSeconds(5);

    /// Said in every iteration by each that draws, for each view it shows, with
    /// a frame to make or without.
    void lacks(const Lacking& lacking) noexcept;
    /// Ends the iteration at `now` and judges what was said in it.
    void judge(execution::MonotonicInstant now) noexcept;

    /// What was lacked in the last iteration judged; one before the first. Once
    /// it is over, what never came: nought where all did.
    [[nodiscard]] std::uint32_t left() const noexcept {
        return left_;
    }
    [[nodiscard]] bool over() const noexcept {
        return over_;
    }

private:
    Lacking said_;
    std::uint32_t left_ = 1;
    std::uint64_t come_ = 0;
    /// The last iteration, and how long it has been since something came
    /// or was in the making.
    std::optional<execution::MonotonicInstant> last_;
    execution::MonotonicDuration waited_{};
    bool over_ = false;
};

} // namespace rawframe::render
