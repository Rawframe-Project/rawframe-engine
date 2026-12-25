#include "rawframe/execution/share.h"

#include "rawframe/base/threads.h"
#include "rawframe/execution/job_scope.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <utility>

namespace rawframe::execution {

result::Status
share(const Helpers& helpers, std::size_t count, const std::function<result::Status(std::size_t)>& work) {
    std::atomic<std::size_t> next{0};
    // The first place that failed so far. Places are given out in their order,
    // so each before it was given out too, and is seen to its end.
    std::atomic<std::size_t> failedAt{count};
    base::Mutex mutex;
    std::optional<result::Error> why;
    const auto kTakeTurns = [&] {
        for (std::size_t at = next++; at < failedAt; at = next++) {
            if (result::Status done = work(at); !done.has_value()) {
                const std::lock_guard kLock{mutex};
                if (at < failedAt) {
                    failedAt = at;
                    why.emplace(std::move(done).error());
                }
            }
        }
    };
    if (helpers.executor != nullptr && count > 1) {
        if (auto jobs = JobScope::create(*helpers.executor, helpers.owner, *helpers.scope); jobs.has_value()) {
            for (std::size_t one = std::min(count - 1, helpers.executor->workerCount()); one > 0; --one) {
                jobs->run([&kTakeTurns](CancellationToken) -> result::Status {
                    kTakeTurns();
                    return {};
                });
            }
            kTakeTurns();
            // The jobs themselves never fail; one that a cancelled scope kept
            // from beginning left its places to the others.
            static_cast<void>(jobs->join());
        }
    }
    kTakeTurns();
    if (why.has_value()) {
        return std::unexpected<result::Error>{*std::move(why)};
    }
    return {};
}

} // namespace rawframe::execution
