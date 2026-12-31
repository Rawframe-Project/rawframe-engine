#include "phase_times.h"

#include "rawframe/diagnostics/record.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace rawframe::host {

namespace {

constexpr diagnostics::EventIdentity kIterationSummary{"host", "iteration_summary"};
constexpr diagnostics::EventIdentity kPhaseSummary{"host", "phase_summary"};

constexpr double microseconds(double nanoseconds) noexcept {
    return nanoseconds / 1000;
}

/// To a tenth of a microsecond, past which nothing is meant.
double rounded(double value) noexcept {
    return std::round(value * 10) / 10;
}

} // namespace

void DurationCounts::add(execution::MonotonicDuration duration) noexcept {
    const auto kNanoseconds = static_cast<std::uint64_t>(std::max<std::int64_t>(duration.nanoseconds, 0));
    std::size_t place = static_cast<std::size_t>(kNanoseconds);
    if (kNanoseconds >= kSteps) {
        // The doubling it lies in, and the sixteenth of that.
        const auto kDoubling = static_cast<std::size_t>(std::bit_width(kNanoseconds)) - 5;
        place = (kDoubling * kSteps) + static_cast<std::size_t>(kNanoseconds >> kDoubling);
    }
    ++counts_[std::min(place, counts_.size() - 1)];
    ++count_;
    longest_ = std::max(longest_, duration.nanoseconds);
    total_ += duration.nanoseconds;
}

double DurationCounts::at(double share) const noexcept {
    const auto kWanted = static_cast<std::uint64_t>(std::ceil(share * static_cast<double>(count_)));
    std::uint64_t seen = 0;
    for (std::size_t place = 0; place < counts_.size(); ++place) {
        seen += counts_[place];
        if (seen >= kWanted && counts_[place] != 0) {
            if (place < kSteps) {
                return microseconds(static_cast<double>(place));
            }
            // The middle of its step.
            const std::size_t kDoubling = (place / kSteps) - 1;
            const auto kStep = static_cast<double>((place % kSteps) + kSteps);
            return std::min(microseconds(std::ldexp(kStep + 0.5, static_cast<int>(kDoubling))), longest());
        }
    }
    return 0;
}

double DurationCounts::longest() const noexcept {
    return microseconds(static_cast<double>(longest_));
}

double DurationCounts::total() const noexcept {
    return microseconds(static_cast<double>(total_));
}

void PhaseTimes::add(const composition::Composition& composition, const Iteration& iteration) {
    composition.phaseTimes(last_);
    // The plan's participants never change while it runs.
    if (parts_.size() != last_.size()) {
        parts_.clear();
        for (const composition::Composition::PhaseTime& kTime : last_) {
            parts_.push_back({.participant = kTime.participant, .phase = kTime.phase, .counts = {}});
        }
    }
    for (std::size_t at = 0; at < last_.size(); ++at) {
        // What did not run in it says what it took before.
        const bool kRan = last_[at].phase == composition::HostPhase::Present ? iteration.presentedAfter.has_value()
                          : last_[at].phase == composition::HostPhase::PresentationExtract ? iteration.extracted
                                                                                           : true;
        if (kRan) {
            parts_[at].counts.add(last_[at].took);
        }
    }
    whole_.add(iteration.whole);
    waited_.add(iteration.waited);
    if (iteration.presentedAfter.has_value()) {
        untilPresented_.add(*iteration.presentedAfter);
    }
}

void PhaseTimes::log(const diagnostics::Emitter& emitter,
                     std::uint64_t withoutPicture,
                     std::uint64_t beside) const noexcept {
    if (whole_.count() == 0) {
        return;
    }
    emitter.log(diagnostics::Severity::Info,
                kIterationSummary,
                "how long the Host's iterations took, in microseconds, without the wait between them",
                {diagnostics::field("iterations", whole_.count()),
                 diagnostics::field("p50", rounded(whole_.at(0.50))),
                 diagnostics::field("p95", rounded(whole_.at(0.95))),
                 diagnostics::field("p99", rounded(whole_.at(0.99))),
                 diagnostics::field("max", rounded(whole_.longest())),
                 diagnostics::field("waitedP50", rounded(waited_.at(0.50))),
                 diagnostics::field("waitedP95", rounded(waited_.at(0.95))),
                 diagnostics::field("withoutPicture", withoutPicture),
                 diagnostics::field("picturesBeside", beside),
                 diagnostics::field("untilPresentedP50", rounded(untilPresented_.at(0.50))),
                 diagnostics::field("untilPresentedP95", rounded(untilPresented_.at(0.95)))});
    for (const Part& kPart : parts_) {
        const double kShare = 100 * kPart.counts.total() / std::max(whole_.total(), 0.001);
        if (kShare < 0.1) {
            continue;
        }
        emitter.log(diagnostics::Severity::Info,
                    kPhaseSummary,
                    "how long a participant took in a phase, in microseconds, and its share of all iterations",
                    {diagnostics::field("phase", composition::describe(kPart.phase)),
                     diagnostics::field("participant", kPart.participant),
                     diagnostics::field("p50", rounded(kPart.counts.at(0.50))),
                     diagnostics::field("p95", rounded(kPart.counts.at(0.95))),
                     diagnostics::field("max", rounded(kPart.counts.longest())),
                     diagnostics::field("sharePercent", rounded(kShare))});
    }
}

} // namespace rawframe::host
