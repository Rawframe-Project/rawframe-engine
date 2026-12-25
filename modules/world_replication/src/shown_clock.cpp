#include "shown_clock.h"

#include <algorithm>
#include <utility>

namespace rawframe::world_replication {

namespace {

/// How far back it looks for the least and the most delayed.
constexpr std::int64_t kWindowNanoseconds = 2'000'000'000;
/// The part of a difference made up in each tick that goes by, and the most of
/// that tick it may take: half a tick is so made up within a second and at 2.5 %
/// of the speed, which nobody sees, and the six of a long pause in as long.
constexpr double kDrawn = 0.05;
constexpr double kMostDrawn = 0.15;
/// So many ticks behind where it should be, what it would show is kept no more:
/// it is set there.
constexpr double kFar = 24;

} // namespace

void ShownClock::reset() noexcept {
    least_.clear();
    most_.clear();
    newest_ = 0;
    shown_ = 0;
    late_ = 0;
    stands_ = false;
    stood_ = 0;
    at_.reset();
}

void ShownClock::heard(std::uint64_t tick, std::int64_t now, double latest) {
    newest_ = std::max(newest_, static_cast<double>(tick));
    const double kOffset = static_cast<double>(tick) - (static_cast<double>(now) * ticksPerNanosecond_);
    if (!least_.empty() && kOffset < least_.front().second - latest) {
        least_.clear();
        most_.clear();
    }
    while (!least_.empty() && least_.back().second <= kOffset) {
        least_.pop_back();
    }
    while (!most_.empty() && most_.back().second >= kOffset) {
        most_.pop_back();
    }
    least_.emplace_back(now, kOffset);
    most_.emplace_back(now, kOffset);
    while (least_.front().first < now - kWindowNanoseconds) {
        least_.pop_front();
    }
    while (most_.front().first < now - kWindowNanoseconds) {
        most_.pop_front();
    }
    const double kLate = least_.front().second - kOffset;
    late_ = std::exchange(stands_, false) ? std::max(late_, kLate) : std::min(late_, kLate);
}

void ShownClock::skip(std::uint64_t ticks) noexcept {
    const auto kTicks = static_cast<double>(ticks);
    for (auto* side : {&least_, &most_}) {
        for (auto& [at, offset] : *side) {
            offset += kTicks;
        }
    }
    newest_ += kTicks;
    shown_ += at_.has_value() ? kTicks : 0;
}

std::optional<double> ShownClock::advance(std::int64_t now, double behind, double through) noexcept {
    if (least_.empty() || ticksPerNanosecond_ == 0) {
        return shown();
    }
    const double kShould = (static_cast<double>(now) * ticksPerNanosecond_) + least_.front().second - late_ - behind;
    const double kLast = std::max(newest_, through);
    const double kMadeUp = std::exchange(stood_, 0);
    if (!at_.has_value() || kShould - shown_ > kFar) {
        shown_ = std::max(shown_, std::min(kShould, kLast));
    } else {
        const double kGone = static_cast<double>(now - *at_) * ticksPerNanosecond_;
        const double kMost = kMostDrawn * kGone;
        double next = shown_ + kGone;
        next += std::clamp(kShould - next, 0.0, kMadeUp);
        next += std::clamp((kShould - next) * std::min(kDrawn * kGone, 1.0), -kMost, kMost);
        stands_ = stands_ || next > kLast;
        stood_ = kGone > 1 ? std::max(next - kLast, 0.0) : 0;
        shown_ = std::max(shown_, std::min(next, kLast));
    }
    at_ = now;
    return shown_;
}

} // namespace rawframe::world_replication
