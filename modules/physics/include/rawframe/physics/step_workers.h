#pragma once

// The engine's workers for a step of a Maul library: its task hooks, over an
// executor.

#include "rawframe/base/threads.h"
#include "rawframe/execution/share.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace rawframe::physics {

/// The most workers one step takes beside the thread that runs it. More make it
/// slower: the solver's stages are short, and each waits for the one before.
/// Of 2,048 crates on an Apple M5 Pro a step takes 2.22 ms alone, 1.10 with
/// four and 1.13 with seven.
inline constexpr std::size_t kMostStepWorkers = 4;

/// Runs the ranges that a step of Maul hands out, on `helpers` and the thread
/// that steps. A step gives the same bits however many help, which is the
/// libraries' promise.
///
/// The stepping thread is never kept: it takes the ranges that no worker has
/// begun itself, and waits for those alone that one is in, which are at their
/// end. It runs no other work meanwhile, as `execution::JobScope` would: a job
/// of another owner may take longer than the step. A worker that comes when the
/// ranges are done leaves at once, and until it has come no other is asked in
/// its place.
class StepWorkers {
public:
    using Range = void(std::int32_t start, std::int32_t end, void* context);

    /// A step with fewer than `leastAwake` bodies awake asks for nobody: waking
    /// workers would take longer than they save.
    StepWorkers(const execution::Helpers& helpers, std::size_t leastAwake) noexcept;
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

private:
    void takeTurns() noexcept;
    void help() noexcept;

    execution::Helpers helpers_;
    std::size_t leastAwake_;
    /// Workers a step may ask for: none for a small one.
    std::size_t most_ = 0;
    Range* run_ = nullptr;
    void* context_ = nullptr;
    std::int32_t count_ = 0;
    std::int32_t grain_ = 1;
    /// The next item nobody has.
    std::atomic<std::int32_t> next_{0};

    base::Mutex mutex_;
    base::Condition left_;
    bool open_ = false;
    /// Workers asked for that have not come yet, and those at the ranges.
    std::size_t asked_ = 0;
    std::size_t inside_ = 0;
};

} // namespace rawframe::physics
