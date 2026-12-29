#pragma once

#include "rawframe/base/threads.h"
#include "rawframe/execution/time.h"
#include "rawframe/execution/timeline.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#if RAWFRAME_THREADS
#include <memory>
#endif

namespace rawframe::execution {

/// One thread of its own beside the Host's, that does one piece of work each
/// time it is asked: for work that comes every frame and may not wait behind
/// what an executor has queued. One of the dedicated loops that
/// `kMaximumAdmittedDedicatedLoops` caps, with a stack of `kCompanionStackBytes`.
///
/// Without threads (RAWFRAME_THREADS 0) `begin` does the work at once, on the
/// calling thread.
class Companion {
public:
    /// `name` is what a timeline calls the thread and what it does.
    explicit Companion(std::function<void()> work, Timeline* timeline = nullptr, std::string_view name = "companion");
    Companion(const Companion&) = delete;
    Companion& operator=(const Companion&) = delete;
    /// Waits for the work under way.
    ~Companion();

    /// Has the work done once. Only after `finish`, or `finishWithin` that said
    /// so: one piece at a time.
    void begin() noexcept;
    /// Waits until the work begun is done; at once if none is.
    void finish() noexcept;
    /// The same for no longer than `atMost`; whether it is done.
    [[nodiscard]] bool finishWithin(MonotonicDuration atMost) noexcept;

private:
    void run() noexcept;

    std::function<void()> work_;
    Timeline* timeline_;
    std::string name_;
    SpanName does_;
    SpanName waits_;
    /// The number of the work begun last.
    std::uint64_t asks_ = 0;
#if RAWFRAME_THREADS
    struct Thread;

    void loop() noexcept;

    base::Mutex mutex_;
    base::Condition changed_;
    bool asked_ = false;
    bool ending_ = false;
    std::unique_ptr<Thread> thread_;
#endif
};

} // namespace rawframe::execution
