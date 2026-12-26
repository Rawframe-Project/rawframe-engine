#include "rawframe/physics/step_workers.h"

#include <algorithm>
#include <mutex>

namespace rawframe::physics {

StepWorkers::StepWorkers(const execution::Helpers& helpers, std::size_t leastAwake) noexcept
    : helpers_(helpers), leastAwake_(leastAwake) {
}

StepWorkers::~StepWorkers() {
    std::unique_lock lock{mutex_};
    while (asked_ + inside_ > 0) {
        lock.unlock();
        const bool kRan = helpers_.executor->runOne();
        lock.lock();
        if (!kRan) {
            // None waits in the queue, so each is on a worker.
            left_.wait(lock, [this] {
                return asked_ + inside_ == 0;
            });
        }
    }
}

bool StepWorkers::any() const noexcept {
    return helpers_.executor != nullptr && helpers_.executor->workerCount() > 0;
}

void StepWorkers::begin(std::size_t awake) noexcept {
    most_ = any() && awake >= leastAwake_ ? std::min(kMostStepWorkers, helpers_.executor->workerCount()) : 0;
}

void StepWorkers::takeTurns() noexcept {
    for (std::int32_t start = next_.fetch_add(grain_); start < count_; start = next_.fetch_add(grain_)) {
        run_(start, std::min(count_, start + grain_), context_);
    }
}

void StepWorkers::help() noexcept {
    std::unique_lock lock{mutex_};
    --asked_;
    if (open_) {
        ++inside_;
        lock.unlock();
        takeTurns();
        lock.lock();
        --inside_;
    }
    // Under the lock: whoever waits may end this object once it has it.
    if (inside_ == 0) {
        left_.notify_all();
    }
}

void* StepWorkers::enqueue(Range* run, std::int32_t count, std::int32_t least, void* context, void* workers) noexcept {
    StepWorkers& self = *static_cast<StepWorkers*>(workers);
    const std::int32_t kLeast = std::max(least, 1);
    const std::size_t kHelp = std::min(self.most_, static_cast<std::size_t>(std::max(count - 1, 0) / kLeast));
    std::size_t ask = 0;
    {
        const std::lock_guard kLock{self.mutex_};
        self.run_ = run;
        self.context_ = context;
        self.count_ = count;
        // A few turns each, so that one that is slow keeps nobody waiting.
        self.grain_ = std::max(kLeast, count / static_cast<std::int32_t>(4 * (kHelp + 1)));
        self.next_ = 0;
        self.open_ = true;
        ask = kHelp - std::min(kHelp, self.asked_);
        self.asked_ += ask;
    }
    for (; ask > 0; --ask) {
        if (!self.helpers_.executor
                 ->submit(self.helpers_.owner, execution::Priority::Normal, execution::Task{[&self]() noexcept {
                              self.help();
                          }})
                 .has_value()) {
            // One the queue has no room for is not missed.
            const std::lock_guard kLock{self.mutex_};
            --self.asked_;
        }
    }
    return &self;
}

void StepWorkers::finish(void* task, void* /*workers*/) noexcept {
    StepWorkers& self = *static_cast<StepWorkers*>(task);
    self.takeTurns();
    std::unique_lock lock{self.mutex_};
    self.open_ = false;
    self.left_.wait(lock, [&self] {
        return self.inside_ == 0;
    });
}

} // namespace rawframe::physics
