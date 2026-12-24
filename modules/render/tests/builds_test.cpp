// What the driver compiles beside the frames: which build waits for which,
// and what the end of the device waits for. The builds here compile nothing.

#include "rawframe/render/builds.h"
#include "rawframe/test/test.h"

#include <atomic>
#include <chrono>
#include <thread>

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
    builds.add(1, [&] {
        waitFor(release);
        firstEnded = true;
    });
    builds.add(1, [&] {
        secondWaited = firstEnded.load();
        secondRan = true;
    });
    // Another shader's goes past the one that waits, beside the first.
    builds.add(2, [&] {
        otherRan = true;
    });
    RAWFRAME_EXPECT(!otherRan);
    builds.allow(3);
    waitFor(otherRan);
    release = true;
    waitFor(secondRan);
    RAWFRAME_EXPECT(secondWaited);
}

RAWFRAME_TEST(TheEndOfTheBuildsWaitsForWhatRunsAlone) {
    Workers workers;
    std::atomic<bool> begun = false;
    std::atomic<bool> ended = false;
    std::atomic<bool> dropped = true;
    {
        render::Builds builds{workers.executor, kOwner, 3};
        builds.add(1, [&] {
            begun = true;
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
            ended = true;
        });
        builds.add(1, [&] {
            dropped = false;
        });
        waitFor(begun);
    }
    RAWFRAME_EXPECT(ended && dropped);
}

#endif
