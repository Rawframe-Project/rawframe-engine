#pragma once

// How long each frame took the device, as whoever looks now and then sees
// it, where a frame may be submitted while the one before it still runs.

#include "rawframe/render/frame.h"

#include <cstdint>
#include <deque>

namespace rawframe::render {

/// Keeps `FramePace` from what is told of the frames: when each was
/// submitted, and how many were done at each look. The device draws them one
/// after another, so a frame's time begins at its submission, or where the
/// one before it ended if that was later: a frame that waited its turn is
/// not a slow one.
class PaceWatch {
public:
    /// A frame was submitted at `at`.
    void submitted(execution::MonotonicInstant at);
    /// Seen at `now`, `done` of the frames submitted so far are done, each
    /// to take no longer than `budget`.
    void looked(execution::MonotonicInstant now, std::uint64_t done, execution::MonotonicDuration budget);

    [[nodiscard]] const FramePace& pace() const noexcept;

private:
    /// When each frame not seen done yet was submitted, the oldest first.
    std::deque<execution::MonotonicInstant> running_;
    /// The earliest and the latest the last frame seen done can have ended,
    /// and the last look that found a frame running.
    execution::MonotonicInstant endedEarliest_{};
    execution::MonotonicInstant endedLatest_{};
    execution::MonotonicInstant seenRunning_{};
    FramePace pace_;
};

} // namespace rawframe::render
