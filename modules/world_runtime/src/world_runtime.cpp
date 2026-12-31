#include "checkpoints.h"
#include "rawframe/composition/composition.h"
#include "rawframe/world_runtime/errors.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_runtime/simulation.h"
#include "rawframe/world_runtime/system_failures.h"

#include <algorithm>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <string>

namespace rawframe::world_runtime {

namespace {

constexpr std::string_view kIdentity = "rawframe.world_runtime.world";
constexpr std::string_view kProvided[] = {kSimulation.name};

constexpr diagnostics::EventIdentity kSystemFailed{"world_runtime", "system_failed"};
constexpr diagnostics::EventIdentity kSystemRunsAgain{"world_runtime", "system_runs_again"};
constexpr diagnostics::EventIdentity kTickFailed{"world_runtime", "tick_failed"};
constexpr diagnostics::EventIdentity kTickDebt{"world_runtime", "tick_debt"};
constexpr diagnostics::EventIdentity kOverloadedEvent{"world_runtime", "overloaded"};
constexpr diagnostics::EventIdentity kPlaysSlower{"world_runtime", "plays_slower"};
constexpr diagnostics::EventIdentity kTickSummary{"world_runtime", "tick_summary"};

/// How often a World behind says how far: its debt gauge at most this
/// often, so a machine that cannot keep up logs one a second, not one a tick.
constexpr execution::MonotonicDuration kDebtSaidEvery = execution::MonotonicDuration::fromSeconds(1);

/// The most a World somebody plays here may be behind: as much as a frame
/// counts of a halt (`frame.seconds`).
constexpr execution::MonotonicDuration kMostBehindPlayed = execution::MonotonicDuration::fromMilliseconds(250);
/// It says that it plays slower once this much time is gone, a single halt
/// being none, and then once a minute at the most.
constexpr execution::MonotonicDuration kSlowerSaidFrom = execution::MonotonicDuration::fromSeconds(1);
constexpr execution::MonotonicDuration kSlowerSaidEvery = execution::MonotonicDuration::fromSeconds(60);

/// Tick durations kept for the summary: the most recent this many.
constexpr std::size_t kKeptTickDurations = std::size_t{1} << 16U;

std::unexpected<result::Error> alreadyStarted(std::string_view description) {
    return std::unexpected<result::Error>{result::fail(result::ErrorClass::FailedPrecondition,
                                                       kWorldRuntimeDomain,
                                                       code(WorldRuntimeError::AlreadyStarted),
                                                       description)
                                              .error()};
}

struct Settings {
    world::TickRate rate;
    std::uint32_t maximumTicksPerIteration = 4;
    world::WorldSettings world;
    /// How far behind a World is degraded (the degraded debt
    /// threshold), and past which it is overloaded at once (its shutdown
    /// threshold; nought never), in milliseconds of ticks.
    std::uint64_t degradedMs = 1000;
    std::uint64_t debtLimitMs = 0;
    /// How long a World may stay degraded before it is overloaded; nought
    /// never.
    execution::MonotonicDuration overloadAfter;
    /// An editor's World: ticks at its rate, but only the systems
    /// that run while editing, so it shows its documents and nothing plays.
    bool edited = false;
};

result::Result<Settings> readSettings(const composition::Configuration& configuration) {
    constexpr std::uint64_t kMaximum32 = std::numeric_limits<std::uint32_t>::max();
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kTicks, configuration.unsignedInteger("world.tick_rate", 60));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kSeconds, configuration.unsignedInteger("world.tick_rate_seconds", 1));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kCatchUp,
                        configuration.unsignedInteger("world.maximum_ticks_per_iteration", 4));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kSeed, configuration.unsignedInteger("world.root_seed", 0));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kEntities,
                        configuration.unsignedInteger("world.maximum_entities", std::uint64_t{1} << 20U));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kOverloadMs, configuration.unsignedInteger("world.overload_ms", 30'000));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kDegradedMs, configuration.unsignedInteger("world.degraded_ms", 1000));
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kDebtLimitMs, configuration.unsignedInteger("world.debt_limit_ms", 0));
    if (kTicks > kMaximum32 || kSeconds > kMaximum32 || kCatchUp == 0 || kCatchUp > kMaximum32 || kEntities == 0 ||
        kEntities > kMaximum32 || kOverloadMs > kMaximum32 || kDegradedMs == 0 || kDegradedMs > kMaximum32 ||
        kDebtLimitMs > kMaximum32 || (kDebtLimitMs != 0 && kDebtLimitMs < kDegradedMs)) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kWorldRuntimeDomain,
                            code(WorldRuntimeError::SettingOutOfRange),
                            "a world setting is out of range");
    }
    // A stepped Host's film would lose the ticks that a step is ahead by.
    RAWFRAME_TRY_ASSIGN(const std::uint64_t kSteps, configuration.unsignedInteger("host.step_rate", 0));
    if (kSteps != 0 && kSteps <= kMaximum32 && kTicks > kSteps * kSeconds * kCatchUp) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kWorldRuntimeDomain,
                            code(WorldRuntimeError::SettingOutOfRange),
                            "a step of host.step_rate holds more ticks than world.maximum_ticks_per_iteration");
    }
    RAWFRAME_TRY_ASSIGN(const bool kEdited, configuration.truth("world.edited", false));
    RAWFRAME_TRY_ASSIGN(const world::TickRate kRate,
                        world::TickRate::of(static_cast<std::uint32_t>(kTicks), static_cast<std::uint32_t>(kSeconds)));
    return Settings{
        .rate = kRate,
        .maximumTicksPerIteration = static_cast<std::uint32_t>(kCatchUp),
        .world = world::WorldSettings{.maximumEntities = static_cast<std::uint32_t>(kEntities),
                                      .rootSeed = world::RootSeed{kSeed}},
        .degradedMs = kDegradedMs,
        .debtLimitMs = kDebtLimitMs,
        .overloadAfter = execution::MonotonicDuration::fromMilliseconds(static_cast<std::int64_t>(kOverloadMs)),
        .edited = kEdited,
    };
}

/// The World participant: owns the registry, World, schedule, and pacer, and
/// runs due ticks in `run_worlds`.
class WorldRuntime final : public composition::Participant, public Simulation {
public:
    explicit WorldRuntime(Settings settings) noexcept : settings_(settings) {
    }

    result::Status addComponent(const schema::ComponentDescriptor& descriptor) override {
        if (started_) {
            return alreadyStarted("components are added before the World starts");
        }
        registryBuilder_.add(descriptor);
        return {};
    }

    result::Status addSystems(SystemContributor& contributor) override {
        if (started_) {
            return alreadyStarted("systems are added before the World starts");
        }
        contributors_.push_back(&contributor);
        return {};
    }

    result::Status addCheckpointPart(world_snapshot::StatePart& part) override {
        if (started_) {
            return alreadyStarted("a checkpoint's parts are added before the World starts");
        }
        parts_.push_back(&part);
        return {};
    }
    std::span<world_snapshot::StatePart* const> checkpointParts() const noexcept override {
        return parts_;
    }

    world::World* world() noexcept override {
        return world_.get();
    }
    world::TickIndex tick() const noexcept override {
        return tick_;
    }
    world::TickRate rate() const noexcept override {
        return settings_.rate;
    }
    double overstep() const noexcept override {
        return running_ && !paused_ ? overstep_ : 0;
    }
    std::uint64_t generation() const noexcept override {
        return generation_;
    }

    result::Result<std::unique_ptr<world::World>> candidate() const override {
        if (registry_ == nullptr) {
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::FailedPrecondition,
                             kWorldRuntimeDomain,
                             code(WorldRuntimeError::NotStarted),
                             "a candidate World exists only once the World has started")
                    .error()};
        }
        return std::make_unique<world::World>(registry_, settings_.world);
    }

    void replace(std::unique_ptr<world::World> world, world::TickIndex next) noexcept override {
        world_ = std::move(world);
        tick_ = next;
        ++generation_;
    }

    void excuse(execution::MonotonicDuration stood) noexcept override {
        if (pacer_.has_value()) {
            pacer_->excuse(stood);
        }
    }

    TickProfile profile() const override {
        TickProfile made{.ticks = profiled_.size(), .lastTick = profiledTick_, .tickNanoseconds = {}, .systems = {}};
        for (const std::string& kSystem : profiledSystems_) {
            made.systems.push_back({.system = kSystem, .totalNanoseconds = 0, .mostNanoseconds = 0});
        }
        for (const auto& [kTick, kSystems] : profiled_) {
            made.tickNanoseconds.push_back(kTick);
            for (std::size_t each = 0; each < kSystems.size() && each < made.systems.size(); ++each) {
                made.systems[each].totalNanoseconds += kSystems[each];
                made.systems[each].mostNanoseconds = std::max(made.systems[each].mostNanoseconds, kSystems[each]);
            }
        }
        return made;
    }

    void holdAt(std::optional<world::TickIndex> limit) noexcept override {
        hold_ = limit;
    }

    void pause(bool paused) noexcept override {
        if (paused_ && !paused) {
            steps_ = 0;
        }
        paused_ = paused;
    }
    bool paused() const noexcept override {
        return paused_;
    }
    void step(std::uint32_t ticks) noexcept override {
        // Bounded, however many times it is asked: an hour at 60 a second.
        constexpr std::uint32_t kMostSteps = 216'000;
        if (paused_) {
            steps_ = std::min(kMostSteps, steps_ + std::min(ticks, kMostSteps));
        }
    }
    std::uint32_t stepsLeft() const noexcept override {
        return steps_;
    }

    void playedHere() noexcept override {
        playedHere_ = true;
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        started_ = true;
        context_ = &context;
        emitter_ = context.emitter();
        clock_ = &context.machineClock();
        durations_.reserve(kKeptTickDurations);
        RAWFRAME_TRY_ASSIGN(registry_, registryBuilder_.freeze());
        world_ = std::make_unique<world::World>(registry_, settings_.world);
        std::vector<world::SystemDeclaration> declarations;
        for (SystemContributor* contributor : contributors_) {
            RAWFRAME_TRY(contributor->declareSystems(*registry_, declarations));
        }
        RAWFRAME_TRY_ASSIGN(world::Schedule schedule, world::Schedule::compile(declarations, *registry_));
        schedule_.emplace(std::move(schedule));
        timeline_ = context.timeline();
        schedule_->recordOn(timeline_);
        pacer_.emplace(settings_.rate, settings_.maximumTicksPerIteration, context.clock().now());
        running_ = true;
        return {};
    }

    void quiesce() noexcept override {
        running_ = false;
    }

    void stop() noexcept override {
        summarize();
        schedule_.reset();
        world_.reset();
    }

    void runHostPhase(composition::HostPhase, const composition::HostFrame& frame) noexcept override {
        if (!running_) {
            return;
        }
        // Paused: the time since the last iteration excused, as a
        // breakpoint's is, and only stepped ticks run, outside the pacer's
        // count, so the World neither hurries nor waits once let go.
        if (paused_ && lastFrame_.has_value()) {
            pacer_->excuse(frame.now - *lastFrame_);
        }
        // Played here, its time counts from the first iteration: what the
        // others took to start is loading, and the game is not behind for it.
        if (playedHere_ && !lastFrame_.has_value()) {
            pacer_.emplace(settings_.rate, settings_.maximumTicksPerIteration, frame.now);
        }
        lastFrame_ = frame.now;
        if (playedHere_ && !paused_) {
            letTimeGo(frame.now);
        }
        const world::TickPacer::Due kDue =
            paused_ ? world::TickPacer::Due{.run = std::min(steps_, settings_.maximumTicksPerIteration)}
                    : pacer_->due(frame.now);
        for (std::uint32_t index = 0; index < kDue.run && running_ && (!hold_ || tick_ < *hold_); ++index) {
            const execution::MonotonicInstant kStart = clock_->now();
            auto report = schedule_->runTick(*world_, tick_, settings_.rate, emitter_, clock_, settings_.edited);
            const execution::MonotonicDuration kTook = clock_->now() - kStart;
            record(kTook);
            if (timeline_ != nullptr) {
                timeline_->judge(kTook);
            }
            if (report.has_value()) {
                profileTick(kTook, *report);
            }
            if (!report.has_value()) {
                // The World's state is no longer trustworthy: stop ticking and
                // say so once. The Host decides what happens next.
                running_ = false;
                emitter_.log(diagnostics::Severity::Critical,
                             kTickFailed,
                             "a World tick failed at its barrier",
                             {diagnostics::field("tick", tick_.value)});
                context_->reportHealth(composition::Health::Unhealthy, "tick_failed");
                return;
            }
            failures_.report(*report, report->tick.value, settings_.rate, emitter_);
            if (paused_) {
                --steps_;
            } else {
                pacer_->ran(1);
            }
        }
        overstep_ = pacer_->overstep(frame.now);
        // Its debt at most once a second, however often it falls behind and
        // catches up; caught up, nought once.
        if ((kDue.debt != 0 || debtShown_ != 0) &&
            (!debtSaid_.has_value() || frame.now - *debtSaid_ >= kDebtSaidEvery)) {
            emitter_.gauge(kTickDebt, diagnostics::Unit::Count, static_cast<double>(kDue.debt));
            debtSaid_ = frame.now;
            debtShown_ = kDue.debt;
        }
        context_->reportMemory(world_->heldBytes());
        // The tick progress, on the thresholds: a
        // World `world.degraded_ms` or more behind is degraded, and healthy
        // again once it has caught up; one degraded for longer than
        // `world.overload_ms`, or `world.debt_limit_ms` behind, is
        // overloaded, and stays so.
        const std::uint64_t kDebtMs = kDue.debt * 1000 * settings_.rate.seconds / settings_.rate.ticks;
        if (overloaded_) {
            return;
        }
        if (kDebtMs < settings_.degradedMs) {
            behindSince_.reset();
            context_->reportHealth(composition::Health::Healthy, {});
            return;
        }
        if (!behindSince_.has_value()) {
            behindSince_ = frame.now;
        }
        if (!playedHere_ &&
            ((settings_.overloadAfter.nanoseconds != 0 && frame.now - *behindSince_ >= settings_.overloadAfter) ||
             (settings_.debtLimitMs != 0 && kDebtMs >= settings_.debtLimitMs))) {
            overloaded_ = true;
            emitter_.log(diagnostics::Severity::Critical,
                         kOverloadedEvent,
                         "the World has been behind for longer than it may be",
                         {diagnostics::field("debt", kDue.debt),
                          diagnostics::field("behindMs", (frame.now - *behindSince_).nanoseconds / 1'000'000)});
            context_->reportHealth(composition::Health::Unhealthy, composition::kOverloaded);
            return;
        }
        context_->reportHealth(composition::Health::Degraded, "tick_debt");
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kSimulation.name) {
            return composition::provideAs<Simulation>(*this);
        }
        return {};
    }

private:
    /// What a World somebody plays here cannot make up is not owed.
    void letTimeGo(execution::MonotonicInstant now) {
        const std::uint64_t kMost = std::max<std::uint64_t>(1, settings_.rate.ticksIn(kMostBehindPlayed));
        const execution::MonotonicDuration kGone = pacer_->letGo(now, kMost);
        letGo_ = letGo_ + kGone;
        letGoUnsaid_ = letGoUnsaid_ + kGone;
        if (letGoUnsaid_ < kSlowerSaidFrom || (slowerSaid_.has_value() && now - *slowerSaid_ < kSlowerSaidEvery)) {
            return;
        }
        emitter_.log(diagnostics::Severity::Warning,
                     kPlaysSlower,
                     "this machine cannot keep the World's rate, so the game plays slower",
                     {diagnostics::field("lostMs", letGoUnsaid_.nanoseconds / 1'000'000),
                      diagnostics::field("lostInAllMs", letGo_.nanoseconds / 1'000'000)});
        letGoUnsaid_ = {};
        slowerSaid_ = now;
    }

    void record(execution::MonotonicDuration duration) {
        if (durations_.size() < kKeptTickDurations) {
            durations_.push_back(duration.nanoseconds);
        } else {
            durations_[recorded_ % kKeptTickDurations] = duration.nanoseconds;
        }
        ++recorded_;
    }

    /// How long ticks took, for the tick budget, and the entities
    /// the World holds then: once, at stop.
    void summarize() {
        if (durations_.empty()) {
            return;
        }
        std::vector<std::int64_t> sorted = durations_;
        std::sort(sorted.begin(), sorted.end());
        const auto kAt = [&sorted](double fraction) {
            return static_cast<double>(
                       sorted[static_cast<std::size_t>(fraction * static_cast<double>(sorted.size() - 1))]) /
                   1000.0;
        };
        emitter_.log(diagnostics::Severity::Info,
                     kTickSummary,
                     "World tick durations, in microseconds, and the entities at the end",
                     {diagnostics::field("ticks", recorded_),
                      diagnostics::field("p50", kAt(0.50)),
                      diagnostics::field("p95", kAt(0.95)),
                      diagnostics::field("p99", kAt(0.99)),
                      diagnostics::field("max", kAt(1.0)),
                      diagnostics::field("entities",
                                         static_cast<std::uint64_t>(world_ != nullptr ? world_->entityCount() : 0))});
    }

    Settings settings_;
    const execution::MonotonicSource* clock_ = nullptr;
    execution::Timeline* timeline_ = nullptr;
    std::vector<std::int64_t> durations_;
    std::uint64_t recorded_ = 0;
    /// The last ticks a profiler reads: each one's duration and its
    /// systems' times, in the order the schedule ran them.
    static constexpr std::size_t kProfiledTicks = 120;
    std::vector<std::string> profiledSystems_;
    std::deque<std::pair<std::int64_t, std::vector<std::int64_t>>> profiled_;
    std::uint64_t profiledTick_ = 0;

    void profileTick(execution::MonotonicDuration duration, const world::TickReport& report) {
        if (profiledSystems_.size() != report.times.size()) {
            profiledSystems_.clear();
            profiled_.clear();
            for (const world::TickReport::SystemTime& kTime : report.times) {
                profiledSystems_.emplace_back(kTime.system);
            }
        }
        std::vector<std::int64_t> systems;
        systems.reserve(report.times.size());
        for (const world::TickReport::SystemTime& kTime : report.times) {
            systems.push_back(kTime.nanoseconds);
        }
        profiled_.emplace_back(duration.nanoseconds, std::move(systems));
        if (profiled_.size() > kProfiledTicks) {
            profiled_.pop_front();
        }
        profiledTick_ = report.tick.value;
    }
    schema::RegistryBuilder registryBuilder_;
    std::vector<SystemContributor*> contributors_;
    std::vector<world_snapshot::StatePart*> parts_;
    std::shared_ptr<const schema::SchemaRegistry> registry_;
    std::unique_ptr<world::World> world_;
    std::optional<world::Schedule> schedule_;
    std::optional<world::TickPacer> pacer_;
    world::TickIndex tick_;
    std::uint64_t generation_ = 0;
    /// Paused, the ticks stepped and not yet run, and when the last
    /// iteration was.
    bool paused_ = false;
    std::uint32_t steps_ = 0;
    std::optional<execution::MonotonicInstant> lastFrame_;
    /// How far into the next tick the last iteration was.
    double overstep_ = 0;
    std::optional<world::TickIndex> hold_;
    composition::ParticipantContext* context_ = nullptr;
    diagnostics::Emitter emitter_;
    bool started_ = false;
    bool running_ = false;
    /// When the World fell more than a second behind, while it stays there;
    /// and whether it has been behind too long.
    std::optional<execution::MonotonicInstant> behindSince_;
    /// When its debt was last said, and what it was.
    std::optional<execution::MonotonicInstant> debtSaid_;
    std::uint64_t debtShown_ = 0;
    SystemFailures failures_{
        kSystemFailed, kSystemRunsAgain, "a system returned an error; its commands were discarded"};
    bool overloaded_ = false;
    /// Whether a person plays here, the time let go for it, what of it was
    /// not yet said, and when it last was.
    bool playedHere_ = false;
    execution::MonotonicDuration letGo_;
    execution::MonotonicDuration letGoUnsaid_;
    std::optional<execution::MonotonicInstant> slowerSaid_;
};

result::Result<composition::ParticipantOwner> makeWorldRuntime(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(const Settings kSettings, readSettings(context.configuration()));
    return composition::ParticipantOwner{new WorldRuntime{kSettings}};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = kIdentity,
        .factory = &makeWorldRuntime,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(100)},
        .observabilityIdentity = "world_runtime.world",
        .budgetOwner = "world",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::RunWorlds),
    });
    registerCheckpoints(registrar);
}

} // namespace rawframe::world_runtime
