#include "rawframe/render/pace.h"

#include <algorithm>

namespace rawframe::render {

namespace {

/// How many frames in a row a mean is taken of: enough that the look or two
/// it may miss are a small part, few enough that a slow one is soon past.
constexpr std::size_t kFew = 4;

} // namespace

void PaceWatch::submitted(execution::MonotonicInstant at) {
    running_.push_back({.submittedAt = at, .follows = !running_.empty()});
    ++pace_.submitted;
    pace_.submittedAt = at;
}

void PaceWatch::looked(execution::MonotonicInstant now, std::uint64_t done, execution::MonotonicDuration budget) {
    while (pace_.done < done && !running_.empty()) {
        const auto [kSubmitted, kFollows] = running_.front();
        running_.pop_front();
        const execution::MonotonicInstant kSeen = std::max(kSubmitted, seenRunning_);
        const execution::MonotonicInstant kBeganEarliest = std::max(kSubmitted, endedEarliest_);
        const execution::MonotonicInstant kBeganLatest = std::max(kSubmitted, endedLatest_);
        ++pace_.done;
        pace_.atLeast = kSeen > kBeganLatest ? kSeen - kBeganLatest : execution::MonotonicDuration{};
        if (!kFollows) {
            ends_ = {kSubmitted};
        }
        // The mean of the last few, from the end of the one before them.
        if (kSeen > ends_.front()) {
            pace_.atLeast = std::max(pace_.atLeast,
                                     execution::MonotonicDuration{(kSeen - ends_.front()).nanoseconds /
                                                                  static_cast<std::int64_t>(ends_.size())});
        }
        ends_.push_back(now);
        if (ends_.size() > kFew) {
            ends_.pop_front();
        }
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
