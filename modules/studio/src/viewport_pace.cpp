#include "viewport_pace.h"

#include <algorithm>

namespace rawframe::studio {

namespace {

std::int64_t microseconds(execution::MonotonicDuration duration) noexcept {
    return duration.nanoseconds / 1000;
}

void keep(std::vector<std::int64_t>& samples, std::int64_t sample) {
    if (samples.size() < ViewportPace::kMostSamples) {
        samples.push_back(sample);
    }
}

/// The sample `percent` of the way up the sorted samples; nought for none.
std::int64_t percentile(std::vector<std::int64_t> samples, std::size_t percent) {
    if (samples.empty()) {
        return 0;
    }
    const std::size_t kAt = std::min(samples.size() - 1, samples.size() * percent / 100);
    std::ranges::nth_element(samples, samples.begin() + static_cast<std::ptrdiff_t>(kAt));
    return samples[kAt];
}

} // namespace

void ViewportPace::moved(execution::MonotonicInstant at) noexcept {
    if (!movedAt_.has_value()) {
        movedAt_ = at;
    }
}

void ViewportPace::ended(execution::MonotonicInstant began,
                         execution::MonotonicInstant now,
                         const render::FramePace& pace) noexcept {
    ++iterations_;
    keep(iterationSamples_, microseconds(now - began));
    if (!movedAt_.has_value()) {
        return;
    }
    // The frame that shows it: the one submitted after it was read, in
    // this iteration or a later one, as the device was free.
    if (!shownIn_.has_value()) {
        if (pace.submitted == 0 || pace.submittedAt < *movedAt_) {
            return;
        }
        shownIn_ = pace.submitted;
        submittedUs_ = microseconds(pace.submittedAt - *movedAt_);
    }
    if (pace.done < *shownIn_) {
        return;
    }
    // Done when it or a frame after it was first found done: the frames
    // are done in order, so no later than that.
    if (submittedUs_.has_value()) {
        keep(submittedSamples_, *submittedUs_);
        keep(doneSamples_, microseconds(pace.doneAt - *movedAt_));
    }
    movedAt_.reset();
    shownIn_.reset();
    submittedUs_.reset();
}

ViewportPaceSummary ViewportPace::summary() const {
    return ViewportPaceSummary{
        .iterations = iterations_,
        .iterationMedianUs = percentile(iterationSamples_, 50),
        .iterationP95Us = percentile(iterationSamples_, 95),
        .flights = doneSamples_.size(),
        .submittedMedianUs = percentile(submittedSamples_, 50),
        .submittedP95Us = percentile(submittedSamples_, 95),
        .doneMedianUs = percentile(doneSamples_, 50),
        .doneP95Us = percentile(doneSamples_, 95),
        .doneMostUs = doneSamples_.empty() ? 0 : *std::ranges::max_element(doneSamples_),
    };
}

} // namespace rawframe::studio
