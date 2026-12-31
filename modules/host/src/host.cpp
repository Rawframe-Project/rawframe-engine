#include "rawframe/host/host.h"

#include "phase_times.h"
#include "rawframe/base/assert.h"
#include "rawframe/base/files.h"
#include "rawframe/base/threads.h"
#include "rawframe/base/usage.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/plan.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/execution/bounds.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/companion.h"
#include "rawframe/execution/executor.h"
#include "rawframe/execution/parallelism.h"
#include "rawframe/execution/time.h"
#include "rawframe/execution/timeline.h"
#include "timeline_json.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#elif defined(_WIN32)
#include <process.h>
#endif

namespace rawframe::host {

namespace {

using diagnostics::EventIdentity;
using diagnostics::Severity;

constexpr EventIdentity kBadConfiguration{"host", "bad_configuration"};
constexpr EventIdentity kPlanProblem{"host", "plan_problem"};
constexpr EventIdentity kPlanRefused{"host", "plan_refused"};
constexpr EventIdentity kStartFailed{"host", "start_failed"};
constexpr EventIdentity kStarted{"host", "started"};
constexpr EventIdentity kStopping{"host", "stopping"};
constexpr EventIdentity kStopped{"host", "stopped"};
constexpr EventIdentity kWorkUndone{"host", "work_undone"};
constexpr EventIdentity kNotStarted{"host", "not_started"};
constexpr EventIdentity kUnknownSetting{"host", "unknown_setting"};
constexpr EventIdentity kLifecycle{"host", "lifecycle"};
constexpr EventIdentity kHealth{"host", "health"};
constexpr EventIdentity kMemoryAttribution{"host", "memory_attribution"};
constexpr EventIdentity kMemorySummary{"host", "memory_summary"};
#if RAWFRAME_FILE_SYSTEM
constexpr EventIdentity kTimelineWritten{"host", "timeline_written"};
constexpr EventIdentity kTimelineNotWritten{"host", "timeline_not_written"};
#endif

// The sink's buffer, allocated once. At 120 iterations per second a drain
// happens every 8 ms, so this holds far more than one iteration writes.
constexpr std::size_t kLogBufferBytes = 1024 * 1024;

/// What a timeline calls the thread that runs the Host schedule.
constexpr std::string_view kHostThread = "host";

#if RAWFRAME_FILE_SYSTEM
/// The Host's own work on the blocking-I/O workers: a timeline's file.
constexpr execution::OwnerId kHostOwner{1};
/// Files a run writes for frames and ticks that took too long.
constexpr std::uint32_t kMostTimelinesTooLong = 8;
#endif

std::int64_t wallNanoseconds() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool discard(void*, std::span<const char>) noexcept {
    return true;
}

std::string_view roleName(composition::TargetRole role) noexcept {
    switch (role) {
    case composition::TargetRole::DedicatedServer:
        return "dedicated_server";
    case composition::TargetRole::Client:
        return "client";
    case composition::TargetRole::Tool:
        return "tool";
    case composition::TargetRole::Test:
        return "test";
    }
    return "test";
}

std::string processIdentity() {
#if defined(__unix__) || defined(__APPLE__)
    return "pid-" + std::to_string(static_cast<long long>(::getpid()));
#elif defined(_WIN32)
    return "pid-" + std::to_string(static_cast<long long>(::_getpid()));
#else
    return "process";
#endif
}

std::optional<Severity> severityNamed(std::string_view name) noexcept {
    constexpr std::array<std::pair<std::string_view, Severity>, 6> kNames = {{
        {"trace", Severity::Trace},
        {"debug", Severity::Debug},
        {"info", Severity::Info},
        {"warning", Severity::Warning},
        {"error", Severity::Error},
        {"critical", Severity::Critical},
    }};
    for (const auto& [text, severity] : kNames) {
        if (text == name) {
            return severity;
        }
    }
    return std::nullopt;
}

struct Settings {
    std::uint64_t iterationRate = 120;
    std::uint64_t maximumIterations = 0;
    /// Steps a second of a Host whose time goes on by one an iteration, however
    /// long that takes; nought for the machine's time.
    std::uint64_t stepRate = 0;
    std::optional<std::size_t> cpuWorkers;
    /// Absent: `ioWorkersFor` the role.
    std::optional<std::size_t> ioWorkers;
    execution::MonotonicDuration shutdownBudget = execution::MonotonicDuration::fromSeconds(5);
    /// Two seconds, so a normal shutdown, the drain and the composition's
    /// stop, stays within the 8 s at their defaults.
    execution::MonotonicDuration drain = execution::MonotonicDuration::fromSeconds(2);
    execution::MonotonicDuration stall = execution::MonotonicDuration::fromSeconds(10);
    std::optional<execution::MonotonicDuration> supervisorGrace;
    Severity minimumSeverity = Severity::Info;
    /// Development builds only: how long each iteration waits after
    /// its Worlds ran and before it presents, as a slow frame's drawing
    /// holds a client, so a test plays one whose frames are long inside
    /// them; nought for none.
    execution::MonotonicDuration drawing{};
    /// Whether `present` runs on a thread of its own beside the next iteration.
    bool drawingBeside = false;
    /// Where what each thread did last is written as the run ends; absent for a
    /// run that records none of it.
    std::optional<std::string> timelineFile;
    execution::MonotonicDuration timelineReach = execution::MonotonicDuration::fromSeconds(5);
    /// How long a frame or a tick may take before what led to it is written at
    /// once; nought for any length.
    execution::MonotonicDuration longest{};
};

/// The longest an iteration waits for the picture before it, three ticks of 60
/// a second, which a World makes up in one iteration: past it the World goes on
/// and takes over no new picture, rather than stand while one takes long to
/// draw, as the first in a new place may.
constexpr execution::MonotonicDuration kLongestWaitForPicture = execution::MonotonicDuration::fromMilliseconds(50);

/// Threads worth drawing beside the Host: its own, the one that draws, and one
/// for the work both hand out.
bool drawsBesideByDefault() noexcept {
    return execution::effectiveParallelism() >= 3;
}

/// A phone takes a window's surface away in a call of its own, within which
/// nothing may be drawing to it.
bool mayDrawBeside(composition::Platform platform) noexcept {
    return RAWFRAME_THREADS != 0 && platform != composition::Platform::Android &&
           platform != composition::Platform::Ios;
}

/// What may draw compiles its pipelines on them until its first picture, on as
/// many as the processor runs threads.
std::size_t ioWorkersFor(composition::TargetRole role) noexcept {
    return role == composition::TargetRole::Client || role == composition::TargetRole::Tool
               ? std::max(execution::effectiveParallelism(), execution::kDefaultBlockingIoWorkers)
               : execution::kDefaultBlockingIoWorkers;
}

/// The longest a normal stop can take: the drain and the composition's stop.
execution::MonotonicDuration normalShutdownBound(const Settings& settings) noexcept {
    return settings.drain + settings.shutdownBudget;
}

/// The longest a stop can take: the drain, the composition's stop, then the
/// blocking-I/O and CPU executors each draining and joining.
execution::MonotonicDuration shutdownBound(const Settings& settings) noexcept {
    const execution::MonotonicDuration kExecutor = execution::kExecutorDrainBudget + execution::kExecutorJoinBudget;
    return settings.drain + settings.shutdownBudget + kExecutor + kExecutor;
}

/// Reads the host keys. Returns the key at fault on failure.
std::optional<std::string_view> readSettings(const composition::Configuration& configuration,
                                             Settings& settings,
                                             std::uint32_t shutdownBudgetMs,
                                             composition::Platform platform) {
    const auto kRate = configuration.unsignedInteger("host.iteration_rate", settings.iterationRate);
    if (!kRate.has_value() || *kRate == 0 || *kRate > 10'000) {
        return "host.iteration_rate";
    }
    settings.iterationRate = *kRate;
    const auto kMaximum = configuration.unsignedInteger("host.maximum_iterations", 0);
    if (!kMaximum.has_value()) {
        return "host.maximum_iterations";
    }
    settings.maximumIterations = *kMaximum;
    const auto kSteps = configuration.unsignedInteger("host.step_rate", 0);
    // A step past a quarter of a second is one a World gives up catching up on.
    if (!kSteps.has_value() || *kSteps > 1000 || (*kSteps != 0 && *kSteps < 5)) {
        return "host.step_rate";
    }
    settings.stepRate = *kSteps;
    if (configuration.text("host.cpu_workers")) {
        const auto kWorkers = configuration.unsignedInteger("host.cpu_workers", 0);
        if (!kWorkers.has_value()) {
            return "host.cpu_workers";
        }
        settings.cpuWorkers = static_cast<std::size_t>(*kWorkers);
    }
    if (configuration.text("host.io_workers")) {
        const auto kIo = configuration.unsignedInteger("host.io_workers", 0);
        if (!kIo.has_value()) {
            return "host.io_workers";
        }
        settings.ioWorkers = static_cast<std::size_t>(*kIo);
    }
    const auto kBudget = configuration.unsignedInteger("host.shutdown_budget_ms", shutdownBudgetMs);
    if (!kBudget.has_value() || *kBudget == 0 || *kBudget > 600'000) {
        return "host.shutdown_budget_ms";
    }
    settings.shutdownBudget = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(*kBudget));
    const auto kDrain = configuration.unsignedInteger("host.drain_ms", 2000);
    if (!kDrain.has_value() || *kDrain > 600'000) {
        return "host.drain_ms";
    }
    settings.drain = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(*kDrain));
    const auto kStall = configuration.unsignedInteger("host.stall_ms", 10'000);
    if (!kStall.has_value() || *kStall < 100 || *kStall > 600'000) {
        return "host.stall_ms";
    }
    settings.stall = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(*kStall));
    const auto kDrawing = configuration.unsignedInteger("host.drawing_ms", 0);
    if (!kDrawing.has_value() || *kDrawing > 10'000 || (RAWFRAME_SHIPPING != 0 && *kDrawing != 0)) {
        return "host.drawing_ms";
    }
    settings.drawing = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(*kDrawing));
    const auto kBeside = configuration.truth("host.drawing_beside", drawsBesideByDefault());
    if (!kBeside.has_value()) {
        return "host.drawing_beside";
    }
    // A stepped Host asks after each picture whether its time may go on.
    settings.drawingBeside = *kBeside && settings.stepRate == 0 && mayDrawBeside(platform);
    settings.timelineFile = configuration.path("timeline.file");
    if (settings.timelineFile.has_value() && (settings.timelineFile->empty() || RAWFRAME_FILE_SYSTEM == 0)) {
        return "timeline.file";
    }
    const auto kReach = configuration.unsignedInteger("timeline.seconds", 5);
    if (!kReach.has_value() || *kReach == 0 || *kReach > 60) {
        return "timeline.seconds";
    }
    settings.timelineReach = execution::MonotonicDuration::fromSeconds(static_cast<std::int64_t>(*kReach));
    const auto kLongest = configuration.unsignedInteger("timeline.longer_than_ms", 0);
    if (!kLongest.has_value() || *kLongest > 60'000 || (*kLongest != 0 && !settings.timelineFile.has_value())) {
        return "timeline.longer_than_ms";
    }
    settings.longest = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(*kLongest));
    if (configuration.text("host.supervisor_grace_ms")) {
        const auto kGrace = configuration.unsignedInteger("host.supervisor_grace_ms", 0);
        if (!kGrace.has_value() || *kGrace > 3'600'000) {
            return "host.supervisor_grace_ms";
        }
        settings.supervisorGrace = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(*kGrace));
    }
    if (settings.supervisorGrace) {
        // Every shutdown phase together stays under the grace a
        // supervisor gives, with a margin of a tenth of it, at least a second.
        const execution::MonotonicDuration kMargin =
            std::max(execution::MonotonicDuration::fromSeconds(1),
                     execution::MonotonicDuration{settings.supervisorGrace->nanoseconds / 10});
        if (shutdownBound(settings) + kMargin > *settings.supervisorGrace) {
            return "host.supervisor_grace_ms";
        }
    }
    if (const auto kSeverity = configuration.text("diagnostics.minimum_severity")) {
        const auto kParsed = severityNamed(*kSeverity);
        if (!kParsed) {
            return "diagnostics.minimum_severity";
        }
        settings.minimumSeverity = *kParsed;
    }
    return std::nullopt;
}

/// The executor progress evidence: work waits or runs while no task
/// finishes. A long task alone is a stall too; nothing a Host runs should
/// hold a worker for seconds, but what waits for something outside the engine
/// and says so (`Quota::mayOutlast`).
class StallWatch {
public:
    explicit StallWatch(execution::MonotonicInstant start) noexcept : since_(start) {
    }

    composition::Health check(const execution::ExecutorProgress& progress,
                              execution::MonotonicInstant now,
                              execution::MonotonicDuration limit) noexcept {
        if (progress.waiting + progress.running == 0 || progress.completed != completed_) {
            completed_ = progress.completed;
            since_ = now;
            return composition::Health::Healthy;
        }
        const std::int64_t kStalled = (now - since_).nanoseconds;
        if (kStalled >= limit.nanoseconds) {
            return composition::Health::Unhealthy;
        }
        return kStalled * 2 >= limit.nanoseconds ? composition::Health::Degraded : composition::Health::Healthy;
    }

private:
    std::uint64_t completed_ = 0;
    execution::MonotonicInstant since_;
};

} // namespace

struct Host::State {
    explicit State(const HostRequest& given)
        : request(given), configuration(given.configuration != nullptr ? *given.configuration : emptyConfiguration()),
          write(given.log.write != nullptr ? given.log.write : &discard), process(processIdentity()),
          // Diagnostics first, so everything after can report. The sink's
          // buffer is the only allocation on the log path.
          sink(diagnostics::StreamInfo{.processIdentity = process,
                                       .processStartWallUnixNanoseconds = wallNanoseconds(),
                                       .buildReceipt = "unreleased",
                                       .profile = roleName(given.role),
                                       .configuration = RAWFRAME_CONFIGURATION_NAME,
                                       .targetRole = roleName(given.role),
                                       .session = ""},
               // A local log is operator-owned, so it may hold personal data;
               // a sink leaving the machine would declare a lower clearance.
               diagnostics::Sensitivity::Personal,
               kLogBufferBytes),
          badKey(readSettings(configuration, settings, given.defaultShutdownBudgetMs, given.platform)), sinks{&sink},
          router(diagnostics::RouterSettings{.minimumSeverity = settings.minimumSeverity,
                                             .monotonic = &diagnostics::steadyClockNanoseconds,
                                             .wall = &wallNanoseconds},
                 sinks),
          emitter(router.emitter()), cpuWatch(clock.now()), ioWatch(clock.now()), drainStart(clock.now()),
          born(clock.now()) {
        if (settings.timelineFile.has_value() && !badKey) {
            timeline.emplace(clock, settings.longest);
            iterates = timeline->name("iteration");
        }
    }

    [[nodiscard]] execution::Timeline* recorded() noexcept {
        return timeline.has_value() ? &*timeline : nullptr;
    }

    static const composition::Configuration& emptyConfiguration() noexcept {
        static const composition::Configuration kEmpty;
        return kEmpty;
    }

    void drainLog() noexcept {
        static_cast<void>(sink.drain(write, request.log.context));
    }

    void publish() noexcept {
        if (request.status.publish != nullptr) {
            request.status.publish(status, request.status.context);
        }
    }

    /// The lifecycle, each move logged. Participants read it through
    /// their context; only the Host's caller moves it.
    void enter(composition::HostState to, std::string_view reason) noexcept {
        const composition::HostState kFrom = lifecycle.state();
        if (lifecycle.enter(to)) {
            status.state = to;
            publish();
            emitter.log(Severity::Info,
                        kLifecycle,
                        "host lifecycle",
                        {diagnostics::field("state", composition::describe(to)),
                         diagnostics::field("from", composition::describe(kFrom)),
                         diagnostics::field("reason", reason)});
        }
    }

    void shutDown() noexcept {
        root->cancel(execution::CancelReason::OwnerStopping);
#if RAWFRAME_FILE_SYSTEM
        // The executor gives its work a second, and a long text on a slow disk
        // may take more: what has not begun is taken back, and what has is
        // waited for.
        {
            const std::scoped_lock kLock{tooLongMutex};
            unwritten.swap(tooLong);
        }
        {
            const std::scoped_lock kWritten{tooLongWriting};
        }
#endif
        io->stop();
        cpu->stop();
    }

    /// The one record of why a refused start ends the run.
    void logExit(HostExit reason) noexcept {
        emitter.log(Severity::Critical,
                    kNotStarted,
                    "the host did not start",
                    {diagnostics::field("exit", describe(reason)),
                     diagnostics::field("exitCode", static_cast<std::uint64_t>(exitCode(reason)))});
    }

    void drainFrom(std::string_view reason) noexcept {
        drainStart = clock.now();
        enter(composition::HostState::Draining, reason);
    }

    /// Composes and starts; false, with everything rolled back and logged,
    /// when that was refused.
    bool start() noexcept {
        const execution::OnTimeline kOn{recorded(), kHostThread};
        emitter.log(Severity::Info,
                    kLifecycle,
                    "host lifecycle",
                    {diagnostics::field("state", composition::describe(composition::HostState::Starting))});
        publish();
        if (badKey) {
            emitter.log(Severity::Critical,
                        kBadConfiguration,
                        "a host setting is malformed or out of range",
                        {diagnostics::field("key", *badKey)});
            startExit = HostExit::InvalidLaunchDescriptor;
            logExit(startExit);
            enter(composition::HostState::Failed, "bad_configuration");
            drainLog();
            return false;
        }

        enter(composition::HostState::Preparing, "configured");
        cpu.emplace(execution::ExecutorSettings{.kind = execution::ExecutorKind::Cpu,
                                                .workers = settings.cpuWorkers,
                                                .clock = &clock,
                                                .emitter = emitter,
                                                .timeline = recorded()});
        io.emplace(execution::ExecutorSettings{.kind = execution::ExecutorKind::BlockingIo,
                                               .workers = settings.ioWorkers.value_or(ioWorkersFor(request.role)),
                                               .clock = &clock,
                                               .emitter = emitter,
                                               .timeline = recorded()});
        root.emplace(clock);
#if RAWFRAME_FILE_SYSTEM
        if (timeline.has_value()) {
            RAWFRAME_CHECK(
                io->admitOwner(kHostOwner, execution::Quota{.maximumPendingTasks = kMostTimelinesTooLong}, "timeline")
                    .has_value(),
                "the first owner of a new executor is admitted");
        }
#endif

        std::vector<composition::Problem> problems;
        // What the caller lends, and whether the Host was asked to stop.
        lentAll.assign(request.lent.begin(), request.lent.end());
        lentAll.push_back(
            composition::LentCapability{composition::kStopRequest.name, composition::provideAs(stopRequest)});
        std::vector<std::string_view> lent;
        for (const composition::LentCapability& each : lentAll) {
            lent.push_back(each.name);
        }
        auto composed = composition::compose(composition::CompositionRequest{.registrars = request.registrars,
                                                                             .role = request.role,
                                                                             .platform = request.platform,
                                                                             .lent = lent,
                                                                             .shutdownBudget = settings.shutdownBudget},
                                             problems);
        if (!composed.has_value()) {
            for (const composition::Problem& problem : problems) {
                emitter.log(Severity::Error,
                            kPlanProblem,
                            problem.detail,
                            {diagnostics::field("problem", composition::describe(problem.kind)),
                             diagnostics::field("subject", std::string_view{problem.subject})});
            }
            emitter.log(Severity::Critical, kPlanRefused, "the composition plan was refused");
            startExit = HostExit::UnsupportedConfiguration;
            logExit(startExit);
            enter(composition::HostState::Failed, "plan_refused");
            shutDown();
            drainLog();
            return false;
        }
        plan.emplace(std::move(*composed));

        composition.emplace(
            *plan,
            composition::HostServices{
                .clock = settings.stepRate != 0 ? static_cast<const execution::MonotonicSource*>(&steps) : &clock,
                .machine = &clock,
                .scope = &*root,
                .cpu = &*cpu,
                .blockingIo = &*io,
                .emitter = emitter,
                .timeline = recorded(),
                .configuration = &configuration,
                .lifecycle = &lifecycle,
                .files = request.files,
                .lent = lentAll});
        period = execution::MonotonicDuration{static_cast<std::int64_t>(1'000'000'000 / settings.iterationRate)};
        next = clock.now();
#if RAWFRAME_THREADS
        if (plan->ahead() > 0) {
            result::Status started = composition->constructAhead();
            const bool kShows = started.has_value() && composition->showsLoading();
            if (kShows) {
                // Beside the start of those ahead too: opening the device takes
                // as long as reading much of a game.
                constructing.emplace(
                    [this] {
                        constructed = composition->constructRest();
                    },
                    recorded(),
                    "constructing");
                constructing->begin();
            } else if (started.has_value()) {
                started = composition->constructRest();
            }
            if (started.has_value()) {
                started = composition->startAhead();
            }
            if (!started.has_value()) {
                abandon();
                refuse(started.error());
                return false;
            }
            // `iterate` goes on from here.
            return kShows || join();
        }
#endif
        if (auto started = composition->start(); !started.has_value()) {
            refuse(started.error());
            return false;
        }
        return activate();
    }

    /// Starts what was constructed beside, and opens admission; false where
    /// either was refused.
    bool join() noexcept {
        constructing.reset();
        result::Status started = std::move(constructed);
        if (started.has_value()) {
            started = composition->startRest();
        }
        if (!started.has_value()) {
            refuse(started.error());
            return false;
        }
        return activate();
    }

    /// Ends what is constructed beside early, if anything is.
    void abandon() noexcept {
        if (constructing.has_value()) {
            root->cancel(execution::CancelReason::OwnerStopping);
            constructing.reset();
        }
    }

    /// Logs why the start was refused, and takes down what there is of it.
    void refuse(const result::Error& error) noexcept {
        // What the failure was about, as its owners recorded it: `key:
        // value` pairs, such as a Kest program's first diagnostic.
        std::string context;
        for (const result::ContextField& each : error.context()) {
            context += context.empty() ? "" : "; ";
            context += each.key;
            context += ": ";
            context += each.value;
        }
        emitter.log(Severity::Critical,
                    kStartFailed,
                    error.description(),
                    {diagnostics::field("errorClass", result::describe(error.errorClass())),
                     diagnostics::field("context", std::string_view{context})});
        refused = true;
        startExit = startupExit(error.errorClass());
        logExit(startExit);
        enter(composition::HostState::Failed, "start_failed");
        composition->stop();
        composition.reset();
        shutDown();
        drainLog();
    }

    /// With every participant started: the settings nobody read refused, and
    /// admission opened.
    bool activate() noexcept {
        // Every key is some participant's, or the Host's: one nothing read is
        // not a setting of this process.
        if (const std::vector<std::string_view> kUnknown = configuration.unread(); !kUnknown.empty()) {
            for (const std::string_view kKey : kUnknown) {
                emitter.log(Severity::Critical,
                            kUnknownSetting,
                            "a configuration key is no setting of this process",
                            {diagnostics::field("key", kKey)});
            }
            refused = true;
            startExit = HostExit::InvalidLaunchDescriptor;
            logExit(startExit);
            enter(composition::HostState::Failed, "unknown_setting");
            composition->stop();
            composition.reset();
            shutDown();
            drainLog();
            return false;
        }
        emitter.log(Severity::Info,
                    kStarted,
                    "host started",
                    {diagnostics::field("participants", plan->participants().size()),
                     diagnostics::field("cpuWorkers", cpu->workerCount()),
                     diagnostics::field("shutdownBoundMs", shutdownBound(settings).nanoseconds / 1'000'000),
                     diagnostics::field("normalShutdownBoundMs", normalShutdownBound(settings).nanoseconds / 1'000'000),
                     // The fresh ready memory and start time,
                     // and processor time so far; nought where the
                     // platform does not say.
                     diagnostics::field("residentBytes", base::residentBytes().value_or(0)),
                     diagnostics::field("readyMs", (clock.now() - born).nanoseconds / 1'000'000),
                     diagnostics::field("cpuMs", base::cpuNanoseconds().value_or(0) / 1'000'000)});
        const bool kPresents = std::ranges::any_of(plan->participants(), [](const auto& participant) {
            return (participant.hostPhases & composition::hostPhaseBit(composition::HostPhase::Present)) != 0;
        });
        if (settings.drawingBeside && kPresents) {
            drawer.emplace(
                [this] {
                    composition->runHostPhase(composition::HostPhase::Present, drawnFrame);
                    drawnAt = clock.now();
                },
                recorded(),
                "drawing");
        }
        enter(composition::HostState::Ready, "started");
        // Immediate activation, the only policy until a supervised one is
        // accepted: admission opens as soon as the Host is ready.
        enter(composition::HostState::Active, "immediate");
        next = clock.now();
        return true;
    }

    /// One iteration while the rest is constructed beside: the phases of those
    /// that started ahead, until it is there. False where the start was refused,
    /// or a stop was asked for.
    bool iterateLoading() noexcept {
        if (constructing->finishWithin({})) {
            return join();
        }
        if (request.stopRequested != nullptr && request.stopRequested->load(std::memory_order_acquire)) {
            return false;
        }
        const composition::HostFrame kFrame{
            .iteration = loadingIteration++,
            .now = participantsNow(),
            .suspended = request.suspended != nullptr && request.suspended->load(std::memory_order_acquire),
            .shown =
                request.shown != nullptr ? request.shown->load(std::memory_order_acquire) : composition::Shown::InFront,
            .loading = true};
        for (std::size_t at = 0; at < composition::kHostPhaseCount; ++at) {
            const auto kPhase = static_cast<composition::HostPhase>(at);
            composition->runHostPhase(kPhase, kFrame);
            if (kPhase == composition::HostPhase::Maintenance) {
                drainLog();
            }
        }
        pace();
        return true;
    }

    /// The time the participants are at.
    execution::MonotonicInstant participantsNow() const noexcept {
        return settings.stepRate != 0 ? steps.now() : clock.now();
    }

    /// Goes on to the next step of a stepped Host's time, unless a participant
    /// asks for it to stand.
    void step() noexcept {
        if (settings.stepRate == 0 || composition->holdsTime()) {
            return;
        }
        // Each as long as the others and rounded up: a tick is owed once all its
        // time has gone by, from whichever step a World counts.
        steps.advance(execution::MonotonicDuration{
            static_cast<std::int64_t>((1'000'000'000 + settings.stepRate - 1) / settings.stepRate)});
        ++stepped;
    }

    /// Sets when the next iteration is due.
    void pace() noexcept {
        if (settings.stepRate != 0) {
            next = clock.now();
            return;
        }
        next = next + period;
        const execution::MonotonicInstant kNow = clock.now();
        if (kNow >= next && (kNow - next) > period) {
            // Far behind: pace from now instead of bursting to catch up. The
            // World pacer, not the Host loop, owns catching up on ticks.
            next = kNow;
        }
    }

    /// One iteration of the Host schedule. False when the run has ended: the
    /// iteration bound reached, or a drain over.
    bool iterate() noexcept {
        const execution::OnTimeline kOn{recorded(), kHostThread};
        const execution::SpanScope kSpan{recorded(), iterates};
        if (constructing.has_value()) {
            return iterateLoading();
        }
        // A stepped Host's bound is of its steps: how many iterations its time
        // stands for hangs on the machine. The last is waited for as the others.
        if (settings.maximumIterations != 0 &&
            (settings.stepRate != 0 ? stepped : iteration) >= settings.maximumIterations && !composition->holdsTime()) {
            return false;
        }
        // A stop request, or an unhealthy report, drains: admission closes
        // and play goes on until no participant serves a connection or the
        // drain's time is up. Repeated requests change nothing. The
        // iteration bound ends the run where it falls, draining or not.
        if (lifecycle.state() == composition::HostState::Active) {
            if (request.stopRequested != nullptr && request.stopRequested->load(std::memory_order_acquire)) {
                drainFrom("stop_requested");
            } else if (health.health == composition::Health::Unhealthy) {
                drainFrom("unhealthy");
            }
        }
        if (lifecycle.state() == composition::HostState::Draining &&
            (composition->connections() == 0 || clock.now() - drainStart >= settings.drain)) {
            return false;
        }
        step();
        const execution::MonotonicInstant kBegan = clock.now();
        const composition::HostFrame kFrame{
            .iteration = iteration,
            .now = settings.stepRate != 0 ? steps.now() : kBegan,
            .suspended = request.suspended != nullptr && request.suspended->load(std::memory_order_acquire),
            .shown = request.shown != nullptr ? request.shown->load(std::memory_order_acquire)
                                              : composition::Shown::InFront};
        execution::MonotonicDuration waited;
        std::optional<execution::MonotonicDuration> presentedAfter;
        bool extracts = true;
        for (std::size_t at = 0; at < composition::kHostPhaseCount; ++at) {
            const auto kPhase = static_cast<composition::HostPhase>(at);
            if (kPhase == composition::HostPhase::PresentationExtract) {
#if RAWFRAME_THREADS
                if (settings.drawing.nanoseconds > 0) {
                    std::this_thread::sleep_for(std::chrono::nanoseconds{settings.drawing.nanoseconds});
                }
#endif
                // The one place where the two threads meet: the picture before
                // is made, and what the next is made of may be written.
                const execution::MonotonicInstant kMeeting = clock.now();
                extracts = meet(kLongestWaitForPicture, presentedAfter);
                waited = clock.now() - kMeeting;
                iterationsWithoutPicture += extracts ? 0 : 1;
            }
            if (!extracts &&
                (kPhase == composition::HostPhase::PresentationExtract || kPhase == composition::HostPhase::Present)) {
                continue;
            }
            if (kPhase == composition::HostPhase::Present && drawer.has_value() && !composition->keepsInRow()) {
                drawnFrame = kFrame;
                composition->beginBeside();
                drawing = true;
                drawer->begin();
                ++picturesBeside;
                continue;
            }
            composition->runHostPhase(kPhase, kFrame);
            if (kPhase == composition::HostPhase::Present) {
                presentedAfter = clock.now() - kBegan;
            } else if (kPhase == composition::HostPhase::Maintenance) {
                drainLog();
            }
        }
        phaseTimes.add(
            *composition,
            {.whole = clock.now() - kBegan, .waited = waited, .extracted = extracts, .presentedAfter = presentedAfter});
#if !RAWFRAME_THREADS
        // Without workers the Host runs what was queued, between iterations
        // as a worker would have beside them.
        while (io->runOne() || cpu->runOne()) {
        }
#endif
        writeTooLong();
        ++iteration;
        status.iteration = iteration;
        watchHealth();
        if (iteration % settings.iterationRate == 0) {
            sampleMemory();
        }
        pace();
        return true;
    }

    /// Waits for the picture being made beside, no longer than `atMost`; whether
    /// there is none any more. What it came to counts from here: how it failed,
    /// if it did, and how long after its iteration began it was handed over.
    bool meet(execution::MonotonicDuration atMost,
              std::optional<execution::MonotonicDuration>& presentedAfter) noexcept {
        if (!drawing) {
            return true;
        }
        if (!drawer->finishWithin(atMost)) {
            return false;
        }
        settle();
        presentedAfter = drawnAt - drawnFrame.now;
        return true;
    }

    /// Waits for the picture being made beside, however long it takes.
    void settle() noexcept {
        if (!std::exchange(drawing, false)) {
            return;
        }
        drawer->finish();
        composition->endBeside();
    }

#if RAWFRAME_FILE_SYSTEM
    /// `threads` written to `path`, on any thread, and said; `tookMs` and
    /// `which` where it is for a frame or a tick that took too long.
    void writeTimeline(std::vector<execution::Timeline::ThreadSpans> threads,
                       const std::string& path,
                       std::uint64_t tookMs,
                       std::uint64_t which) noexcept {
        const TimelineText kText = timelineJson(*timeline, std::move(threads), roleName(request.role));
        if (!base::replaceFile(path, std::as_bytes(std::span{kText.json}))) {
            emitter.log(Severity::Warning, kTimelineNotWritten, "the timeline's file cannot be written");
            return;
        }
        emitter.log(Severity::Info,
                    kTimelineWritten,
                    "what each thread did last, in Chrome's trace format, which Perfetto opens",
                    {diagnostics::field("spans", kText.spans),
                     diagnostics::field("bytes", kText.json.size()),
                     diagnostics::field("ms", kText.reach.nanoseconds / 1'000'000),
                     diagnostics::field("tooLongMs", tookMs),
                     diagnostics::field("long", which)});
    }

    /// The next file of a frame or a tick that took too long, unless the stop
    /// has taken it back.
    void writeNextTooLong() noexcept {
        const std::scoped_lock kWriting{tooLongWriting};
        TooLong oldest;
        {
            const std::scoped_lock kLock{tooLongMutex};
            if (tooLong.empty()) {
                return;
            }
            oldest = std::move(tooLong.front());
            tooLong.erase(tooLong.begin());
        }
        writeTimeline(std::move(oldest.threads), oldest.path, oldest.tookMs, oldest.which);
    }
#endif

    /// Writes what each thread did from the last seconds before `ended`, the
    /// last iteration's end, to the end of the stop, where the configuration
    /// asked for it. Once the workers have ended, so that nothing is missing;
    /// then the files for long frames that no worker had begun.
    void writeWhole([[maybe_unused]] execution::MonotonicInstant ended) noexcept {
#if RAWFRAME_FILE_SYSTEM
        if (timeline.has_value()) {
            writeTimeline(
                timeline->read({ended.nanoseconds - settings.timelineReach.nanoseconds}), *settings.timelineFile, 0, 0);
            for (TooLong& each : unwritten) {
                writeTimeline(std::move(each.threads), each.path, each.tookMs, each.which);
            }
            unwritten.clear();
        }
#endif
    }

    /// After an iteration: where a frame or a tick took too long, what led to it
    /// goes to a file of its own, on a worker. The first few of a run, each with
    /// time of its own in it.
    void writeTooLong() noexcept {
#if RAWFRAME_FILE_SYSTEM
        const std::optional<execution::MonotonicDuration> kTook =
            timeline.has_value() ? timeline->takeTooLong() : std::nullopt;
        const execution::MonotonicInstant kNow = clock.now();
        if (!kTook.has_value() || timelinesTooLong == kMostTimelinesTooLong ||
            (tooLongAt.has_value() && kNow - *tooLongAt < settings.timelineReach)) {
            return;
        }
        tooLongAt = kNow;
        const std::filesystem::path kWhole{*settings.timelineFile};
        const std::string kName =
            kWhole.stem().string() + "-long-" + std::to_string(++timelinesTooLong) + kWhole.extension().string();
        TooLong made{.threads = timeline->read({kNow.nanoseconds - settings.timelineReach.nanoseconds}),
                     .path = kWhole.parent_path().empty() ? kName : (kWhole.parent_path() / kName).string(),
                     .tookMs = static_cast<std::uint64_t>(kTook->nanoseconds / 1'000'000),
                     .which = timelinesTooLong};
        {
            const std::scoped_lock kLock{tooLongMutex};
            tooLong.push_back(std::move(made));
        }
        // One the queue has no room for is written at the end.
        static_cast<void>(io->submit(kHostOwner, execution::Priority::Background, execution::Task{[this]() noexcept {
                                         writeNextTooLong();
                                     }}));
#endif
    }

    /// The memory attribution, once a second while running:
    /// what each participant says it holds, and what the process holds, the
    /// last seen and the most.
    void sampleMemory() {
        composition->memory(reports);
        for (const composition::Composition::MemoryReport& report : reports) {
            auto kept = std::ranges::find(attribution, report.participant, &Attributed::participant);
            if (kept == attribution.end()) {
                attribution.push_back(Attributed{.participant = report.participant});
                kept = attribution.end() - 1;
            }
            kept->steady = report.bytes;
            kept->peak = std::max(kept->peak, report.bytes);
        }
        resident = base::residentBytes().value_or(0);
        fileBacked = base::fileResidentBytes().value_or(0);
        heap = base::heapUsage().value_or(base::HeapUsage{});
    }

    /// Once, at stop: each participant's attribution, then the process's.
    void logMemory() noexcept {
        if (resident == 0) {
            return;
        }
        std::uint64_t attributed = 0;
        for (const Attributed& each : attribution) {
            attributed += each.steady;
            emitter.log(Severity::Info,
                        kMemoryAttribution,
                        "memory a participant holds, as it counts it",
                        {diagnostics::field("participant", each.participant),
                         diagnostics::field("steadyBytes", each.steady),
                         diagnostics::field("peakBytes", each.peak)});
        }
        const std::uint64_t kUnattributed = resident > attributed + fileBacked ? resident - attributed - fileBacked : 0;
        // The unattributed remainder split by the allocator's count:
        // heap no participant claims (MsQuic's pools, diagnostics, the
        // Host's own), the allocator's free space, and what lies outside
        // the heap (stacks, static data). The allocator counts pages it has
        // not touched yet, which are not resident, so each part is capped
        // by what is left of the remainder: an estimate, nought where the
        // platform does not say.
        const std::uint64_t kHeapUnclaimed =
            std::min(heap.inUseBytes > attributed ? heap.inUseBytes - attributed : 0, kUnattributed);
        const std::uint64_t kAllocatorFree = std::min(heap.freeBytes, kUnattributed - kHeapUnclaimed);
        const std::uint64_t kOutsideHeap = kUnattributed - kHeapUnclaimed - kAllocatorFree;
        emitter.log(Severity::Info,
                    kMemorySummary,
                    "memory the process holds, and how much of it participants account for",
                    {diagnostics::field("residentBytes", resident),
                     diagnostics::field("fileBackedBytes", fileBacked),
                     diagnostics::field("attributedBytes", attributed),
                     diagnostics::field("unattributedBytes", kUnattributed),
                     diagnostics::field("heapInUseBytes", heap.inUseBytes),
                     diagnostics::field("heapUnclaimedBytes", kHeapUnclaimed),
                     diagnostics::field("allocatorFreeBytes", kAllocatorFree),
                     diagnostics::field("outsideHeapBytes", kOutsideHeap)});
    }

    /// The worst of the participants' reports and the Host's own watch on its
    /// executors.
    void watchHealth() noexcept {
        composition::HealthReport report = composition->health();
        const execution::MonotonicInstant kChecked = clock.now();
        const std::pair<StallWatch*, execution::Executor*> kWatched[] = {{&cpuWatch, &*cpu}, {&ioWatch, &*io}};
        for (const auto& [watch, executor] : kWatched) {
            const composition::HealthReport kStall{
                .health = watch->check(executor->progress(), kChecked, settings.stall),
                .reason = "executor_stalled",
                .participant = executor->kind() == execution::ExecutorKind::Cpu ? "host.cpu" : "host.blocking_io"};
            if (composition::worse(kStall, report)) {
                report = kStall;
            }
        }
        bool changed = false;
        if (report.health != health.health || report.reason != health.reason) {
            health = report;
            lifecycle.judge(health.health);
            status.health = health.health;
            status.reason = health.reason;
            changed = true;
            noteFailure();
            emitter.log(health.health == composition::Health::Healthy ? Severity::Info : Severity::Warning,
                        kHealth,
                        "host health",
                        {diagnostics::field("health", composition::describe(health.health)),
                         diagnostics::field("reason", health.reason),
                         diagnostics::field("participant", health.participant)});
        }
        if (const std::size_t kConnections = composition->connections(); kConnections != status.connections) {
            status.connections = kConnections;
            changed = true;
        }
        if (changed) {
            publish();
        }
    }

    /// The run's first unhealthy report is why it ends, however late it came.
    /// An overload while the Host drains says nothing more: the drain is what
    /// it asks for.
    void noteFailure() noexcept {
        if (health.health != composition::Health::Unhealthy || exit != HostExit::Stopped) {
            return;
        }
        if (health.reason != composition::kOverloaded) {
            exit = HostExit::RuntimeFailure;
        } else if (lifecycle.state() == composition::HostState::Active) {
            exit = HostExit::ControlledOverload;
        }
    }

    /// Drains if still active, for `reason`, then stops the composition,
    /// the executors, and the log, in that order: the iteration bound
    /// reached, or the Host's owner stopping it (a window closed), which a
    /// record once called the bound too.
    HostExit finish(std::string_view reason) noexcept {
        const execution::OnTimeline kOn{recorded(), kHostThread};
        const execution::MonotonicInstant kLastIteration = clock.now();
        if (constructing.has_value()) {
            // Stopped while it loads: what is being read ends early, and what
            // was constructed goes with the rest.
            abandon();
            drainStart = clock.now();
            settle();
        } else {
            // The last picture may have failed since the last iteration ended.
            // A run that failed before keeps what it said.
            settle();
            if (exit == HostExit::Stopped) {
                watchHealth();
            }
        }
        if (lifecycle.state() == composition::HostState::Active) {
            drainFrom(reason);
        }
        const std::size_t kConnections = composition->connections();
        logMemory();
        phaseTimes.log(emitter, iterationsWithoutPicture, picturesBeside);
        enter(composition::HostState::Stopping, kConnections == 0 ? "drained" : "drain_ended");
        emitter.log(Severity::Info,
                    kStopping,
                    "host stopping",
                    {diagnostics::field("iterations", iteration),
                     diagnostics::field("drainMs", (clock.now() - drainStart).nanoseconds / 1'000'000),
                     diagnostics::field("connections", kConnections)});
        composition->stop();
        if (const std::optional<composition::Undone>& kUndone = composition->undone(); kUndone.has_value()) {
            emitter.log(Severity::Warning,
                        kWorkUndone,
                        "a participant has not done all it was asked for",
                        {diagnostics::field("reason", kUndone->reason),
                         diagnostics::field("participant", kUndone->participant)});
            if (exit == HostExit::Stopped) {
                exit = HostExit::RuntimeFailure;
            }
        }
        // A run that was otherwise clean says it outlived its budget; a
        // failure already said says more.
        if (composition->overran() && exit == HostExit::Stopped) {
            exit = HostExit::ShutdownTimeout;
        }
        shutDown();
        writeWhole(kLastIteration);
        enter(composition::HostState::Stopped, "stopped");
        emitter.log(Severity::Info,
                    kStopped,
                    "host stopped",
                    {diagnostics::field("health", composition::describe(health.health)),
                     diagnostics::field("exit", describe(exit)),
                     diagnostics::field("exitCode", static_cast<std::uint64_t>(exitCode(exit))),
                     diagnostics::field("shutdownMs", (clock.now() - drainStart).nanoseconds / 1'000'000),
                     // The most the run held at once, and how long it
                     // ran and the processor time it took.
                     diagnostics::field("peakResidentBytes", base::peakResidentBytes().value_or(0)),
                     diagnostics::field("runMs", (clock.now() - born).nanoseconds / 1'000'000),
                     diagnostics::field("cpuMs", base::cpuNanoseconds().value_or(0) / 1'000'000)});
        router.stop();
        drainLog();
        return exit;
    }

    const HostRequest request;
    composition::StopRequest stopRequest{request.stopRequested};
    std::vector<composition::LentCapability> lentAll;
    const composition::Configuration& configuration;
    const diagnostics::WriteBytes write;
    const execution::SteadyClock clock;
    /// A stepped Host's time, from when it was made, and the steps taken.
    execution::ManualClock steps{clock.now()};
    std::uint64_t stepped = 0;
    const std::string process;
    diagnostics::NdjsonSink sink;
    Settings settings;
    const std::optional<std::string_view> badKey;
    std::array<diagnostics::Sink*, 1> sinks;
    diagnostics::Router router;
    const diagnostics::Emitter emitter;
    composition::HostLifecycle lifecycle;
    HostStatus status;
    /// What each thread does, while the configuration asks for it. Before all
    /// that records on it.
    std::optional<execution::Timeline> timeline;
    execution::SpanName iterates;
#if RAWFRAME_FILE_SYSTEM
    /// What led to a frame or a tick that took too long, not yet written.
    struct TooLong {
        std::vector<execution::Timeline::ThreadSpans> threads;
        std::string path;
        std::uint64_t tookMs = 0;
        std::uint64_t which = 0;
    };
    /// Those a worker is to write, under `tooLongMutex`, and those the stop took
    /// back. `tooLongWriting` is held while one is written.
    base::Mutex tooLongMutex;
    base::Mutex tooLongWriting;
    std::vector<TooLong> tooLong;
    std::vector<TooLong> unwritten;
    /// How many there were, and when the last was asked for.
    std::uint32_t timelinesTooLong = 0;
    std::optional<execution::MonotonicInstant> tooLongAt;
#endif
    std::optional<execution::Executor> cpu;
    std::optional<execution::Executor> io;
    std::optional<execution::CancellationScope> root;
    std::optional<composition::Plan> plan;
    std::optional<composition::Composition> composition;

    execution::MonotonicDuration period{};
    execution::MonotonicInstant next{};
    std::uint64_t iteration = 0;
    HostExit exit = HostExit::Stopped;
    /// Why the start was refused, when it was.
    HostExit startExit = HostExit::StartupFailure;
    composition::HealthReport health;
    StallWatch cpuWatch;
    StallWatch ioWatch;
    execution::MonotonicInstant drainStart;
    struct Attributed {
        std::string_view participant;
        std::uint64_t steady = 0;
        std::uint64_t peak = 0;
    };
    std::vector<Attributed> attribution;
    PhaseTimes phaseTimes;
    /// The thread that constructs what does not start ahead, only until that is
    /// done, and how it ended: its thread's until then.
    std::optional<execution::Companion> constructing;
    result::Status constructed;
    std::uint64_t loadingIteration = 0;
    /// Whether the start was refused, all of it taken down already.
    bool refused = false;
    /// The thread that presents beside; none where all runs in one row.
    std::optional<execution::Companion> drawer;
    /// The frame `drawer` presents, and when it was done: its thread's from
    /// `begin` until it is finished, and the Host's otherwise.
    composition::HostFrame drawnFrame;
    execution::MonotonicInstant drawnAt;
    /// Whether it was asked to present and not yet met.
    bool drawing = false;
    /// Iterations that took over no picture, as the one before took too long.
    std::uint64_t iterationsWithoutPicture = 0;
    /// The pictures made beside the World.
    std::uint64_t picturesBeside = 0;
    std::vector<composition::Composition::MemoryReport> reports;
    /// Resident bytes at the last sample while running, and of them those
    /// backed by files.
    std::uint64_t resident = 0;
    std::uint64_t fileBacked = 0;
    base::HeapUsage heap;
    /// When the Host was made, as near the process's start as it sees.
    execution::MonotonicInstant born;
};

std::string_view describe(HostExit exit) noexcept {
    switch (exit) {
    case HostExit::Stopped:
        return "clean_stop";
    case HostExit::InvalidInvocation:
        return "invalid_invocation";
    case HostExit::InvalidLaunchDescriptor:
        return "invalid_launch_descriptor";
    case HostExit::IncompatibleArtifact:
        return "incompatible_artifact";
    case HostExit::ResourceUnavailable:
        return "required_resource_unavailable";
    case HostExit::UnsupportedConfiguration:
        return "unsupported_configuration";
    case HostExit::StartupFailure:
        return "startup_failure";
    case HostExit::RuntimeFailure:
        return "runtime_failure";
    case HostExit::ShutdownTimeout:
        return "shutdown_timeout";
    case HostExit::ControlledOverload:
        return "controlled_overload";
    }
    return "startup_failure";
}

int exitCode(HostExit exit) noexcept {
    switch (exit) {
    case HostExit::Stopped:
        return 0;
    case HostExit::InvalidInvocation:
        return 64;
    case HostExit::InvalidLaunchDescriptor:
    case HostExit::IncompatibleArtifact:
        return 65;
    case HostExit::ResourceUnavailable:
        return 69;
    case HostExit::UnsupportedConfiguration:
        return 78;
    case HostExit::StartupFailure:
    case HostExit::RuntimeFailure:
        return 70;
    case HostExit::ShutdownTimeout:
    case HostExit::ControlledOverload:
        return 75;
    }
    return 70;
}

HostExit startupExit(result::ErrorClass errorClass) noexcept {
    switch (errorClass) {
    case result::ErrorClass::InvalidArgument:
    case result::ErrorClass::OutOfRange:
        return HostExit::InvalidLaunchDescriptor;
    case result::ErrorClass::DataLoss:
    case result::ErrorClass::Unauthenticated:
    case result::ErrorClass::PermissionDenied:
        return HostExit::IncompatibleArtifact;
    case result::ErrorClass::NotFound:
    case result::ErrorClass::AlreadyExists:
    case result::ErrorClass::ResourceExhausted:
    case result::ErrorClass::Unavailable:
        return HostExit::ResourceUnavailable;
    case result::ErrorClass::FailedPrecondition:
    case result::ErrorClass::Unsupported:
        return HostExit::UnsupportedConfiguration;
    case result::ErrorClass::Conflict:
    case result::ErrorClass::Internal:
        return HostExit::StartupFailure;
    }
    return HostExit::StartupFailure;
}

Host::Host(const HostRequest& request) : state_(std::make_unique<State>(request)) {
    if (!state_->start()) {
        ended_ = state_->startExit;
    }
}

Host::~Host() {
    static_cast<void>(stop());
}

bool Host::iterate() noexcept {
    if (ended_.has_value()) {
        return false;
    }
    if (!state_->iterate()) {
        ended_ = state_->refused ? state_->startExit : state_->finish("iteration_bound");
        return false;
    }
    return true;
}

execution::MonotonicInstant Host::due() const noexcept {
    return state_->next;
}

HostExit Host::stop() noexcept {
    if (!ended_.has_value()) {
        ended_ = state_->finish("stopped");
    }
    return *ended_;
}

#if RAWFRAME_THREADS
HostExit runHost(const HostRequest& request) noexcept {
    Host host{request};
    const execution::SteadyClock clock;
    // The host thread is not a CPU worker, so pacing by sleeping here blocks
    // no pool.
    execution::Sleeper sleeper;
    while (host.iterate()) {
        const execution::MonotonicInstant kNow = clock.now();
        if (kNow < host.due()) {
            sleeper.sleep(host.due() - kNow);
        }
    }
    return host.stop();
}
#endif

} // namespace rawframe::host
