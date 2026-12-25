#include "rawframe/render/loading.h"

#include <algorithm>
#include <utility>

namespace rawframe::render {

namespace {

constexpr execution::MonotonicDuration kMostOfAnIteration = execution::MonotonicDuration::fromMilliseconds(250);

} // namespace

void Loading::lacks(const Lacking& lacking) noexcept {
    said_.things += lacking.things;
    said_.come += lacking.come;
    said_.making = said_.making || (lacking.making && lacking.things > 0);
}

void Loading::judge(execution::MonotonicInstant now) noexcept {
    const Lacking kSaid = std::exchange(said_, {});
    if (over_) {
        return;
    }
    // Not by how many things are left: that also changes with what is in view.
    // An iteration held up for long counts as a short one, as nobody could say
    // meanwhile that something came.
    const execution::MonotonicDuration kPassed = std::min(now - last_.value_or(now), kMostOfAnIteration);
    waited_ = kSaid.making || kSaid.come != come_ ? execution::MonotonicDuration{} : waited_ + kPassed;
    last_ = now;
    come_ = kSaid.come;
    left_ = kSaid.things;
    over_ = left_ == 0 || !(waited_ < kLongestForNothing);
}

} // namespace rawframe::render
