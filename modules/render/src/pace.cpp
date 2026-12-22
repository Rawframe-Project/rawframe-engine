#include "rawframe/render/pace.h"

#include <algorithm>

namespace rawframe::render {

void PaceWatch::submitted(execution::MonotonicInstant at) {
    running_.push_back(at);
    ++pace_.submitted;
    pace_.submittedAt = at;
}

void PaceWatch::looked(execution::MonotonicInstant now, std::uint64_t done, execution::MonotonicDuration budget) {
    while (pace_.done < done && !running_.empty()) {
        const execution::MonotonicInstant kSubmitted = running_.front();
        running_.pop_front();
        const execution::MonotonicInstant kSeen = std::max(kSubmitted, seenRunning_);
        const execution::MonotonicInstant kBeganEarliest = std::max(kSubmitted, endedEarliest_);
        const execution::MonotonicInstant kBeganLatest = std::max(kSubmitted, endedLatest_);
        ++pace_.done;
        pace_.atLeast = kSeen > kBeganLatest ? kSeen - kBeganLatest : execution::MonotonicDuration{};
        pace_.atMost = now - kBeganEarliest;
        pace_.budget = budget;
        pace_.doneAt = now;
        endedEarliest_ = std::max(kSeen, kBeganEarliest);
        endedLatest_ = now;
    }
    if (!running_.empty()) {
        seenRunning_ = now;
    }
}

const FramePace& PaceWatch::pace() const noexcept {
    return pace_;
}

} // namespace rawframe::render
