// The Host end to end: configuration, composition, the Host schedule, the log,
// the lifecycle, draining, health, the status snapshot, and orderly stop,
// driven by a participant that counts its phases, plays at serving
// connections, and can hold the CPU worker.

#include "rawframe/base/files.h"
#include "rawframe/composition/composition.h"
#include "rawframe/host/host.h"
#include "rawframe/host/main.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

#if defined(__linux__) || defined(__APPLE__)
#include <csignal>
#include <pthread.h>
#include <unistd.h>
#endif

using namespace rawframe;
using composition::HostPhase;

namespace {

struct Counts {
    std::atomic<int> runWorlds{0};
    std::atomic<int> maintenance{0};
    std::atomic<int> started{0};
    std::atomic<int> stopped{0};
    /// Iterations run with admission open, and closed.
    std::atomic<int> admitting{0};
    std::atomic<int> closed{0};
    /// Connections served; one closes each iteration once admission has
    /// closed, from the iteration on that they are held to.
    std::size_t connections = 0;
    int holdConnectionsTo = 0;
    /// The iteration a stop is asked for, and the one the participant turns
    /// unhealthy at.
    int stopAt = -1;
    int unhealthyAt = -1;
    /// What the participant says at its stop that it has not done.
    std::string_view undone;
    std::string_view unhealthyReason = "test_failure";
    std::atomic<bool>* stop = nullptr;
    /// The iteration a task that holds the CPU worker is submitted at, and
    /// what lets it go.
    int holdWorkerAt = -1;
    std::atomic<bool> release{false};
    /// How long the participant's stop takes.
    int stopMilliseconds = 0;
    /// The iterations the platform suspends the program at and resumes it
    /// at, the flag it sets, and the frames that said it was suspended.
    int suspendAt = -1;
    int resumeAt = -1;
    std::atomic<bool>* suspended = nullptr;
    std::vector<int> suspendedFrames;
    /// When each iteration was, by its frame and by the clock given, and the
    /// iterations that ask for the time to stand.
    std::vector<std::pair<std::int64_t, std::int64_t>> times;
    std::pair<int, int> holds{0, 0};
    /// Every status the Host published.
    std::vector<host::HostStatus> statuses;
};

Counts counts;

class Counting final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        context_ = &context;
        ++counts.started;
        return {};
    }
    void stop() noexcept override {
        ++counts.stopped;
        if (!counts.undone.empty()) {
            context_->reportUndone(counts.undone);
        }
#if RAWFRAME_THREADS
        std::this_thread::sleep_for(std::chrono::milliseconds(counts.stopMilliseconds));
#endif
    }
    void runHostPhase(HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (phase == HostPhase::RunWorlds) {
            ++counts.runWorlds;
            counts.times.emplace_back(frame.now.nanoseconds, context_->clock().now().nanoseconds);
            context_->holdTime(counts.runWorlds >= counts.holds.first && counts.runWorlds < counts.holds.second);
            if (frame.suspended) {
                counts.suspendedFrames.push_back(counts.runWorlds);
            }
            if (counts.suspended != nullptr &&
                (counts.runWorlds == counts.suspendAt || counts.runWorlds == counts.resumeAt)) {
                counts.suspended->store(counts.runWorlds == counts.suspendAt, std::memory_order_release);
            }
            serve();
        } else if (phase == HostPhase::Maintenance) {
            ++counts.maintenance;
        }
    }

private:
    void serve() {
        if (context_->admitting()) {
            ++counts.admitting;
        } else {
            ++counts.closed;
            if (counts.connections > 0 && counts.runWorlds >= counts.holdConnectionsTo) {
                --counts.connections;
            }
        }
        context_->reportConnections(counts.connections);
        context_->reportMemory(4096);
        if (counts.stop != nullptr && counts.runWorlds == counts.stopAt) {
            counts.stop->store(true, std::memory_order_release);
        }
#if RAWFRAME_THREADS
        if (counts.runWorlds == counts.holdWorkerAt && context_->cpuExecutor() != nullptr) {
            static_cast<void>(
                context_->cpuExecutor()->submit(context_->owner(), execution::Priority::Normal, []() noexcept {
                    while (!counts.release.load()) {
                        std::this_thread::yield();
                    }
                }));
        }
#endif
        if (counts.unhealthyAt >= 0 && counts.runWorlds >= counts.unhealthyAt) {
            context_->reportHealth(composition::Health::Unhealthy, counts.unhealthyReason);
        }
    }

    composition::ParticipantContext* context_ = nullptr;
};

result::Result<composition::ParticipantOwner> makeCounting(composition::ParticipantContext&) noexcept {
    return composition::ParticipantOwner{new Counting};
}

constexpr std::string_view kMissing[] = {"nobody.provides.this"};
bool requireMissing = false;

void registerCounting(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.counting",
        .factory = &makeCounting,
        .scope = composition::LifetimeScope::Runtime,
        .requiredCapabilities =
            requireMissing ? std::span<const std::string_view>{kMissing} : std::span<const std::string_view>{},
        .executor = {.cpu = true, .blockingIo = false, .quota = {.maximumPendingTasks = 4}},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases =
            composition::hostPhaseBit(HostPhase::RunWorlds) | composition::hostPhaseBit(HostPhase::Maintenance),
    });
}

#if RAWFRAME_THREADS
/// What `Drawing` was told to do and saw.
struct Drawn {
    /// Whether there is one, and whether it asks to stay on the Host's thread.
    bool draws = false;
    bool inRow = false;
    /// The iterations of the run, as its settings say.
    int iterations = 40;
    /// The picture that takes three iterations, and the one that fails.
    int longAt = -1;
    /// The one that is said to have taken 80 ms.
    int judgedAt = 7;
    int failsAt = -1;
    std::atomic<bool> drawing{false};
    /// Pictures, those that the World went on beside, and extracts that found
    /// one still being made.
    std::atomic<int> pictures{0};
    std::atomic<int> beside{0};
    std::atomic<int> torn{0};
    /// Whether it starts ahead and shows something until the rest is made, which
    /// takes as long as so many of its pictures, or until that is cancelled; and
    /// the flag it asks for a stop by with the first of them.
    int loads = 0;
    std::atomic<int> loading{0};
    std::atomic<bool>* stop = nullptr;
};

Drawn drawn;

/// Takes as long to construct as `drawn` says.
result::Result<composition::ParticipantOwner> makeSlow(composition::ParticipantContext& context) noexcept {
    for (int waited = 0; waited < 10000 && drawn.loading < drawn.loads && !context.token().cancelled(); ++waited) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return composition::ParticipantOwner{new composition::Participant};
}

/// Presents, and for each picture waits for the World to go on, which it only
/// does where the picture is made beside it.
class Drawing final : public composition::Participant {
public:
    result::Status start(composition::ParticipantContext& context) noexcept override {
        context_ = &context;
        context.keepInRow(drawn.inRow);
        if (execution::Timeline* const kTimeline = context.timeline()) {
            // A name as a mod might give it.
            const execution::SpanScope kSpan{kTimeline, kTimeline->name("\"},\\\n\xC3\xA9")};
        }
        return {};
    }
    bool showsLoading() const noexcept override {
        return drawn.loads > 0;
    }
    void runHostPhase(HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (frame.loading) {
            drawn.loading += phase == HostPhase::Present ? 1 : 0;
            if (drawn.stop != nullptr) {
                drawn.stop->store(true, std::memory_order_release);
            }
            return;
        }
        if (phase == HostPhase::PresentationExtract) {
            drawn.torn += drawn.drawing ? 1 : 0;
            return;
        }
        drawn.drawing = true;
        const int kPicture = ++drawn.pictures;
        // Counted from the picture's own iteration, which has run its World: this
        // thread may wake late, and the World have gone on by then.
        const int kUntil = static_cast<int>(frame.iteration) + 1 + (kPicture == drawn.longAt ? 3 : 1);
        // Nothing goes on beside the last, nor beside one after a failure.
        const bool kWaits = !drawn.inRow && (drawn.failsAt < 0 || kPicture <= drawn.failsAt);
        for (int waited = 0; kWaits && waited < 5000 && counts.runWorlds < std::min(kUntil, drawn.iterations);
             ++waited) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        drawn.beside += counts.runWorlds >= kUntil ? 1 : 0;
        if (execution::Timeline* const kTimeline = context_->timeline();
            kTimeline != nullptr && kPicture == drawn.judgedAt) {
            kTimeline->judge(execution::MonotonicDuration::fromMilliseconds(80));
        }
        if (kPicture == drawn.failsAt) {
            context_->reportHealth(composition::Health::Unhealthy, "drawing_failed");
        }
        drawn.drawing = false;
    }

private:
    composition::ParticipantContext* context_ = nullptr;
};
#endif

void registerDrawing(composition::ParticipantRegistrar& registrar) noexcept {
#if RAWFRAME_THREADS
    if (drawn.draws) {
        registrar.submit(composition::ParticipantDeclaration{
            .identity = "test.drawing",
            .factory = [](composition::ParticipantContext&) noexcept -> result::Result<composition::ParticipantOwner> {
                return composition::ParticipantOwner{new Drawing};
            },
            .scope = composition::LifetimeScope::Runtime,
            .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
            .hostPhases = static_cast<std::uint16_t>(composition::hostPhaseBit(HostPhase::PresentationExtract) |
                                                     composition::hostPhaseBit(HostPhase::Present)),
            .ahead = drawn.loads > 0,
        });
        registrar.submit(composition::ParticipantDeclaration{
            .identity = "test.slow",
            .factory = &makeSlow,
            .scope = composition::LifetimeScope::Runtime,
            .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        });
    }
#else
    static_cast<void>(registrar);
#endif
}

const std::array<composition::RegistrarEntry, 2> kRegistrars = {
    composition::RegistrarEntry{
        "host_test", &registerCounting, composition::scopeBit(composition::LifetimeScope::Runtime)},
    composition::RegistrarEntry{
        "host_drawing_test", &registerDrawing, composition::scopeBit(composition::LifetimeScope::Runtime)}};

bool collect(void* context, std::span<const char> bytes) noexcept {
    static_cast<std::string*>(context)->append(bytes.data(), bytes.size());
    return true;
}

void reset() {
    counts.runWorlds = 0;
    counts.maintenance = 0;
    counts.started = 0;
    counts.stopped = 0;
    counts.admitting = 0;
    counts.closed = 0;
    counts.connections = 0;
    counts.holdConnectionsTo = 0;
    counts.stopAt = -1;
    counts.unhealthyAt = -1;
    counts.undone = {};
    counts.unhealthyReason = "test_failure";
    counts.stop = nullptr;
    counts.holdWorkerAt = -1;
    counts.release = false;
    counts.stopMilliseconds = 0;
    counts.suspendAt = -1;
    counts.resumeAt = -1;
    counts.suspended = nullptr;
    counts.suspendedFrames.clear();
    counts.times.clear();
    counts.holds = {0, 0};
    counts.statuses.clear();
    requireMissing = false;
}

#if RAWFRAME_THREADS
/// Keeps each status, and lets the held worker go once the Host is unhealthy.
void observe(const host::HostStatus& status, void*) noexcept {
    counts.statuses.push_back(status);
    if (status.health == composition::Health::Unhealthy) {
        counts.release = true;
    }
}

host::HostExit run(std::string_view configurationText,
                   std::string& log,
                   const std::atomic<bool>* stop = nullptr,
                   const std::atomic<bool>* suspended = nullptr) {
    const auto kConfiguration = composition::Configuration::parse(configurationText);
    RAWFRAME_EXPECT(kConfiguration.has_value());
    return host::runHost(host::HostRequest{.role = composition::TargetRole::Test,
                                           .registrars = kRegistrars,
                                           .configuration = &*kConfiguration,
                                           .log = {.write = &collect, .context = &log},
                                           .stopRequested = stop,
                                           .suspended = suspended,
                                           .status = {.publish = &observe, .context = nullptr}});
}

#endif

bool mentions(const std::string& log, std::string_view text) {
    return log.find(text) != std::string::npos;
}

#if RAWFRAME_THREADS
/// Whether the log names these lifecycle states, in this order.
bool movesThrough(const std::string& log, std::initializer_list<std::string_view> states) {
    std::size_t at = 0;
    for (const std::string_view kState : states) {
        at = log.find("\"state\":\"" + std::string{kState} + "\"", at);
        if (at == std::string::npos) {
            return false;
        }
    }
    return true;
}

#endif

} // namespace

// A process run paces by sleeping, where there are threads.
#if RAWFRAME_THREADS
RAWFRAME_TEST(AHostRunsItsIterationsAndStopsInOrder) {
    reset();
    std::string log;
    const auto kExit = run("host.maximum_iterations = 5\nhost.iteration_rate = 1000\nhost.cpu_workers = 1", log);
    RAWFRAME_EXPECT(kExit == host::HostExit::Stopped);
    RAWFRAME_EXPECT(counts.runWorlds == 5 && counts.maintenance == 5);
    RAWFRAME_EXPECT(counts.started == 1 && counts.stopped == 1);
    RAWFRAME_EXPECT(log.starts_with("{\"schema\":1,\"kind\":\"stream\""));
    const std::size_t kStarted = log.find("\"code\":\"started\"");
    const std::size_t kStopped = log.find("\"code\":\"stopped\"");
    RAWFRAME_EXPECT(kStarted != std::string::npos && kStopped != std::string::npos && kStarted < kStopped);
    RAWFRAME_EXPECT(mentions(log, "\"iterations\":5"));
    // The bound ends the run where it falls: every state, in order.
    RAWFRAME_EXPECT(movesThrough(log, {"starting", "preparing", "ready", "active", "draining", "stopping", "stopped"}));
    RAWFRAME_EXPECT(mentions(log, "\"reason\":\"iteration_bound\"") && counts.admitting == 5 && counts.closed == 0);
}

RAWFRAME_TEST(ASteppedHostGoesOnByOneStepUnlessItsTimeIsHeld) {
    // Three iterations ask for the time to stand, so each after them is at the
    // time they were at. The bound is of the steps.
    reset();
    counts.holds = {4, 7};
    std::string log;
    RAWFRAME_EXPECT(run("host.maximum_iterations = 8\nhost.step_rate = 60\nhost.cpu_workers = 1", log) ==
                    host::HostExit::Stopped);
    std::vector<std::int64_t> went;
    for (const auto& [kFrame, kClock] : counts.times) {
        RAWFRAME_EXPECT(kFrame == kClock);
        went.push_back(kFrame - counts.times.front().first);
    }
    constexpr std::int64_t kStep = 16'666'667;
    RAWFRAME_EXPECT((went == std::vector<std::int64_t>{0,
                                                       kStep,
                                                       2 * kStep,
                                                       3 * kStep,
                                                       3 * kStep,
                                                       3 * kStep,
                                                       3 * kStep,
                                                       4 * kStep,
                                                       5 * kStep,
                                                       6 * kStep,
                                                       7 * kStep}));
    // A World of 60 ticks a second runs one a step, from whichever it began at.
    const auto kTicksIn = [](std::int64_t nanoseconds) {
        return nanoseconds * 60 / 1'000'000'000;
    };
    went.erase(std::ranges::unique(went).begin(), went.end());
    for (std::size_t from = 0; from < went.size(); ++from) {
        for (std::size_t at = from; at < went.size(); ++at) {
            RAWFRAME_EXPECT(kTicksIn(went[at] - went[from]) == static_cast<std::int64_t>(at - from));
        }
    }
    // The last step is waited for too.
    reset();
    counts.holds = {4, 7};
    RAWFRAME_EXPECT(run("host.maximum_iterations = 4\nhost.step_rate = 60\nhost.cpu_workers = 1", log) ==
                    host::HostExit::Stopped);
    RAWFRAME_EXPECT(counts.runWorlds == 7);
}

RAWFRAME_TEST(FramesSayWhileThePlatformSuspendsTheProgram) {
    // A program its platform suspends runs on, its frames saying so from
    // the iteration after `suspending` until the one after `resumed`:
    // what reaches a person stops for that long.
    reset();
    std::string log;
    std::atomic<bool> suspended{false};
    counts.suspended = &suspended;
    counts.suspendAt = 3;
    counts.resumeAt = 6;
    const auto kExit =
        run("host.maximum_iterations = 9\nhost.iteration_rate = 1000\nhost.cpu_workers = 1", log, nullptr, &suspended);
    RAWFRAME_EXPECT(kExit == host::HostExit::Stopped && counts.runWorlds == 9);
    RAWFRAME_EXPECT((counts.suspendedFrames == std::vector<int>{4, 5, 6}));
    // A Host no program suspends says so of no frame.
    reset();
    log.clear();
    RAWFRAME_EXPECT(run("host.maximum_iterations = 3\nhost.iteration_rate = 1000\nhost.cpu_workers = 1", log) ==
                    host::HostExit::Stopped);
    RAWFRAME_EXPECT(counts.suspendedFrames.empty());
}

RAWFRAME_TEST(APictureIsMadeBesideTheNextIteration) {
    constexpr std::string_view kSettings =
        "host.drawing_beside = true\nhost.iteration_rate = 1000\nhost.cpu_workers = 1\nhost.maximum_iterations = ";
    reset();
    drawn.draws = true;
    drawn.longAt = 5;
    drawn.failsAt = 20;
    // The picture that fails ends this run, long before its bound.
    drawn.iterations = 1000;
    std::string log;
    const auto kExit = run(std::string{kSettings} + "1000", log);
    // The World goes on beside each, and beside a long one more than once; none
    // is taken over while one is made; and what fails in one ends the run.
    RAWFRAME_EXPECT(drawn.pictures >= 20 && drawn.beside >= drawn.pictures - 1 && drawn.torn == 0);
    RAWFRAME_EXPECT(kExit == host::HostExit::RuntimeFailure && mentions(log, "\"reason\":\"drawing_failed\""));
    RAWFRAME_EXPECT(mentions(log, "\"withoutPicture\":") && !mentions(log, "\"withoutPicture\":0"));
    // Asked to, it stays on the Host's thread.
    reset();
    drawn.pictures = 0;
    drawn.beside = 0;
    drawn.longAt = -1;
    drawn.failsAt = -1;
    drawn.inRow = true;
    drawn.iterations = 40;
    RAWFRAME_EXPECT(run(std::string{kSettings} + "40", log) == host::HostExit::Stopped);
    RAWFRAME_EXPECT(drawn.pictures == 40 && drawn.beside == 0);
    drawn.inRow = false;
    drawn.draws = false;
}

#if RAWFRAME_FILE_SYSTEM
RAWFRAME_TEST(ATimelineSaysWhatEachThreadDidAndWaitedFor) {
    const std::filesystem::path kScratch = test::scratchDirectory("host_timeline");
    std::filesystem::remove_all(kScratch);
    std::filesystem::create_directories(kScratch);
    const std::filesystem::path kFile = kScratch / "timeline.json";
    reset();
    drawn.draws = true;
    drawn.pictures = 0;
    drawn.longAt = 5;
    drawn.failsAt = -1;
    std::string log;
    const std::string kSettings = "host.drawing_beside = true\nhost.maximum_iterations = 40\n"
                                  "host.iteration_rate = 1000\nhost.cpu_workers = 1\ntimeline.file = " +
                                  kFile.generic_string();
    RAWFRAME_EXPECT(run(kSettings, log) == host::HostExit::Stopped);
    drawn.draws = false;
    drawn.longAt = -1;
    RAWFRAME_EXPECT(mentions(log, "\"timeline_written\""));
    const std::string kText = base::readWholeFile(kFile, std::size_t{1} << 30U).value_or("");
    RAWFRAME_EXPECT(kText.starts_with("[\n{") && kText.ends_with("}\n]\n"));
    for (const std::string_view kEach : {R"("name":"thread_name","pid":1,"tid":1,"args":{"name":"host"}})",
                                         R"("args":{"name":"drawing"}})",
                                         R"("name":"iteration","cat":"work")",
                                         R"("name":"test.drawing present","cat":"work")",
                                         R"("name":"wait for drawing","cat":"wait")",
                                         R"("name":"\"},\\\u000a\u00c3\u00a9","cat":"work")",
                                         R"("ph":"s","name":"ends")",
                                         R"("ph":"f","bp":"e","name":"ends")"}) {
        RAWFRAME_EXPECT(mentions(kText, kEach));
    }
    // Nothing was too long, as nobody said how long that is.
    RAWFRAME_EXPECT(!std::filesystem::exists(kScratch / "timeline-long-1.json"));
    // Told, what led to it goes to a file of its own.
    reset();
    drawn.draws = true;
    drawn.pictures = 0;
    log.clear();
    RAWFRAME_EXPECT(run(kSettings + "\ntimeline.longer_than_ms = 50", log) == host::HostExit::Stopped);
    drawn.draws = false;
    RAWFRAME_EXPECT(mentions(log, "\"tooLongMs\":80"));
    RAWFRAME_EXPECT(mentions(base::readWholeFile(kScratch / "timeline-long-1.json", std::size_t{1} << 30U).value_or(""),
                             R"("name":"test.drawing present","cat":"work")"));
    RAWFRAME_EXPECT(!std::filesystem::exists(kScratch / "timeline-long-2.json"));
    // One just before the end is written too, by a worker or by the stop, and
    // `timeline.file` with it.
    reset();
    std::filesystem::remove(kScratch / "timeline-long-1.json");
    std::filesystem::remove(kFile);
    drawn.draws = true;
    drawn.pictures = 0;
    drawn.judgedAt = 39;
    log.clear();
    RAWFRAME_EXPECT(run(kSettings + "\ntimeline.longer_than_ms = 50", log) == host::HostExit::Stopped);
    drawn.draws = false;
    drawn.judgedAt = 7;
    RAWFRAME_EXPECT(mentions(log, "\"long\":1") && mentions(log, "\"long\":0"));
    RAWFRAME_EXPECT(std::filesystem::exists(kScratch / "timeline-long-1.json") && std::filesystem::exists(kFile));
    // A stop that takes longer than what is kept leaves the frames before it in.
    reset();
    counts.stopMilliseconds = 1200;
    log.clear();
    RAWFRAME_EXPECT(run("host.maximum_iterations = 3\nhost.cpu_workers = 1\ntimeline.seconds = 1\ntimeline.file = " +
                            kFile.generic_string(),
                        log) == host::HostExit::Stopped);
    RAWFRAME_EXPECT(
        mentions(base::readWholeFile(kFile, std::size_t{1} << 30U).value_or(""), R"("name":"iteration","cat":"work")"));
    // Nowhere to write it is said, and ends no run otherwise clean.
    reset();
    log.clear();
    RAWFRAME_EXPECT(run("host.maximum_iterations = 3\nhost.cpu_workers = 1\ntimeline.file = " +
                            (kScratch / "none" / "timeline.json").generic_string(),
                        log) == host::HostExit::Stopped);
    RAWFRAME_EXPECT(mentions(log, "\"timeline_not_written\""));
    std::filesystem::remove_all(kScratch);
}
#endif

RAWFRAME_TEST(WhatStartsAheadShowsWhileTheRestIsConstructed) {
    constexpr std::string_view kSettings = "host.maximum_iterations = 5\nhost.iteration_rate = 1000\n"
                                           "host.cpu_workers = 1";
    reset();
    drawn.draws = true;
    drawn.inRow = true;
    drawn.loads = 3;
    std::string log;
    // The World's iterations are counted from where it runs, and admission
    // opens there.
    RAWFRAME_EXPECT(run(kSettings, log) == host::HostExit::Stopped);
    RAWFRAME_EXPECT(drawn.loading >= 3 && counts.runWorlds == 5 && counts.admitting == 5 && counts.stopped == 1);
    RAWFRAME_EXPECT(movesThrough(log, {"starting", "preparing", "ready", "active", "stopped"}));
    // A stop meanwhile ends it: the World never ran.
    reset();
    log.clear();
    std::atomic<bool> stop{false};
    drawn.stop = &stop;
    drawn.loads = 1'000'000;
    RAWFRAME_EXPECT(run(kSettings, log, &stop) == host::HostExit::Stopped);
    RAWFRAME_EXPECT(counts.runWorlds == 0 && counts.started == 0);
    RAWFRAME_EXPECT(movesThrough(log, {"preparing", "stopping", "stopped"}) && !mentions(log, "\"state\":\"ready\""));
    drawn.stop = nullptr;
    drawn.loads = 0;
    drawn.inRow = false;
    drawn.draws = false;
}

RAWFRAME_TEST(TheHostAttributesMemoryAndTimeToItsParticipants) {
    // The memory attribution: sampled once a second, logged
    // at stop, what each participant said it holds and what is left over; and
    // how long it took in the phases it takes part in.
    reset();
    std::string log;
    const auto kExit = run("host.maximum_iterations = 1000\nhost.iteration_rate = 1000\nhost.cpu_workers = 1", log);
    RAWFRAME_EXPECT(kExit == host::HostExit::Stopped);
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"iteration_summary\"") && mentions(log, "\"iterations\":1000,\"p50\":"));
    RAWFRAME_EXPECT(mentions(log, "\"phase\":\"run_worlds\",\"participant\":\"test.counting\",\"p50\":"));
#if defined(__linux__) || defined(__APPLE__)
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"memory_attribution\""));
    RAWFRAME_EXPECT(mentions(log, "\"participant\":\"test.counting\",\"steadyBytes\":4096,\"peakBytes\":4096"));
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"memory_summary\"") && mentions(log, "\"attributedBytes\":4096"));
#endif
}

RAWFRAME_TEST(AStopRequestDrainsTheConnectionsBeforeStopping) {
    reset();
    std::string log;
    std::atomic<bool> stop{false};
    counts.connections = 3;
    counts.stop = &stop;
    counts.stopAt = 4;
    // The drain may wait a minute; the connections end it.
    const auto kExit =
        run("host.iteration_rate = 1000\nhost.drain_ms = 60000\nhost.maximum_iterations = 1000", log, &stop);
    RAWFRAME_EXPECT(kExit == host::HostExit::Stopped);
    // Admission closed with the drain; play went on until the last
    // connection closed, and not an iteration longer.
    RAWFRAME_EXPECT(counts.admitting == 4 && counts.closed == 3 && counts.connections == 0);
    RAWFRAME_EXPECT(movesThrough(log, {"active", "draining", "stopping", "stopped"}));
    RAWFRAME_EXPECT(mentions(log, "\"reason\":\"stop_requested\"") && mentions(log, "\"reason\":\"drained\""));
    RAWFRAME_EXPECT(mentions(log, "\"health\":\"healthy\""));

    // The snapshot followed: every state once, in order, and the
    // connections as they closed.
    std::vector<composition::HostState> states;
    std::vector<std::size_t> connections;
    for (const host::HostStatus& kStatus : counts.statuses) {
        if (states.empty() || states.back() != kStatus.state) {
            states.push_back(kStatus.state);
        }
        if (connections.empty() || connections.back() != kStatus.connections) {
            connections.push_back(kStatus.connections);
        }
    }
    using composition::HostState;
    RAWFRAME_EXPECT((states == std::vector<HostState>{HostState::Starting,
                                                      HostState::Preparing,
                                                      HostState::Ready,
                                                      HostState::Active,
                                                      HostState::Draining,
                                                      HostState::Stopping,
                                                      HostState::Stopped}));
    RAWFRAME_EXPECT((connections == std::vector<std::size_t>{0, 3, 2, 1, 0}));
    RAWFRAME_EXPECT(counts.statuses.back().iteration == 7);
}

RAWFRAME_TEST(AStalledExecutorIsDegradedThenUnhealthy) {
    reset();
    std::string log;
    counts.holdWorkerAt = 2;
    // The one worker is held, and the task behind it waits: nothing
    // finishes. The observer lets the worker go once the Host is unhealthy.
    // Degraded from half the stall limit: a second, so a Host's thread kept
    // off the processor by a loaded machine still looks in that half.
    const auto kExit =
        run("host.iteration_rate = 1000\nhost.cpu_workers = 1\nhost.stall_ms = 2000\nhost.maximum_iterations = 100000",
            log);
    RAWFRAME_EXPECT(kExit == host::HostExit::RuntimeFailure);
    std::vector<composition::Health> seen;
    for (const host::HostStatus& kStatus : counts.statuses) {
        if (seen.empty() || seen.back() != kStatus.health) {
            seen.push_back(kStatus.health);
        }
    }
    RAWFRAME_EXPECT((seen == std::vector<composition::Health>{composition::Health::Healthy,
                                                              composition::Health::Degraded,
                                                              composition::Health::Unhealthy}));
    RAWFRAME_EXPECT(counts.statuses.back().reason == "executor_stalled");
    RAWFRAME_EXPECT(mentions(log, "\"participant\":\"host.cpu\"") && mentions(log, "\"reason\":\"unhealthy\""));
}

RAWFRAME_TEST(ADrainEndsWhenItsTimeIsUp) {
    reset();
    std::string log;
    std::atomic<bool> stop{false};
    counts.connections = 2;
    counts.holdConnectionsTo = std::numeric_limits<int>::max();
    counts.stop = &stop;
    counts.stopAt = 1;
    const auto kExit = run("host.iteration_rate = 1000\nhost.drain_ms = 30", log, &stop);
    RAWFRAME_EXPECT(kExit == host::HostExit::Stopped);
    RAWFRAME_EXPECT(counts.closed > 0 && counts.connections == 2);
    RAWFRAME_EXPECT(mentions(log, "\"reason\":\"drain_ended\"") && mentions(log, "\"connections\":2"));
}

RAWFRAME_TEST(AnUnhealthyReportDrainsAndEndsTheRunUnhealthy) {
    reset();
    std::string log;
    counts.unhealthyAt = 3;
    const auto kExit = run("host.iteration_rate = 1000\nhost.maximum_iterations = 1000", log);
    RAWFRAME_EXPECT(kExit == host::HostExit::RuntimeFailure);
    // Reported in the third iteration, drained at the top of the fourth,
    // with nothing connected.
    RAWFRAME_EXPECT(counts.admitting == 3 && counts.closed == 0);
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"health\"") && mentions(log, "\"reason\":\"test_failure\"") &&
                    mentions(log, "\"participant\":\"test.counting\""));
    RAWFRAME_EXPECT(mentions(log, "\"reason\":\"unhealthy\"") &&
                    mentions(log, "\"exit\":\"runtime_failure\",\"exitCode\":70"));
}

RAWFRAME_TEST(AToolThatLeavesWorkUndoneFailsItsRun) {
    // Said as late as at its stop.
    reset();
    std::string log;
    counts.undone = "not_baked";
    RAWFRAME_EXPECT(run("host.iteration_rate = 1000\nhost.maximum_iterations = 5", log) ==
                    host::HostExit::RuntimeFailure);
    RAWFRAME_EXPECT(mentions(log, "\"reason\":\"not_baked\"") && mentions(log, "\"exitCode\":70"));
}

RAWFRAME_TEST(AnUnhealthyReportCountsHoweverLateItComes) {
    // In the run's last iteration.
    reset();
    std::string log;
    counts.unhealthyAt = 5;
    RAWFRAME_EXPECT(run("host.iteration_rate = 1000\nhost.maximum_iterations = 5", log) ==
                    host::HostExit::RuntimeFailure);
    // While the Host drains, whose stop was asked for in the second iteration;
    // but an overload is what a drain answers.
    std::atomic<bool> stop{false};
    const auto kDrained = [&log, &stop](std::string_view reason) {
        reset();
        stop = false;
        counts.connections = 2;
        // Past what each of these waits for, so that no time decides.
        counts.holdConnectionsTo = 10;
        counts.stop = &stop;
        counts.stopAt = 2;
        counts.unhealthyAt = 4;
        counts.unhealthyReason = reason;
        return run("host.iteration_rate = 1000\nhost.drain_ms = 60000", log, &stop);
    };
    RAWFRAME_EXPECT(kDrained("test_failure") == host::HostExit::RuntimeFailure);
    RAWFRAME_EXPECT(kDrained(composition::kOverloaded) == host::HostExit::Stopped);
#if RAWFRAME_THREADS
    // Nor does that overload hide what another participant fails with later.
    drawn.draws = true;
    drawn.inRow = true;
    drawn.pictures = 0;
    drawn.failsAt = 6;
    RAWFRAME_EXPECT(kDrained(composition::kOverloaded) == host::HostExit::RuntimeFailure);
    drawn.failsAt = -1;
    drawn.inRow = false;
    drawn.draws = false;
#endif
}

RAWFRAME_TEST(AStopRequestEndsAnUnboundedRun) {
    reset();
    std::string log;
    std::atomic<bool> stop{false};
    // The request comes once the loop is running, however long starting took
    // on a loaded machine.
    std::thread requester{[&stop] {
        while (counts.runWorlds.load() == 0 && counts.stopped.load() == 0) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        stop.store(true, std::memory_order_release);
    }};
    const auto kExit = run("host.iteration_rate = 500", log, &stop);
    requester.join();
    RAWFRAME_EXPECT(kExit == host::HostExit::Stopped);
    RAWFRAME_EXPECT(counts.runWorlds > 0 && counts.stopped == 1);
}

RAWFRAME_TEST(AnOverloadedReportEndsTheRunAsAControlledOverload) {
    // Drained and stopped in order as any unhealthy run, but a retry may
    // help, so its reason and code say so.
    reset();
    std::string log;
    counts.unhealthyAt = 3;
    counts.unhealthyReason = composition::kOverloaded;
    RAWFRAME_EXPECT(run("host.iteration_rate = 1000\nhost.maximum_iterations = 1000", log) ==
                    host::HostExit::ControlledOverload);
    RAWFRAME_EXPECT(mentions(log, "\"reason\":\"overloaded\"") &&
                    mentions(log, "\"exit\":\"controlled_overload\",\"exitCode\":75"));
}

RAWFRAME_TEST(AKeyNothingReadsRefusesTheStart) {
    // A setting of no participant here, most often a typing mistake, is
    // refused rather than ignored, and what started is rolled back.
    reset();
    std::string log;
    RAWFRAME_EXPECT(run("host.maximum_iterations = 2\nhost.iteration_rat = 1000", log) ==
                    host::HostExit::InvalidLaunchDescriptor);
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"unknown_setting\"") && mentions(log, "host.iteration_rat") &&
                    mentions(log, "\"exit\":\"invalid_launch_descriptor\",\"exitCode\":65"));
    RAWFRAME_EXPECT(counts.started == 1 && counts.stopped == 1 && counts.runWorlds == 0);
    RAWFRAME_EXPECT(!mentions(log, "\"state\":\"ready\""));
}

RAWFRAME_TEST(AStopPastItsBudgetEndsTheRunAsATimeout) {
    // A participant that takes 60 ms to stop, under a 20 ms shutdown budget:
    // the run ends in order, and says the stop outlived it.
    reset();
    std::string log;
    counts.stopMilliseconds = 60;
    RAWFRAME_EXPECT(run("host.maximum_iterations = 2\nhost.shutdown_budget_ms = 20", log) ==
                    host::HostExit::ShutdownTimeout);
    RAWFRAME_EXPECT(counts.stopped == 1 && mentions(log, "\"exit\":\"shutdown_timeout\",\"exitCode\":75"));
    // Within its budget, the same run is clean.
    reset();
    log.clear();
    counts.stopMilliseconds = 5;
    RAWFRAME_EXPECT(run("host.maximum_iterations = 2\nhost.shutdown_budget_ms = 500", log) == host::HostExit::Stopped);
}

RAWFRAME_TEST(StartupFailuresAreReportedAndNothingRuns) {
    reset();
    std::string log;
    RAWFRAME_EXPECT(run("host.iteration_rate = 0", log) == host::HostExit::InvalidLaunchDescriptor);
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"bad_configuration\"") && mentions(log, "host.iteration_rate"));
    // Why, once, with the process's exit code.
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"not_started\"") &&
                    mentions(log, "\"exit\":\"invalid_launch_descriptor\",\"exitCode\":65"));
    RAWFRAME_EXPECT(movesThrough(log, {"starting", "failed"}) && !mentions(log, "\"state\":\"preparing\""));

    log.clear();
    RAWFRAME_EXPECT(run("diagnostics.minimum_severity = loud", log) == host::HostExit::InvalidLaunchDescriptor);

    // A supervisor's grace too short for the drain, the shutdown budget, and
    // the executors' budgets (2 + 5 + 6 seconds) and a tenth of it. A normal
    // stop, the drain and the shutdown budget, is within the 8 s.
    log.clear();
    RAWFRAME_EXPECT(run("host.supervisor_grace_ms = 14000\nhost.maximum_iterations = 1", log) ==
                    host::HostExit::InvalidLaunchDescriptor);
    RAWFRAME_EXPECT(mentions(log, "host.supervisor_grace_ms"));
    log.clear();
    RAWFRAME_EXPECT(run("host.supervisor_grace_ms = 15000\nhost.maximum_iterations = 1", log) ==
                    host::HostExit::Stopped);
    RAWFRAME_EXPECT(mentions(log, "\"shutdownBoundMs\":13000,\"normalShutdownBoundMs\":7000") &&
                    mentions(log, "\"shutdownMs\":"));

    log.clear();
    reset();
    requireMissing = true;
    RAWFRAME_EXPECT(run("host.maximum_iterations = 3", log) == host::HostExit::UnsupportedConfiguration);
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"plan_problem\"") && mentions(log, "missing_provider"));
    RAWFRAME_EXPECT(mentions(log, "\"exit\":\"unsupported_configuration\",\"exitCode\":78"));
    RAWFRAME_EXPECT(counts.started == 0 && counts.runWorlds == 0);
    RAWFRAME_EXPECT(movesThrough(log, {"starting", "preparing", "failed"}) && !mentions(log, "\"state\":\"ready\""));
}

#endif

RAWFRAME_TEST(AHostIsDrivenAnIterationAtATime) {
    // As a browser's event loop drives it: one iteration a call, no
    // sleeping, and a stop wherever the caller ends it.
    reset();
    std::string log;
    const auto kConfiguration = composition::Configuration::parse("host.iteration_rate = 60");
    {
        host::Host driven{host::HostRequest{.role = composition::TargetRole::Test,
                                            .registrars = kRegistrars,
                                            .configuration = &*kConfiguration,
                                            .log = {.write = &collect, .context = &log}}};
        const execution::MonotonicInstant kFirst = driven.due();
        const auto kBegan = std::chrono::steady_clock::now();
        RAWFRAME_EXPECT(driven.iterate() && driven.iterate() && driven.iterate());
        const auto kTook = std::chrono::steady_clock::now() - kBegan;
        // Each iteration is due a period after the last, called early or not;
        // on a loaded machine one that ran far behind paces from then on, so
        // the sum is exact only when the three took less than a period.
        constexpr std::int64_t kPeriod = 1'000'000'000 / 60;
        const std::int64_t kAhead = (driven.due() - kFirst).nanoseconds;
        RAWFRAME_EXPECT(kTook < std::chrono::nanoseconds{kPeriod} ? kAhead == 3 * kPeriod : kAhead >= 3 * kPeriod);
        RAWFRAME_EXPECT(counts.runWorlds == 3 && counts.stopped == 0);
        RAWFRAME_EXPECT(driven.stop() == host::HostExit::Stopped && driven.stop() == host::HostExit::Stopped);
        RAWFRAME_EXPECT(!driven.iterate() && counts.runWorlds == 3 && counts.stopped == 1);
    }
    // Its caller ended it, not a bound, and the drain says so.
    RAWFRAME_EXPECT(mentions(log, "\"iterations\":3") && counts.stopped == 1);
    RAWFRAME_EXPECT(mentions(log, "\"state\":\"draining\",\"from\":\"active\",\"reason\":\"stopped\"") &&
                    !mentions(log, "iteration_bound"));

    // A refused start has ended before the first iteration.
    log.clear();
    const auto kBad = composition::Configuration::parse("host.iteration_rate = 0");
    host::Host refused{host::HostRequest{.role = composition::TargetRole::Test,
                                         .registrars = kRegistrars,
                                         .configuration = &*kBad,
                                         .log = {.write = &collect, .context = &log}}};
    RAWFRAME_EXPECT(!refused.iterate() && refused.stop() == host::HostExit::InvalidLaunchDescriptor);
    RAWFRAME_EXPECT(mentions(log, "\"code\":\"bad_configuration\""));
}

RAWFRAME_TEST(EachExitReasonHasItsPortableCategory) {
    // The table: a supervisor retries what may pass and fixes what
    // will not.
    RAWFRAME_EXPECT(
        host::exitCode(host::HostExit::Stopped) == 0 && host::exitCode(host::HostExit::InvalidInvocation) == 64 &&
        host::exitCode(host::HostExit::InvalidLaunchDescriptor) == 65 &&
        host::exitCode(host::HostExit::IncompatibleArtifact) == 65 &&
        host::exitCode(host::HostExit::ResourceUnavailable) == 69 &&
        host::exitCode(host::HostExit::StartupFailure) == 70 && host::exitCode(host::HostExit::RuntimeFailure) == 70 &&
        host::exitCode(host::HostExit::UnsupportedConfiguration) == 78);
    // A participant's refusal is sorted by its error's class.
    using result::ErrorClass;
    RAWFRAME_EXPECT(host::startupExit(ErrorClass::InvalidArgument) == host::HostExit::InvalidLaunchDescriptor &&
                    host::startupExit(ErrorClass::DataLoss) == host::HostExit::IncompatibleArtifact &&
                    host::startupExit(ErrorClass::Unauthenticated) == host::HostExit::IncompatibleArtifact &&
                    host::startupExit(ErrorClass::NotFound) == host::HostExit::ResourceUnavailable &&
                    host::startupExit(ErrorClass::Unavailable) == host::HostExit::ResourceUnavailable &&
                    host::startupExit(ErrorClass::FailedPrecondition) == host::HostExit::UnsupportedConfiguration &&
                    host::startupExit(ErrorClass::Internal) == host::HostExit::StartupFailure);
    RAWFRAME_EXPECT(host::describe(host::HostExit::ResourceUnavailable) == "required_resource_unavailable");
}

#if defined(__linux__) || defined(__APPLE__)

RAWFRAME_TEST(AStopSignalEndsNoCallUnderWay) {
    // A thread waits on a pipe, as a library does on its service, when the
    // stop comes: it goes on waiting and gets what is written after.
    host::installStopBridge();
    std::array<int, 2> ends{};
    RAWFRAME_EXPECT(::pipe(ends.data()) == 0);
    std::atomic<long> got{0};
    std::thread waits{[&] {
        std::byte one{};
        got = ::read(ends[0], &one, 1);
    }};
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
    RAWFRAME_EXPECT(::pthread_kill(waits.native_handle(), SIGTERM) == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
    const std::byte kOne{1};
    RAWFRAME_EXPECT(::write(ends[1], &kOne, 1) == 1);
    waits.join();
    RAWFRAME_EXPECT(got == 1 && host::stopRequested());
    std::signal(SIGINT, SIG_DFL);
    std::signal(SIGTERM, SIG_DFL);
    ::close(ends[0]);
    ::close(ends[1]);
}

#endif
