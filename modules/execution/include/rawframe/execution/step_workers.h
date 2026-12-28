#pragma once

// The engine's workers for what a frame or a tick waits for: the task hooks of
// a Maul library's step, and one piece of work beside another, over an executor.

#include "rawframe/base/threads.h"
#include "rawframe/execution/share.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace rawframe::execution {

/// The most workers one step takes beside the thread that runs it. More make it
/// slower: the solver's stages are short, and each waits for the one before.
/// Of 2,048 crates on an Apple M5 Pro a step takes 2.22 ms alone, 1.10 with
/// four and 1.13 with seven.
inline constexpr std::size_t kMostStepWorkers = 4;

/// Runs the ranges that a step of Maul hands out, on `helpers` and the thread
/// that steps; or one piece of work `beside` what that thread does. A step gives the same bits however many help, which
/// is the libraries' promise.
///
/// The stepping thread is never kept: it takes the ranges that no worker has
/// begun itself, and waits for those alone that one is in, which are at their
/// end. It runs no other work meanwhile, as `JobScope` would: a job
/// of another owner may take longer than the step. A worker that comes when the
/// ranges are done leaves at once, and until it has come no other is asked in
/// its place.
class StepWorkers {
public:
    using Range = void(std::int32_t start, std::int32_t end, void* context);

    /// A step with fewer than `leastAwake` bodies awake asks for nobody: waking
    /// workers would take longer than they save.
    explicit StepWorkers(const Helpers& helpers, std::size_t leastAwake = 0) noexcept;
    StepWorkers(const StepWorkers&) = delete;
    StepWorkers& operator=(const StepWorkers&) = delete;
    /// Waits for the workers asked for, so that their owner can be retired.
    ~StepWorkers();

    /// Whether there is anybody to help: without, the hooks are left out, and
    /// the library runs its step on the calling thread by itself.
    [[nodiscard]] bool any() const noexcept;

    /// Before each step, how many bodies are awake in it.
    void begin(std::size_t awake) noexcept;

    /// The hooks, `workers` a StepWorkers. One row of ranges at a time, as a
    /// step hands them out.
    static void* enqueue(Range* run, std::int32_t count, std::int32_t least, void* context, void* workers) noexcept;
    static void finish(void* task, void* workers) noexcept;

    /// Has one worker begin `work` while the calling thread does something else;
    /// `work` writes nothing that reads. `finishBeside` returns once it is done,
    /// and does it itself where no worker came for it.
    void beside(std::function<void()> work);
    void finishBeside() noexcept;

private:
    /// Opens `count` items for whoever comes, `grain` in a turn, and asks for
    /// `most` workers.
    void open(Range* run, std::int32_t count, std::int32_t grain, std::size_t most, void* context) noexcept;
    void takeTurns() noexcept;
    void help() noexcept;

    Helpers helpers_;
    std::size_t leastAwake_;
    /// Workers a step may ask for: none for a small one.
    std::size_t most_ = 0;
    Range* run_ = nullptr;
    void* context_ = nullptr;
    std::int32_t count_ = 0;
    std::int32_t grain_ = 1;
    std::function<void()> beside_;
    /// The next item nobody has.
    std::atomic<std::int32_t> next_{0};

    base::Mutex mutex_;
    base::Condition left_;
    bool open_ = false;
    /// Workers asked for that have not come yet, and those at the ranges.
    std::size_t asked_ = 0;
    std::size_t inside_ = 0;
};

} // namespace rawframe::execution
