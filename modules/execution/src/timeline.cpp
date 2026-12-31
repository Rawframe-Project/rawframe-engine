#include "rawframe/execution/timeline.h"

#include "rawframe/execution/bounds.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>

namespace rawframe::execution {

/// One thread's spans. Its thread alone writes, any may read meanwhile: a slot
/// is written once `count` says that the one there before is gone, so a reader
/// that finds `count` unmoved past it read it whole.
struct Timeline::Ring {
    struct Slot {
        std::array<std::atomic<std::uint64_t>, 4> words;
    };

    void put(const TimelineSpan& span) {
        const std::uint64_t kAt = count.load(std::memory_order_relaxed);
        if (slots == nullptr) {
            slots = std::make_unique<Slot[]>(kTimelineSpansPerThread);
        }
        Slot& slot = slots[kAt % kTimelineSpansPerThread];
        // Released each, so that who reads one of them reads `count` as it was
        // before it was written, or later.
        slot.words[0].store(static_cast<std::uint64_t>(span.began.nanoseconds), std::memory_order_release);
        slot.words[1].store(static_cast<std::uint64_t>(span.ended.nanoseconds), std::memory_order_release);
        slot.words[2].store(span.work, std::memory_order_release);
        slot.words[3].store(span.name.index | (std::uint64_t{static_cast<std::uint8_t>(span.kind)} << 32U),
                            std::memory_order_release);
        count.store(kAt + 1, std::memory_order_release);
    }

    [[nodiscard]] TimelineSpan at(std::uint64_t index) const {
        const Slot& slot = slots[index % kTimelineSpansPerThread];
        const std::uint64_t kNamed = slot.words[3].load(std::memory_order_acquire);
        return {.began = {static_cast<std::int64_t>(slot.words[0].load(std::memory_order_acquire))},
                .ended = {static_cast<std::int64_t>(slot.words[1].load(std::memory_order_acquire))},
                .work = slot.words[2].load(std::memory_order_acquire),
                .name = {static_cast<std::uint32_t>(kNamed)},
                .kind = static_cast<SpanKind>(kNamed >> 32U)};
    }

    const Timeline* owner = nullptr;
    std::string thread;
    /// Made at the thread's first span: one that never does anything takes none.
    std::unique_ptr<Slot[]> slots;
    std::atomic<std::uint64_t> count{0};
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

Timeline::Timeline(const MonotonicSource& clock, MonotonicDuration longest) : clock_(&clock), longest_(longest) {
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
    kRing->put(span);
}

std::uint64_t Timeline::ask(SpanName name) noexcept {
    const std::uint64_t kWork = lastWork_.fetch_add(1, std::memory_order_relaxed) + 1;
    const MonotonicInstant kNow = now();
    add({.began = kNow, .ended = kNow, .work = kWork, .name = name, .kind = SpanKind::Ask});
    return kWork;
}

void Timeline::judge(MonotonicDuration took) noexcept {
    if (longest_.nanoseconds == 0 || took <= longest_) {
        return;
    }
    std::int64_t most = tooLong_.load(std::memory_order_relaxed);
    while (took.nanoseconds > most &&
           !tooLong_.compare_exchange_weak(most, took.nanoseconds, std::memory_order_relaxed)) {
    }
}

std::optional<MonotonicDuration> Timeline::takeTooLong() noexcept {
    if (tooLong_.load(std::memory_order_relaxed) == 0) {
        return std::nullopt;
    }
    return MonotonicDuration{tooLong_.exchange(0, std::memory_order_relaxed)};
}

std::uint64_t Timeline::working() noexcept {
    return currentWork;
}

std::vector<Timeline::ThreadSpans> Timeline::read(MonotonicInstant since) const {
    const std::lock_guard kLock{mutex_};
    std::vector<ThreadSpans> threads;
    for (const std::unique_ptr<Ring>& each : rings_) {
        ThreadSpans& made = threads.emplace_back(ThreadSpans{.thread = each->thread, .spans = {}});
        const std::uint64_t kCount = each->count.load(std::memory_order_acquire);
        // Of a full ring the oldest may be written over at this moment.
        const std::uint64_t kFirst = kCount - std::min<std::uint64_t>(kCount, kTimelineSpansPerThread - 1);
        std::vector<std::uint64_t> places;
        for (std::uint64_t at = kFirst; at < kCount; ++at) {
            if (const TimelineSpan kSpan = each->at(at); kSpan.ended >= since) {
                made.spans.push_back(kSpan);
                places.push_back(at);
            }
        }
        // Those its thread wrote over meanwhile, or was about to, are of two.
        const std::uint64_t kNow = each->count.load(std::memory_order_acquire);
        const auto kWhole = std::ranges::find_if(places, [kNow](std::uint64_t at) {
            return at + kTimelineSpansPerThread > kNow;
        });
        made.spans.erase(made.spans.begin(), made.spans.begin() + (kWhole - places.begin()));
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
