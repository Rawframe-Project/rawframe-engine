#include "rawframe/render/builds.h"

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

void Builds::add(std::uint64_t entry, std::uint64_t shader, std::string_view name, std::function<void()> build) {
    const std::lock_guard kLock{mutex_};
    const auto kTurn = turns_.find(shader);
    waiting_.push_back({.entry = entry,
                        .shader = shader,
                        .turn = kTurn != turns_.end() ? kTurn->second : Turn::Now,
                        .name = std::string{name},
                        .run = std::move(build)});
    beginLocked();
}

void Builds::take(std::uint64_t shader, Turn turn) {
    const std::lock_guard kLock{mutex_};
    if (turn == Turn::Now) {
        turns_.erase(shader);
    } else {
        turns_[shader] = turn;
    }
    for (Build& each : waiting_) {
        each.turn = each.shader == shader ? turn : each.turn;
    }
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
        auto next = waiting_.end();
        for (auto at = waiting_.begin(); at != waiting_.end(); ++at) {
            const auto kBuilt = built_.find(at->entry);
            if ((kBuilt == built_.end() || kBuilt->second) && (next == waiting_.end() || at->turn < next->turn)) {
                next = at;
            }
        }
        // The last place is kept for what comes into view meanwhile: a build is
        // never broken off.
        if (next == waiting_.end() ||
            (next->turn == Turn::Later && running_.size() + 1 == atOnce_ && !running_.empty())) {
            return;
        }
        running_.splice(running_.end(), waiting_, next);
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
        built_.try_emplace(kBegun->entry, false);
    }
}

void Builds::run(std::list<Build>::iterator build) noexcept {
    build->run();
    const std::lock_guard kLock{mutex_};
    built_[build->entry] = true;
    running_.erase(build);
    beginLocked();
    // Under the lock, since what waits for the last one destroys this.
    ended_.notify_all();
}

} // namespace rawframe::render
