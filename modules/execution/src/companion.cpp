#include "rawframe/execution/companion.h"

#include "rawframe/base/assert.h"
#include "rawframe/execution/bounds.h"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <utility>

#if RAWFRAME_THREADS
#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file.
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif
#endif

namespace rawframe::execution {

void Companion::run() noexcept {
    const SpanScope kSpan{timeline_, does_, SpanKind::Work, asks_};
    work_();
}

#if RAWFRAME_THREADS

/// A thread with a stack of a stated size, which std::thread cannot be given.
struct Companion::Thread {
#if defined(_WIN32)
    explicit Thread(Companion& companion) noexcept
        : handle(::_beginthreadex(
              nullptr,
              static_cast<unsigned>(kCompanionStackBytes),
              [](void* given) -> unsigned {
                  static_cast<Companion*>(given)->loop();
                  return 0;
              },
              &companion,
              STACK_SIZE_PARAM_IS_A_RESERVATION,
              nullptr)) {
        RAWFRAME_CHECK(handle != 0, "the system starts no thread");
    }

    void join() const noexcept {
        ::WaitForSingleObject(reinterpret_cast<HANDLE>(handle), INFINITE);
        ::CloseHandle(reinterpret_cast<HANDLE>(handle));
    }

    std::uintptr_t handle;
#else
    explicit Thread(Companion& companion) noexcept {
        pthread_attr_t wanted;
        bool started = ::pthread_attr_init(&wanted) == 0;
        started = started && ::pthread_attr_setstacksize(&wanted, kCompanionStackBytes) == 0;
        started = started && ::pthread_create(
                                 &handle,
                                 &wanted,
                                 [](void* given) -> void* {
                                     static_cast<Companion*>(given)->loop();
                                     return nullptr;
                                 },
                                 &companion) == 0;
        RAWFRAME_CHECK(started, "the system starts no thread");
        ::pthread_attr_destroy(&wanted);
    }

    void join() const noexcept {
        ::pthread_join(handle, nullptr);
    }

    pthread_t handle{};
#endif
};

// The thread last: it runs over all the rest at once.
Companion::Companion(std::function<void()> work, Timeline* timeline, std::string_view name)
    : work_(std::move(work)), timeline_(timeline), name_(name) {
    if (timeline_ != nullptr) {
        does_ = timeline_->name(name_);
        waits_ = timeline_->name("wait for " + name_);
    }
    thread_ = std::make_unique<Thread>(*this);
}

Companion::~Companion() {
    {
        const std::lock_guard kLock{mutex_};
        ending_ = true;
    }
    changed_.notify_all();
    thread_->join();
}

void Companion::loop() noexcept {
    const OnTimeline kOn{timeline_, name_};
    std::unique_lock lock{mutex_};
    while (true) {
        changed_.wait(lock, [this] {
            return asked_ || ending_;
        });
        if (!asked_) {
            return;
        }
        lock.unlock();
        run();
        lock.lock();
        asked_ = false;
        changed_.notify_all();
    }
}

void Companion::begin() noexcept {
    {
        const std::lock_guard kLock{mutex_};
        asks_ = timeline_ != nullptr ? timeline_->ask(does_) : 0;
        asked_ = true;
    }
    changed_.notify_all();
}

void Companion::finish() noexcept {
    std::unique_lock lock{mutex_};
    if (!asked_) {
        return;
    }
    const SpanScope kSpan{timeline_, waits_, SpanKind::Wait, asks_};
    changed_.wait(lock, [this] {
        return !asked_;
    });
}

bool Companion::finishWithin(MonotonicDuration atMost) noexcept {
    std::unique_lock lock{mutex_};
    if (!asked_) {
        return true;
    }
    if (atMost.nanoseconds <= 0) {
        return false;
    }
    SpanScope span{timeline_, waits_, SpanKind::Wait};
    const bool kDone = changed_.wait_for(lock, std::chrono::nanoseconds{atMost.nanoseconds}, [this] {
        return !asked_;
    });
    // One that gave up was ended by nothing.
    span.endedBy(kDone ? asks_ : 0);
    return kDone;
}

#else

Companion::Companion(std::function<void()> work, Timeline* timeline, std::string_view name)
    : work_(std::move(work)), timeline_(timeline), name_(name) {
    if (timeline_ != nullptr) {
        does_ = timeline_->name(name_);
    }
}

Companion::~Companion() = default;

void Companion::begin() noexcept {
    run();
}

void Companion::finish() noexcept {
}

bool Companion::finishWithin(MonotonicDuration /*atMost*/) noexcept {
    return true;
}

#endif

} // namespace rawframe::execution
