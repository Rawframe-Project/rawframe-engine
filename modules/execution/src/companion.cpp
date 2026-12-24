#include "rawframe/execution/companion.h"

#include <chrono>
#include <mutex>
#include <utility>

namespace rawframe::execution {

#if RAWFRAME_THREADS

Companion::Companion(std::function<void()> work)
    : work_(std::move(work)), thread_([this] {
          loop();
      }) {
}

Companion::~Companion() {
    {
        const std::lock_guard kLock{mutex_};
        ending_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void Companion::loop() noexcept {
    std::unique_lock lock{mutex_};
    while (true) {
        changed_.wait(lock, [this] {
            return asked_ || ending_;
        });
        if (!asked_) {
            return;
        }
        lock.unlock();
        work_();
        lock.lock();
        asked_ = false;
        changed_.notify_all();
    }
}

void Companion::begin() noexcept {
    {
        const std::lock_guard kLock{mutex_};
        asked_ = true;
    }
    changed_.notify_all();
}

void Companion::finish() noexcept {
    std::unique_lock lock{mutex_};
    changed_.wait(lock, [this] {
        return !asked_;
    });
}

bool Companion::finishWithin(MonotonicDuration atMost) noexcept {
    std::unique_lock lock{mutex_};
    return changed_.wait_for(lock, std::chrono::nanoseconds{atMost.nanoseconds}, [this] {
        return !asked_;
    });
}

#else

Companion::Companion(std::function<void()> work) : work_(std::move(work)) {
}

Companion::~Companion() = default;

void Companion::begin() noexcept {
    work_();
}

void Companion::finish() noexcept {
}

bool Companion::finishWithin(MonotonicDuration /*atMost*/) noexcept {
    return true;
}

#endif

} // namespace rawframe::execution
