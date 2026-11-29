#include "rawframe/execution/time.h"

#include "rawframe/base/platform.h"

#include <chrono>

#if RAWFRAME_THREADS
#include <thread>
#endif

#if defined(_WIN32)
#include <windows.h>
#endif

namespace rawframe::execution {

MonotonicInstant SteadyClock::now() const noexcept {
    const auto kSinceEpoch = std::chrono::steady_clock::now().time_since_epoch();
    return MonotonicInstant{std::chrono::duration_cast<std::chrono::nanoseconds>(kSinceEpoch).count()};
}

Sleeper::Sleeper() noexcept {
#if defined(_WIN32)
    // Windows 10 1803 and later; an older system refuses it and sleeps on
    // the tick as before.
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
}

Sleeper::~Sleeper() {
#if defined(_WIN32)
    if (timer_ != nullptr) {
        CloseHandle(timer_);
    }
#endif
}

void Sleeper::sleep(MonotonicDuration span) noexcept {
    if (span.nanoseconds <= 0) {
        return;
    }
#if defined(_WIN32)
    if (timer_ != nullptr) {
        // Relative, in the timer's 100 ns units, at least one.
        const LONGLONG kUnits = span.nanoseconds / 100;
        LARGE_INTEGER due{};
        due.QuadPart = -(kUnits > 0 ? kUnits : 1);
        if (SetWaitableTimerEx(timer_, &due, 0, nullptr, nullptr, nullptr, 0) != FALSE &&
            WaitForSingleObject(timer_, INFINITE) == WAIT_OBJECT_0) {
            return;
        }
    }
#endif
#if RAWFRAME_THREADS
    std::this_thread::sleep_for(std::chrono::nanoseconds{span.nanoseconds});
#endif
}

} // namespace rawframe::execution
