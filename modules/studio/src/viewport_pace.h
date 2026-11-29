#pragma once
// How the viewport of the game Studio edits keeps up: each Host
// iteration's time from its start to its end, and each flight of the
// viewport's camera from the input read to the frame that shows it,
// handed to the device and found done. A run's record says what it saw,
// and the benchmark of the edit viewport reads that record.

#include "rawframe/execution/time.h"
#include "rawframe/render/frame.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace rawframe::studio {

/// What a run of the viewport took, in microseconds: the middle and the
/// 95th percentile of each, and the most a flight took to be done.
struct ViewportPaceSummary {
    std::uint64_t iterations = 0;
    std::int64_t iterationMedianUs = 0;
    std::int64_t iterationP95Us = 0;
    /// Flights timed to their frame's submission and its end, the first
    /// time it or a frame after it was found done.
    std::uint64_t flights = 0;
    std::int64_t submittedMedianUs = 0;
    std::int64_t submittedP95Us = 0;
    std::int64_t doneMedianUs = 0;
    std::int64_t doneP95Us = 0;
    std::int64_t doneMostUs = 0;
};

class ViewportPace {
public:
    /// What moved the view was read at `at`. The first input of a flight
    /// not yet shown is the one timed: the rest of it lands in the same
    /// frame.
    void moved(execution::MonotonicInstant at) noexcept;
    /// An iteration ended at `now`, begun at `began`, the frames' pace as
    /// it stands: the frame that shows a flight is the first submitted
    /// after it was read.
    void
    ended(execution::MonotonicInstant began, execution::MonotonicInstant now, const render::FramePace& pace) noexcept;
    [[nodiscard]] ViewportPaceSummary summary() const;

    /// At most this many of each are kept, the first ones: a run of
    /// hours keeps its first minutes.
    static constexpr std::size_t kMostSamples = 16384;

private:
    std::optional<execution::MonotonicInstant> movedAt_;
    /// The frame that shows the flight, once one was submitted after it.
    std::optional<std::uint64_t> shownIn_;
    std::optional<std::int64_t> submittedUs_;
    std::vector<std::int64_t> iterationSamples_;
    std::vector<std::int64_t> submittedSamples_;
    std::vector<std::int64_t> doneSamples_;
    std::uint64_t iterations_ = 0;
};

} // namespace rawframe::studio
