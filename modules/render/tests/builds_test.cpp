// What the driver compiles beside the frames: which build waits for which,
// and what the end of the device waits for. The builds here compile nothing.

#include "rawframe/render/builds.h"
#include "rawframe/test/test.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if RAWFRAME_THREADS

using namespace rawframe;

namespace {

constexpr execution::OwnerId kOwner{7};

struct Workers {
    execution::Executor executor{{.kind = execution::ExecutorKind::BlockingIo, .workers = 3}};
    Workers() {
        RAWFRAME_EXPECT(executor.admitOwner(kOwner, {.maximumPendingTasks = 3}).has_value());
    }
};

void waitFor(const std::atomic<bool>& what) {
    while (!what) {
        std::this_thread::yield();
    }
}

} // namespace

RAWFRAME_TEST(PipelinesThatShareAShaderWaitForItsFirst) {
    Workers workers;
    render::Builds builds{workers.executor, kOwner, 1};
    std::atomic<bool> release = false;
    std::atomic<bool> firstEnded = false;
    std::atomic<bool> secondWaited = false;
    std::atomic<bool> secondRan = false;
    std::atomic<bool> otherRan = false;
    builds.add(1, 1, "one", [&] {
        waitFor(release);
        firstEnded = true;
    });
    builds.add(1, 1, "after one", [&] {
        secondWaited = firstEnded.load();
        secondRan = true;
    });
    // Another shader's goes past the one that waits, beside the first.
    builds.add(2, 2, "two", [&] {
        otherRan = true;
    });
    RAWFRAME_EXPECT(!otherRan);
    // The first is compiled alone: a minute after it was seen to be it is named,
    // once, and the ones that wait are not.
    constexpr auto kMinute = execution::MonotonicDuration::fromSeconds(60);
    const auto kAt = [&](std::int64_t seconds) {
        return builds.overdue({.nanoseconds = seconds * 1'000'000'000}, kMinute);
    };
    RAWFRAME_EXPECT(kAt(5).empty() && kAt(64).empty());
    RAWFRAME_EXPECT((kAt(65) == std::vector<std::string>{"one"}) && kAt(200).empty());
    builds.allow(3);
    waitFor(otherRan);
    release = true;
    waitFor(secondRan);
    RAWFRAME_EXPECT(secondWaited);
}

RAWFRAME_TEST(WhatIsShownIsCompiledBeforeWhatIsForLater) {
    Workers workers;
    render::Builds builds{workers.executor, kOwner, 1};
    std::atomic<bool> release = false;
    std::atomic<bool> last = false;
    // One at a time, so no two write it at once.
    std::string order;
    builds.add(1, 1, "runs", [&] {
        waitFor(release);
    });
    builds.take(2, render::Turn::Later);
    builds.take(3, render::Turn::Soon);
    for (const auto& [kShader, kName] : {std::pair{2, 'l'}, std::pair{3, 's'}, std::pair{4, 'n'}, std::pair{5, 'u'}}) {
        const auto kKey = static_cast<std::uint64_t>(kShader);
        builds.add(kKey, kKey, "waits", [&order, &last, name = kName] {
            order += name;
            last = order.size() == 4;
        });
    }
    // One made for later comes into view while it waits, and one leaves it.
    builds.take(2, render::Turn::Now);
    builds.take(5, render::Turn::Later);
    release = true;
    waitFor(last);
    RAWFRAME_EXPECT(order == "lnsu");

    // Of two places what is for later takes one, so what comes into view need
    // not wait for it.
    std::atomic<bool> hold = true;
    std::atomic<bool> beside = false;
    std::atomic<bool> shown = false;
    render::Builds two{workers.executor, kOwner, 2};
    for (const std::uint64_t kLater : {6U, 7U}) {
        two.take(kLater, render::Turn::Later);
        two.add(kLater, kLater, "later", [&hold, &beside, kLater] {
            beside = beside || kLater == 7;
            while (hold) {
                std::this_thread::yield();
            }
        });
    }
    two.add(8, 8, "comes into view", [&shown] {
        shown = true;
    });
    waitFor(shown);
    RAWFRAME_EXPECT(!beside);
    hold = false;
}

RAWFRAME_TEST(TheEndOfTheBuildsWaitsForWhatRunsAlone) {
    Workers workers;
    std::atomic<bool> begun = false;
    std::atomic<bool> ended = false;
    std::atomic<bool> dropped = true;
    {
        render::Builds builds{workers.executor, kOwner, 3};
        builds.add(1, 1, "one", [&] {
            begun = true;
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
            ended = true;
        });
        builds.add(1, 1, "one", [&] {
            dropped = false;
        });
        waitFor(begun);
    }
    RAWFRAME_EXPECT(ended && dropped);
}

#endif
