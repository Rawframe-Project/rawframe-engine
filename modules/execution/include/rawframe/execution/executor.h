#pragma once

#include "rawframe/base/threads.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/bounds.h"
#include "rawframe/execution/task.h"
#include "rawframe/execution/time.h"
#include "rawframe/execution/timeline.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

namespace rawframe::execution {

/// The baseline priorities. Priority never defines gameplay order.
enum class Priority : std::uint8_t {
    Critical,
    Normal,
    Background
};

/// A Host has at most one of each.
enum class ExecutorKind : std::uint8_t {
    Cpu,
    BlockingIo
};

/// Who submits work. Supplied by the caller; the executor only accounts for it.
struct OwnerId {
    std::uint64_t value = 0;
    friend constexpr bool operator==(const OwnerId&, const OwnerId&) noexcept = default;
};

/// An owner's accepted admission. There is no default quota: an owner the
/// executor has not admitted cannot submit.
struct Quota {
    /// Tasks this owner may have waiting at once, independent of priority.
    std::size_t maximumPendingTasks = 0;
    /// `critical` is for trusted owners only; scripts and packages never get it.
    bool mayUseCritical = false;
    /// Its tasks take as long as something outside the engine does that nothing
    /// here can hurry or stop, as a graphics driver's compiler: they are no
    /// stall (`ExecutorProgress`). The owner leaves workers for the others.
    bool mayOutlast = false;
};

/// Service progress, for a watchdog: work that waits or runs, and how many
/// tasks have finished. Work present while the count stands still is a
/// stall. Without that of the owners whose tasks may outlast any measure
/// (`Quota::mayOutlast`).
struct ExecutorProgress {
    std::size_t waiting = 0;
    std::size_t running = 0;
    std::uint64_t completed = 0;
};

struct ExecutorSettings {
    ExecutorKind kind = ExecutorKind::Cpu;
    /// Explicit worker count from the target or profile, clamped to the kind's
    /// bounds. Absent: CPU executors derive it from effective parallelism and
    /// blocking-I/O executors use kDefaultBlockingIoWorkers.
    std::optional<std::size_t> workers;
    /// Measures the drain and join budgets and background starvation.
    const MonotonicSource* clock = nullptr;
    /// Receives the one boundary diagnostic if shutdown overruns its budget.
    diagnostics::Emitter emitter;
    /// What each worker does is recorded here; null for nowhere.
    Timeline* timeline = nullptr;
};

/// A fixed pool of workers over one bounded queue. Submission never blocks and
/// never allocates; a full queue refuses. Its workers and a `Companion` are the
/// only threads this module starts, and nothing else in the engine starts
/// threads.
///
/// Without threads (RAWFRAME_THREADS 0, the web's main thread) it has no
/// workers: its host runs queued work with `runOne`, every helping wait runs
/// it too, and `stop` runs what was accepted on the calling thread.
class Executor {
public:
    explicit Executor(const ExecutorSettings& settings);
    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;
    /// Stops if `stop` was not called.
    ~Executor();

    /// Accepts an owner with its quota. Fails if the owner is already admitted,
    /// the quota is zero, or kMaximumQuotaOwners owners are admitted. `name` is
    /// what a timeline calls its tasks.
    [[nodiscard]] result::Status admitOwner(OwnerId owner, Quota quota, std::string_view name = "task");

    /// Withdraws an owner's quota, so its identity can be admitted again later.
    /// Fails if it has tasks waiting, or was never admitted.
    [[nodiscard]] result::Status retireOwner(OwnerId owner);

    /// Queues a task. Fails typed, and queues nothing, when admission is closed
    /// (`unavailable`), the owner has no quota or asks for a priority it may not
    /// use (`permission_denied`), or the owner's quota or the queue is full
    /// (`resource_exhausted`).
    [[nodiscard]] result::Status submit(OwnerId owner, Priority priority, Task&& task);

    /// Runs one queued task on the calling thread if there is one. This is the
    /// worker-safe wait: a thread waiting on child work helps instead of
    /// blocking the pool.
    bool runOne() noexcept;

    /// Closes admission, lets the workers drain what was accepted within
    /// kExecutorDrainBudget, and joins them within kExecutorJoinBudget. Work
    /// that overruns is never abandoned while it may still run: the executor
    /// reports it and takes the fatal path instead. Idempotent.
    void stop() noexcept;

    [[nodiscard]] ExecutorKind kind() const noexcept {
        return kind_;
    }
    [[nodiscard]] std::size_t workerCount() const noexcept {
#if RAWFRAME_THREADS
        return workers_.size();
#else
        return 0;
#endif
    }
    [[nodiscard]] std::size_t pendingTasks() const noexcept;
    [[nodiscard]] ExecutorProgress progress() const noexcept;

    /// Where its tasks are recorded, or null.
    [[nodiscard]] Timeline* timeline() const noexcept {
        return timeline_;
    }
    /// What waiting for its jobs is called there.
    [[nodiscard]] SpanName waitName() const noexcept {
        return waitName_;
    }

    /// The executor whose worker is the calling thread, or null.
    [[nodiscard]] static const Executor* current() noexcept;

private:
    static constexpr std::uint32_t kNone = UINT32_MAX;
    static constexpr std::size_t kPriorityCount = 3;

    struct Slot {
        Task task;
        std::uint32_t owner = 0; // index into owners_
        std::uint32_t next = kNone;
        bool outlasts = false; // its owner's quota says so
        SpanName name;
        std::uint64_t work = 0; // on the timeline
    };

    struct Queue {
        std::uint32_t head = kNone;
        std::uint32_t tail = kNone;
        std::size_t size = 0;
    };

    struct OwnerEntry {
        OwnerId id;
        Quota quota;
        std::size_t pending = 0;
        bool active = false; // a retired entry is reused by the next admission
        SpanName name;
    };

    /// The active entry for `owner`, or ownerCount_. Requires mutex_.
    [[nodiscard]] std::size_t findOwnerLocked(OwnerId owner) const noexcept;
#if RAWFRAME_THREADS
    void workerLoop(std::size_t index) noexcept;
#endif
    /// Takes the next task by priority, with background promoted once it has
    /// waited half the starvation interval. Requires mutex_.
    [[nodiscard]] std::optional<Slot> popLocked() noexcept;
    void runSlot(Slot& slot) noexcept;
    [[noreturn]] void overrun(const char* phase) noexcept;

    ExecutorKind kind_;
    const MonotonicSource* clock_;
    Timeline* timeline_;
    SpanName waitName_;
    diagnostics::Emitter emitter_;

    mutable base::Mutex mutex_;
    base::Condition workAvailable_;
    base::Condition idle_;
    std::vector<Slot> slots_; // kMaximumPendingTasksPerExecutor, allocated once
    std::uint32_t freeHead_ = kNone;
    std::array<Queue, kPriorityCount> queues_{};
    std::size_t pending_ = 0;
    std::size_t running_ = 0;
    std::size_t outlasting_ = 0; // of those running
    std::uint64_t completed_ = 0;
    std::optional<MonotonicInstant> backgroundWaitingSince_;
    std::array<OwnerEntry, kMaximumQuotaOwners> owners_{};
    std::size_t ownerCount_ = 0;
    bool admissionClosed_ = false;
    bool stopping_ = false;
    bool stopped_ = false;
#if RAWFRAME_THREADS
    std::size_t exitedWorkers_ = 0;

    std::vector<std::thread> workers_;
#endif
};

/// Blocking I/O is allowed on this thread: `failed_precondition` on a CPU
/// worker, where it could stall the pool. Every blocking call site
/// in the engine asks first.
[[nodiscard]] result::Status requireBlockingAllowed();

} // namespace rawframe::execution
