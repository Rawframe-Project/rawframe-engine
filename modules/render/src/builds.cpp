#include "rawframe/render/builds.h"

#include "rawframe/execution/yielding.h"

#include <algorithm>
#include <iterator>
#include <mutex>
#include <utility>

namespace rawframe::render {

Builds::Builds(execution::Executor& executor, execution::OwnerId owner, std::size_t atOnce) noexcept
    : executor_(executor), owner_(owner), atOnce_(atOnce) {
}

Builds::~Builds() {
    std::unique_lock lock{mutex_};
    waiting_.clear();
    ended_.wait(lock, [this] {
        return running_.empty();
    });
}

void Builds::add(std::uint64_t shader, std::string_view name, std::function<void()> build) {
    const std::lock_guard kLock{mutex_};
    waiting_.push_back({.shader = shader, .name = std::string{name}, .run = std::move(build)});
    beginLocked();
}

void Builds::pump() noexcept {
    const std::lock_guard kLock{mutex_};
    beginLocked();
}

void Builds::allow(std::size_t atOnce) noexcept {
    const std::lock_guard kLock{mutex_};
    atOnce_ = atOnce;
    beginLocked();
}

std::vector<std::string> Builds::overdue(execution::MonotonicInstant now, execution::MonotonicDuration longest) {
    std::vector<std::string> names;
    const std::lock_guard kLock{mutex_};
    for (Build& each : running_) {
        if (!each.told && !(now - each.seen.value_or(now) < longest)) {
            each.told = true;
            names.push_back(each.name);
        }
        each.seen = each.seen.value_or(now);
    }
    return names;
}

void Builds::beginLocked() noexcept {
    while (running_.size() < atOnce_) {
        const auto kNext = std::ranges::find_if(waiting_, [this](const Build& each) {
            const auto kBuilt = built_.find(each.shader);
            return kBuilt == built_.end() || kBuilt->second;
        });
        if (kNext == waiting_.end()) {
            return;
        }
        running_.splice(running_.end(), waiting_, kNext);
        const auto kBegun = std::prev(running_.end());
        if (!executor_
                 .submit(owner_, execution::Priority::Normal, execution::Task{[this, kBegun]() noexcept {
                             run(kBegun);
                         }})
                 .has_value()) {
            // No room now: the next pump tries again, in the same order.
            waiting_.splice(waiting_.begin(), running_, kBegun);
            return;
        }
        built_.try_emplace(kBegun->shader, false);
    }
}

void Builds::run(std::list<Build>::iterator build) noexcept {
    {
        // A first start compiles on most of the processor for seconds, and the
        // World, a game's own server and the pictures go on meanwhile.
        const execution::Yielding kYields;
        build->run();
    }
    const std::lock_guard kLock{mutex_};
    built_[build->shader] = true;
    running_.erase(build);
    beginLocked();
    // Under the lock, since what waits for the last one destroys this.
    ended_.notify_all();
}

} // namespace rawframe::render
