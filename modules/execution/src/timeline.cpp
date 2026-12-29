#include "rawframe/execution/timeline.h"

#include "rawframe/execution/bounds.h"

#include <algorithm>
#include <mutex>
#include <utility>

namespace rawframe::execution {

struct Timeline::Ring {
    const Timeline* owner = nullptr;
    std::string thread;
    /// Made at the thread's first span: one that never does anything takes none.
    std::unique_ptr<TimelineSpan[]> spans;
    std::uint64_t count = 0;
    bool held = false;
};

namespace {

// The calling thread's own, set by `OnTimeline`. Reached through a timeline
// alone, which drops what comes from another's thread.
thread_local void* currentRing = nullptr;
thread_local std::uint64_t currentWork = 0;

constexpr std::string_view kOtherName = "other";

/// `text` cut to what a name may take, and not within a character of UTF-8.
std::string_view cut(std::string_view text) noexcept {
    if (text.size() <= kMaximumSpanNameBytes) {
        return text;
    }
    std::size_t end = kMaximumSpanNameBytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    return text.substr(0, end);
}

} // namespace

Timeline::Timeline(const MonotonicSource& clock) : clock_(&clock) {
    static_cast<void>(name(kOtherName));
}

Timeline::~Timeline() = default;

SpanName Timeline::name(std::string_view text) {
    const std::string_view kText = cut(text);
    const std::lock_guard kLock{mutex_};
    if (const auto kFound = known_.find(kText); kFound != known_.end()) {
        return SpanName{kFound->second};
    }
    if (names_.size() == kMaximumSpanNames) {
        return SpanName{};
    }
    const auto kIndex = static_cast<std::uint32_t>(names_.size());
    names_.emplace_back(kText);
    known_.emplace(kText, kIndex);
    return SpanName{kIndex};
}

std::string Timeline::textOf(SpanName name) const {
    const std::lock_guard kLock{mutex_};
    return names_[name.index < names_.size() ? name.index : 0];
}

Timeline::Ring* Timeline::hold(std::string_view thread) {
    const std::string_view kThread = cut(thread);
    const std::lock_guard kLock{mutex_};
    for (const std::unique_ptr<Ring>& each : rings_) {
        if (!each->held && each->thread == kThread) {
            each->held = true;
            return each.get();
        }
    }
    if (rings_.size() == kMaximumTimelineThreads) {
        return nullptr;
    }
    rings_.push_back(std::make_unique<Ring>());
    rings_.back()->owner = this;
    rings_.back()->thread = kThread;
    rings_.back()->held = true;
    return rings_.back().get();
}

void Timeline::letGo(Ring& ring) noexcept {
    const std::lock_guard kLock{mutex_};
    ring.held = false;
}

void Timeline::add(const TimelineSpan& span) noexcept {
    auto* const kRing = static_cast<Ring*>(currentRing);
    if (kRing == nullptr || kRing->owner != this) {
        return;
    }
    if (kRing->spans == nullptr) {
        kRing->spans = std::make_unique<TimelineSpan[]>(kTimelineSpansPerThread);
    }
    kRing->spans[kRing->count % kTimelineSpansPerThread] = span;
    ++kRing->count;
}

std::uint64_t Timeline::ask(SpanName name) noexcept {
    const std::uint64_t kWork = lastWork_.fetch_add(1, std::memory_order_relaxed) + 1;
    const MonotonicInstant kNow = now();
    add({.began = kNow, .ended = kNow, .work = kWork, .name = name, .kind = SpanKind::Ask});
    return kWork;
}

std::uint64_t Timeline::working() noexcept {
    return currentWork;
}

std::vector<Timeline::ThreadSpans> Timeline::read(MonotonicDuration reach) const {
    const MonotonicInstant kNow = now();
    const std::lock_guard kLock{mutex_};
    std::vector<ThreadSpans> threads;
    for (const std::unique_ptr<Ring>& each : rings_) {
        ThreadSpans& made = threads.emplace_back(ThreadSpans{.thread = each->thread, .spans = {}});
        const std::uint64_t kKept = std::min<std::uint64_t>(each->count, kTimelineSpansPerThread);
        for (std::uint64_t at = each->count - kKept; at < each->count; ++at) {
            const TimelineSpan& kSpan = each->spans[at % kTimelineSpansPerThread];
            if (kNow - kSpan.ended <= reach) {
                made.spans.push_back(kSpan);
            }
        }
    }
    return threads;
}

OnTimeline::OnTimeline(Timeline* timeline, std::string_view thread)
    : timeline_(timeline), before_(currentRing), workBefore_(currentWork) {
    if (timeline != nullptr) {
        currentRing = timeline->hold(thread);
        currentWork = 0;
    }
}

OnTimeline::~OnTimeline() {
    if (timeline_ != nullptr && currentRing != nullptr) {
        timeline_->letGo(*static_cast<Timeline::Ring*>(currentRing));
    }
    currentRing = before_;
    currentWork = workBefore_;
}

void SpanScope::begin(SpanName name, SpanKind kind, std::uint64_t work) noexcept {
    span_ = {.began = timeline_->now(), .ended = {}, .work = work, .name = name, .kind = kind};
    if (kind == SpanKind::Work && work != 0) {
        workBefore_ = std::exchange(currentWork, work);
    }
}

void SpanScope::end() noexcept {
    if (span_.kind == SpanKind::Work && span_.work != 0) {
        currentWork = workBefore_;
    }
    span_.ended = timeline_->now();
    timeline_->add(span_);
}

} // namespace rawframe::execution
