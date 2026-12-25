#pragma once

// The execution layer's bounds, in their one owned header.
// Every value is a hard ceiling or a contract constant, never a performance
// target. No use site restates any of them as a literal.

#include "rawframe/execution/time.h"

#include <cstddef>

namespace rawframe::execution {

// CPU worker derivation.
inline constexpr std::size_t kMinimumCpuWorkers = 1;
inline constexpr std::size_t kMaximumCpuWorkers = 64;
inline constexpr std::size_t kReservedSchedulingThreads = 1; // the thread driving the Host schedule

// Blocking-I/O workers: bounded by the device, not derived from the CPU count.
// A Host that draws has as many as the processor runs threads: until its first
// picture all but two compile pipelines, and then they sleep.
inline constexpr std::size_t kMinimumBlockingIoWorkers = 1;
inline constexpr std::size_t kMaximumBlockingIoWorkers = 32;
// Two for the files, and in a client two for the pipelines, whose compiles block
// for up to a second.
inline constexpr std::size_t kDefaultBlockingIoWorkers = 4;

// Threads of their own beside the executors (`Companion`). A client has one
// that draws beside the Host's, one that hands frames to the device and one that
// plays a scene's particles; this caps later ones.
inline constexpr std::size_t kMaximumAdmittedDedicatedLoops = 4;

// Capacities.
inline constexpr std::size_t kMaximumPendingTasksPerExecutor = 4096;
inline constexpr std::size_t kMaximumInFlightAsyncOperationsPerScope = 1024;
inline constexpr std::size_t kMaximumCancellationScopeDepth = 32;

// Progress and shutdown.
inline constexpr MonotonicDuration kMaximumBackgroundStarvationInterval = MonotonicDuration::fromMilliseconds(100);
inline constexpr MonotonicDuration kExecutorDrainBudget = MonotonicDuration::fromSeconds(1);
inline constexpr MonotonicDuration kExecutorJoinBudget = MonotonicDuration::fromSeconds(2);
// kDefaultOperationDeadline is deliberately absent: deadlines are explicit or
// there is none.

// Implementation bounds this module adds. They keep storage finite and are
// not part of the execution contract.

/// Owners with an accepted quota on one executor.
inline constexpr std::size_t kMaximumQuotaOwners = 64;
/// Bytes a task's callable may occupy inline. A task owning more state holds it
/// behind one pointer.
inline constexpr std::size_t kTaskInlineBytes = 48;

} // namespace rawframe::execution
