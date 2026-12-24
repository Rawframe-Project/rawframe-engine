#pragma once

// How long the Host's phases take, kept while it runs and told as it stops.

#include "rawframe/composition/composition.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/time.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace rawframe::host {

/// Durations counted by their size, sixteen steps to each doubling, so a
/// percentile is within some three hundredths of the true one whatever the
/// length of the run, and a day of it takes no more room than a second.
class DurationCounts {
public:
    void add(execution::MonotonicDuration duration) noexcept;
    /// Microseconds that `share` of them, nought to one, are no longer than.
    [[nodiscard]] double at(double share) const noexcept;
    [[nodiscard]] double longest() const noexcept;
    [[nodiscard]] double total() const noexcept;
    [[nodiscard]] std::uint64_t count() const noexcept {
        return count_;
    }

private:
    static constexpr std::size_t kSteps = 16;
    /// Up to half a minute; one longer counts as that.
    static constexpr std::size_t kDoublings = 32;
    std::array<std::uint64_t, kSteps * kDoublings> counts_{};
    std::uint64_t count_ = 0;
    std::int64_t longest_ = 0;
    std::int64_t total_ = 0;
};

/// Each participant's phases and the whole iteration.
class PhaseTimes {
public:
    /// One iteration, over: what `composition` says each phase of it took, in
    /// all from its beginning, and until what it presents was handed over.
    void add(const composition::Composition& composition,
             execution::MonotonicDuration whole,
             execution::MonotonicDuration untilPresented);
    /// Once, as the Host stops: the iterations, and each participant's phases
    /// but those that took less than a thousandth of them.
    void log(const diagnostics::Emitter& emitter) const noexcept;

private:
    struct Part {
        std::string_view participant;
        composition::HostPhase phase{};
        DurationCounts counts;
    };
    std::vector<Part> parts_;
    std::vector<composition::Composition::PhaseTime> last_;
    DurationCounts whole_;
    DurationCounts untilPresented_;
};

} // namespace rawframe::host
