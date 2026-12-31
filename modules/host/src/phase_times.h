#pragma once

// How long the Host's phases take, kept while it runs and told as it stops.

#include "rawframe/composition/composition.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/time.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
    /// One iteration, over.
    struct Iteration {
        /// From its beginning to its end.
        execution::MonotonicDuration whole;
        /// Of it, waiting for the picture before.
        execution::MonotonicDuration waited;
        /// Whether it took over what is presented.
        bool extracted = true;
        /// How long after its iteration began a picture was handed over, for one
        /// that was since the last: this one's, or beside this one its
        /// predecessor's.
        std::optional<execution::MonotonicDuration> presentedAfter;
    };
    /// Counts `iteration`, and what `composition` says each phase took.
    void add(const composition::Composition& composition, const Iteration& iteration);
    /// Once, as the Host stops: the iterations, `withoutPicture` of which took
    /// over none, how many pictures were made beside the World, and each participant's
    /// phases but those that took less than a thousandth of them.
    void log(const diagnostics::Emitter& emitter, std::uint64_t withoutPicture, std::uint64_t beside) const noexcept;

private:
    struct Part {
        std::string_view participant;
        composition::HostPhase phase{};
        DurationCounts counts;
    };
    std::vector<Part> parts_;
    std::vector<composition::Composition::PhaseTime> last_;
    DurationCounts whole_;
    DurationCounts waited_;
    DurationCounts untilPresented_;
};

} // namespace rawframe::host
