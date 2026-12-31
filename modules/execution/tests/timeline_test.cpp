// The timeline: which thread did what, what it waited for, and what is left of
// it when there is more than it holds.

#include "rawframe/execution/bounds.h"
#include "rawframe/execution/companion.h"
#include "rawframe/execution/job_scope.h"
#include "rawframe/execution/timeline.h"
#include "rawframe/test/test.h"
#include "support.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace rawframe::execution;
using rawframe::execution::testing::kOwner;
using rawframe::execution::testing::oneWorker;

namespace {

constexpr MonotonicInstant kAll{};

std::vector<TimelineSpan>
spansOf(const Timeline& timeline, std::string_view thread, std::string_view name, SpanKind kind) {
    std::vector<TimelineSpan> found;
    for (const Timeline::ThreadSpans& kThread : timeline.read(kAll)) {
        std::ranges::copy_if(kThread.spans, std::back_inserter(found), [&](const TimelineSpan& span) {
            return kThread.thread == thread && timeline.textOf(span.name) == name && span.kind == kind;
        });
    }
    return found;
}

} // namespace

RAWFRAME_TEST(AWaitNamesTheWorkThatEndedIt) {
    const SteadyClock kClock;
    Timeline timeline{kClock};
    const OnTimeline kOn{&timeline, "host"};
    {
        Companion beside{[] {
                             std::this_thread::sleep_for(std::chrono::milliseconds{20});
                         },
                         &timeline,
                         "drawing"};
        beside.begin();
        beside.finish();
        // Nothing to wait for any more, and so no wait.
        beside.finish();
    }
    const auto kAsked = spansOf(timeline, "host", "drawing", SpanKind::Ask);
    const auto kDone = spansOf(timeline, "drawing", "drawing", SpanKind::Work);
    const auto kWaited = spansOf(timeline, "host", "wait for drawing", SpanKind::Wait);
    RAWFRAME_EXPECT(kAsked.size() == 1 && kDone.size() == 1 && kWaited.size() == 1);
    if (!(kAsked.size() == 1 && kDone.size() == 1 && kWaited.size() == 1)) {
        return;
    }
    RAWFRAME_EXPECT(kDone[0].work != 0 && kAsked[0].work == kDone[0].work && kWaited[0].work == kDone[0].work);
    RAWFRAME_EXPECT(kAsked[0].began <= kDone[0].began && kWaited[0].ended >= kDone[0].ended);
}

RAWFRAME_TEST(AWaitThatGaveUpWasEndedByNothing) {
    const SteadyClock kClock;
    Timeline timeline{kClock};
    const OnTimeline kOn{&timeline, "host"};
    testing::Gate gate;
    {
        Companion beside{[&gate] {
                             gate.wait();
                         },
                         &timeline,
                         "drawing"};
        beside.begin();
        RAWFRAME_EXPECT(!beside.finishWithin(MonotonicDuration::fromMilliseconds(5)));
        // One that does not wait is no wait.
        RAWFRAME_EXPECT(!beside.finishWithin({}));
        gate.open = true;
        beside.finish();
    }
    const auto kDone = spansOf(timeline, "drawing", "drawing", SpanKind::Work);
    const auto kWaited = spansOf(timeline, "host", "wait for drawing", SpanKind::Wait);
    RAWFRAME_EXPECT(kDone.size() == 1 && kWaited.size() == 2);
    RAWFRAME_EXPECT(kWaited.size() == 2 && kWaited[0].work == 0 && kWaited[1].work == kDone[0].work);
}

RAWFRAME_TEST(JobsAreRecordedWhereTheyRan) {
    const SteadyClock kClock;
    Timeline timeline{kClock};
    const OnTimeline kOn{&timeline, "host"};
    {
        ExecutorSettings settings = oneWorker();
        settings.timeline = &timeline;
        Executor executor{settings};
        RAWFRAME_EXPECT(executor.admitOwner(kOwner, Quota{.maximumPendingTasks = 64}, "sorting").has_value());
        CancellationScope root{kClock};
        auto jobs = JobScope::create(executor, kOwner, root);
        RAWFRAME_EXPECT(jobs.has_value());
        if (!(jobs.has_value())) {
            return;
        }
        for (int job = 0; job < 8; ++job) {
            jobs->run([](CancellationToken) -> rawframe::result::Status {
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
                return {};
            });
        }
        RAWFRAME_EXPECT(jobs->join().hasValue());
    }
    // The one that waits helps, so both have some; together they have each once.
    std::vector<TimelineSpan> ran = spansOf(timeline, "cpu 1", "sorting", SpanKind::Work);
    std::ranges::copy(spansOf(timeline, "host", "sorting", SpanKind::Work), std::back_inserter(ran));
    RAWFRAME_EXPECT(ran.size() == 8);
    if (!(ran.size() == 8)) {
        return;
    }
    const auto kWaited = spansOf(timeline, "host", "wait for jobs", SpanKind::Wait);
    RAWFRAME_EXPECT(kWaited.size() == 1);
    if (!(kWaited.size() == 1)) {
        return;
    }
    // It ended with the job that ended last.
    const auto kLast = std::ranges::max_element(ran, {}, &TimelineSpan::ended);
    RAWFRAME_EXPECT(std::ranges::count(ran, kWaited[0].work, &TimelineSpan::work) == 1);
    RAWFRAME_EXPECT(kWaited[0].ended >= kLast->began);
}

RAWFRAME_TEST(ATimelineKeepsTheNewestAndNothingOfOthers) {
    ManualClock clock;
    Timeline timeline{clock};
    Timeline another{clock};
    const SpanName kName = timeline.name("step");
    // A thread without a place on it leaves nothing, nor does one of another's.
    timeline.add({.name = kName});
    {
        const OnTimeline kOn{&another, "host"};
        timeline.add({.name = kName});
    }
    const OnTimeline kOn{&timeline, "host"};
    for (std::size_t at = 0; at < kTimelineSpansPerThread + 10; ++at) {
        const SpanScope kSpan{&timeline, kName};
        clock.advance(MonotonicDuration{1000});
    }
    const auto kKept = timeline.read(kAll);
    RAWFRAME_EXPECT(kKept.size() == 1 && kKept[0].spans.size() == kTimelineSpansPerThread - 1);
    if (!(kKept.size() == 1 && kKept[0].spans.size() == kTimelineSpansPerThread - 1)) {
        return;
    }
    RAWFRAME_EXPECT(kKept[0].spans.front().began.nanoseconds == 11'000 && kKept[0].spans.back().ended == clock.now());
    // Of the last ten microseconds, the ten that ended in them and the one just before.
    const MonotonicInstant kSince{clock.now().nanoseconds - 10'000};
    RAWFRAME_EXPECT(timeline.read(kSince)[0].spans.size() == 11);
    // A second thread under a name in use has a row of its own.
    std::thread{[&] {
        const OnTimeline kToo{&timeline, "host"};
        timeline.add({.began = clock.now(), .ended = clock.now(), .name = kName});
    }}.join();
    const auto kBoth = timeline.read(kAll);
    RAWFRAME_EXPECT(kBoth.size() == 2 && kBoth[1].thread == "host" && kBoth[1].spans.size() == 1);
    // Names are bounded, in length and in number.
    const std::string kLong = std::string(kMaximumSpanNameBytes - 1, 'a') + "\xC3\xA9";
    RAWFRAME_EXPECT(timeline.textOf(timeline.name(kLong)) == std::string(kMaximumSpanNameBytes - 1, 'a'));
    for (std::size_t at = 0; at < kMaximumSpanNames; ++at) {
        static_cast<void>(timeline.name(std::to_string(at)));
    }
    RAWFRAME_EXPECT(timeline.textOf(timeline.name("one more")) == "other");
}

RAWFRAME_TEST(ATimelineIsReadWhileItIsWritten) {
    const SteadyClock kClock;
    Timeline timeline{kClock};
    const SpanName kName = timeline.name("step");
    std::atomic<bool> over{false};
    std::atomic<std::int64_t> rounds{0};
    std::thread writer{[&] {
        const OnTimeline kOn{&timeline, "host"};
        // Each span says the same thing three times, so one of two is seen.
        for (std::int64_t at = 1; !over; ++at) {
            // A quarter of the ring beside each read: a writer that never rests may go round the reader every time.
            while (!over && at > rounds * static_cast<std::int64_t>(kTimelineSpansPerThread / 4)) {
                std::this_thread::yield();
            }
            timeline.add({.began = {at}, .ended = {at}, .work = static_cast<std::uint64_t>(at), .name = kName});
        }
    }};
    std::size_t most = 0;
    for (int round = 0; round < 40 || most < kTimelineSpansPerThread / 2; ++round) {
        ++rounds;
        for (const Timeline::ThreadSpans& kThread : timeline.read(kAll)) {
            most = std::max(most, kThread.spans.size());
            std::int64_t before = 0;
            for (const TimelineSpan& kSpan : kThread.spans) {
                const bool kWhole = kSpan.began == kSpan.ended &&
                                    kSpan.work == static_cast<std::uint64_t>(kSpan.began.nanoseconds) &&
                                    (before == 0 || kSpan.began.nanoseconds == before + 1);
                if (!kWhole) {
                    RAWFRAME_EXPECT(kWhole);
                    over = true;
                    writer.join();
                    return;
                }
                before = kSpan.began.nanoseconds;
            }
        }
    }
    over = true;
    writer.join();
}

RAWFRAME_TEST(WhatTookTooLongIsToldOnce) {
    const ManualClock kClock;
    Timeline timeline{kClock, MonotonicDuration::fromMilliseconds(30)};
    timeline.judge(MonotonicDuration::fromMilliseconds(30));
    RAWFRAME_EXPECT(!timeline.takeTooLong().has_value());
    timeline.judge(MonotonicDuration::fromMilliseconds(50));
    timeline.judge(MonotonicDuration::fromMilliseconds(40));
    RAWFRAME_EXPECT(timeline.takeTooLong() == MonotonicDuration::fromMilliseconds(50));
    RAWFRAME_EXPECT(!timeline.takeTooLong().has_value());
    // Without a longest, nothing is too long.
    Timeline any{kClock};
    any.judge(MonotonicDuration::fromSeconds(9));
    RAWFRAME_EXPECT(!any.takeTooLong().has_value());
}
