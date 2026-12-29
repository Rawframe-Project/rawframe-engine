#pragma once

#include "rawframe/base/threads.h"
#include "rawframe/execution/time.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::execution {

/// A name a timeline was told, as a number.
struct SpanName {
    std::uint32_t index = 0;
};

enum class SpanKind : std::uint8_t {
    /// Something a thread did.
    Work,
    /// A thread stood until another had done something.
    Wait,
    /// The moment a thread asked for work that another may do; no longer than
    /// that.
    Ask,
};

/// What one thread did from one instant to another. `work` is the number of the
/// piece of work it is, waited for or asked for, by which the three find each
/// other; nought where there is none, as for a wait that gave up. A job's own
/// span may end a moment after the wait it ended.
struct TimelineSpan {
    MonotonicInstant began;
    MonotonicInstant ended;
    std::uint64_t work = 0;
    SpanName name;
    SpanKind kind = SpanKind::Work;
};

/// What each thread of a process did and when, the last of it: for finding what
/// a long frame waited for. The Host owns it and hands it on, and a null one is
/// off, which costs what records one comparison. Nothing a simulation decides
/// may read it.
///
/// Every thread writes to a ring of its own and takes no lock for it. A thread
/// has one from `OnTimeline`; what another thread records is dropped.
class Timeline {
public:
    /// `clock` is the machine's time. Each thread keeps its last
    /// `kTimelineSpansPerThread` spans.
    explicit Timeline(const MonotonicSource& clock);
    Timeline(const Timeline&) = delete;
    Timeline& operator=(const Timeline&) = delete;
    ~Timeline();

    /// The number of `text`, the same for the same text, from any thread. It
    /// takes a lock, so names are asked for once and kept. A text is cut to
    /// `kMaximumSpanNameBytes`; past `kMaximumSpanNames` all the rest share one.
    [[nodiscard]] SpanName name(std::string_view text);

    [[nodiscard]] MonotonicInstant now() const noexcept {
        return clock_->now();
    }
    /// Records a span of the calling thread.
    void add(const TimelineSpan& span) noexcept;
    /// A number for work about to be handed on, recorded as asked for here.
    [[nodiscard]] std::uint64_t ask(SpanName name) noexcept;
    /// The number of the work the calling thread is doing, or nought.
    [[nodiscard]] static std::uint64_t working() noexcept;

    /// What one thread did, in the order it ended.
    struct ThreadSpans {
        std::string thread;
        std::vector<TimelineSpan> spans;
    };
    /// What every thread did that ended at `since` or later. Only while no
    /// other thread records: once its executors and companions have ended or
    /// stand still.
    [[nodiscard]] std::vector<ThreadSpans> read(MonotonicInstant since) const;
    [[nodiscard]] std::string textOf(SpanName name) const;

private:
    friend class OnTimeline;
    friend class SpanScope;
    struct Ring;

    /// A ring under this name that no thread holds, the one let go before if
    /// there is one; null past `kMaximumTimelineThreads`. Held until `letGo`.
    [[nodiscard]] Ring* hold(std::string_view thread);
    void letGo(Ring& ring) noexcept;

    const MonotonicSource* clock_;
    std::atomic<std::uint64_t> lastWork_{0};
    mutable base::Mutex mutex_;
    std::vector<std::unique_ptr<Ring>> rings_;
    std::vector<std::string> names_;
    std::map<std::string, std::uint32_t, std::less<>> known_;
};

/// While it lives, what the calling thread records on `timeline` goes under the
/// name `thread`: after what went there before, or on a row of its own while
/// another thread has that one.
class OnTimeline {
public:
    OnTimeline(Timeline* timeline, std::string_view thread);
    OnTimeline(const OnTimeline&) = delete;
    OnTimeline& operator=(const OnTimeline&) = delete;
    ~OnTimeline();

private:
    Timeline* timeline_;
    void* before_;
    std::uint64_t workBefore_;
};

/// Records from where it is made to where it ends, on the thread it is made on.
class SpanScope {
public:
    /// `work` is the number `ask` gave for what is done in it.
    SpanScope(Timeline* timeline, SpanName name, SpanKind kind = SpanKind::Work, std::uint64_t work = 0) noexcept
        : timeline_(timeline) {
        if (timeline_ != nullptr) {
            begin(name, kind, work);
        }
    }
    SpanScope(const SpanScope&) = delete;
    SpanScope& operator=(const SpanScope&) = delete;
    ~SpanScope() {
        if (timeline_ != nullptr) {
            end();
        }
    }

    /// Of a wait: the work whose end ended it.
    void endedBy(std::uint64_t work) noexcept {
        span_.work = work;
    }

private:
    void begin(SpanName name, SpanKind kind, std::uint64_t work) noexcept;
    void end() noexcept;

    Timeline* timeline_;
    std::uint64_t workBefore_ = 0;
    TimelineSpan span_;
};

} // namespace rawframe::execution
