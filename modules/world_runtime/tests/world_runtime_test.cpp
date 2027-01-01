// The World as a participant: another participant adds components and a
// system, and Host iterations run exactly the ticks the pacer owes.

#include "rawframe/composition/composition.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/world/query.h"
#include "rawframe/world_runtime/errors.h"
#include "rawframe/world_runtime/players.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_runtime/save.h"
#include "rawframe/world_runtime/simulation.h"
#include "rawframe/world_runtime/system_failures.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <string_view>
#include <thread>
#include <vector>

using namespace rawframe;
using composition::HostFrame;
using composition::HostPhase;
using execution::MonotonicDuration;
using execution::MonotonicInstant;

namespace {

struct Position {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("1982ffcb-4b4e-4c45-b890-ad86ff986d47");
    static constexpr std::string_view kComponentName = "test.position";
    std::int64_t x = 0;
};

struct Velocity {
    static constexpr schema::ComponentTypeId kComponentTypeId =
        schema::ComponentTypeId::fromText("800cefb0-ad1d-4327-8a00-bc5522cdc39a");
    static constexpr std::string_view kComponentName = "test.velocity";
    std::int64_t dx = 0;
};

/// A gameplay participant: registers its components and one system with the
/// World, and spawns movers when it starts.
class Movement final : public composition::Participant, public world_runtime::SystemContributor, public world::System {
public:
    explicit Movement(world_runtime::Simulation& simulation) noexcept : simulation_(&simulation) {
    }

    [[nodiscard]] world_runtime::Simulation& simulation() const noexcept {
        return *simulation_;
    }

    result::Status declareSystems(const schema::SchemaRegistry& registry,
                                  std::vector<world::SystemDeclaration>& systems) noexcept override {
        RAWFRAME_TRY_ASSIGN(query_, (world::Query<world::Write<Position>, world::Read<Velocity>>::resolve(registry)));
        reads_ = query_->reads();
        writes_ = query_->writes();
        systems.push_back(world::SystemDeclaration{
            .identity = "movement.integrate", .reads = reads_, .writes = writes_, .system = this});
        return {};
    }

    result::Status start(composition::ParticipantContext&) noexcept override {
        world::World& world = *simulation_->world();
        RAWFRAME_TRY_ASSIGN(const auto kPosition, world.registry().key<Position>());
        RAWFRAME_TRY_ASSIGN(const auto kVelocity, world.registry().key<Velocity>());
        for (std::int64_t speed = 1; speed <= 3; ++speed) {
            RAWFRAME_TRY_ASSIGN(const world::EntityHandle kEntity, world.create());
            RAWFRAME_TRY(world.insert(kEntity, kPosition, Position{0}));
            RAWFRAME_TRY(world.insert(kEntity, kVelocity, Velocity{speed}));
        }
        return {};
    }

    result::Status run(world::SystemContext& context) noexcept override {
        query_->forEach(context.world, [](world::EntityHandle, Position& position, const Velocity& velocity) {
            position.x += velocity.dx;
        });
        return {};
    }

    std::vector<std::int64_t> positions() {
        std::vector<std::int64_t> values;
        auto all = world::Query<world::Read<Position>>::resolve(simulation_->world()->registry());
        all->forEach(*simulation_->world(), [&values](world::EntityHandle, const Position& position) {
            values.push_back(position.x);
        });
        return values;
    }

private:
    world_runtime::Simulation* simulation_;
    std::optional<world::Query<world::Write<Position>, world::Read<Velocity>>> query_;
    std::vector<schema::ComponentRuntimeId> reads_;
    std::vector<schema::ComponentRuntimeId> writes_;
};

Movement* movement = nullptr;

result::Result<composition::ParticipantOwner> makeMovement(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(world_runtime::Simulation* const kSimulation, context.capability(world_runtime::kSimulation));
    RAWFRAME_TRY(kSimulation->addComponent<Position>());
    RAWFRAME_TRY(kSimulation->addComponent<Velocity>());
    auto* created = new Movement{*kSimulation};
    RAWFRAME_TRY(kSimulation->addSystems(*created));
    movement = created;
    return composition::ParticipantOwner{created};
}

constexpr std::string_view kNeeds[] = {world_runtime::kSimulation.name};

void registerMovement(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.movement",
        .factory = &makeMovement,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 2> kRegistrars = {
    composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
    composition::RegistrarEntry{"movement_test", &registerMovement, world_runtime::kScopes},
};

result::Result<composition::Plan> plan() {
    std::vector<composition::Problem> problems;
    return composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars, .shutdownBudget = MonotonicDuration::fromSeconds(1)},
        problems);
}

void iterate(composition::Composition& composition, std::uint64_t iteration, MonotonicInstant now) {
    for (std::size_t phase = 0; phase < composition::kHostPhaseCount; ++phase) {
        composition.runHostPhase(static_cast<HostPhase>(phase), HostFrame{.iteration = iteration, .now = now});
    }
}

} // namespace

RAWFRAME_TEST(HostIterationsRunTheTicksThePacerOwes) {
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration =
        composition::Configuration::parse("world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 3\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    RAWFRAME_EXPECT(movement != nullptr);
    if (movement == nullptr) {
        return;
    }

    iterate(composition, 0, clock.now());
    RAWFRAME_EXPECT((movement->positions() == std::vector<std::int64_t>{0, 0, 0}));
    // Half a second owes 5 ticks at 10 Hz; 3 run now and 2 wait as debt.
    clock.advance(MonotonicDuration::fromMilliseconds(500));
    iterate(composition, 1, clock.now());
    RAWFRAME_EXPECT((movement->positions() == std::vector<std::int64_t>{3, 6, 9}));
    iterate(composition, 2, clock.now());
    RAWFRAME_EXPECT((movement->positions() == std::vector<std::int64_t>{5, 10, 15}));
    iterate(composition, 3, clock.now());
    RAWFRAME_EXPECT((movement->positions() == std::vector<std::int64_t>{5, 10, 15}));
    // Caught up, and a quarter of the way into the next tick: what
    // presentation draws between the last two ticks by.
    RAWFRAME_EXPECT(movement->simulation().overstep() == 0);
    clock.advance(MonotonicDuration::fromMilliseconds(25));
    iterate(composition, 4, clock.now());
    RAWFRAME_EXPECT(movement->simulation().overstep() == 0.25);
    composition.stop();
    movement = nullptr;
}

RAWFRAME_TEST(AWorldBehindTooLongIsOverloaded) {
    // The sustained tick debt: more than a second behind is
    // degraded; caught up, healthy again; behind for `world.overload_ms`,
    // overloaded, and it stays so.
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration = composition::Configuration::parse(
        "world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 1\nworld.overload_ms = 3000\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Healthy);
    // Two seconds owe twenty ticks, one runs: degraded.
    clock.advance(MonotonicDuration::fromSeconds(2));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Degraded &&
                    composition.health().reason == "tick_debt");
    // Caught up with no time passing: healthy, and the clock of being behind
    // starts again.
    for (int round = 0; round < 20; ++round) {
        iterate(composition, iteration++, clock.now());
    }
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Healthy);
    // Behind again, and for longer than it may be: overloaded.
    clock.advance(MonotonicDuration::fromSeconds(2));
    iterate(composition, iteration++, clock.now());
    clock.advance(MonotonicDuration::fromSeconds(2));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Degraded);
    clock.advance(MonotonicDuration::fromMilliseconds(1'500));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Unhealthy &&
                    composition.health().reason == composition::kOverloaded);
    // Catching up does not undo it: the Host decides what happens next.
    for (int round = 0; round < 100; ++round) {
        iterate(composition, iteration++, clock.now());
    }
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Unhealthy);
    composition.stop();
    movement = nullptr;
}

RAWFRAME_TEST(AWorldPlayedHereGoesSlowerAndIsNeverOverloaded) {
    // One tick an iteration, and each iteration half a second long: a machine
    // on which 10 ticks a second cannot be had. The World somebody plays runs
    // one each, owes no more than a quarter of a second, and goes on past every
    // limit that ends a server for others. Nor does it owe the minute the
    // others took to start.
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration = composition::Configuration::parse(
        "world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 1\nworld.overload_ms = 3000\n"
        "world.debt_limit_ms = 5000\n");
    for (const bool kPlayed : {false, true}) {
        execution::ManualClock clock;
        execution::CancellationScope root{clock};
        composition::Composition composition{*kPlan,
                                             composition::HostServices{.clock = &clock,
                                                                       .scope = &root,
                                                                       .cpu = &test::cpuExecutor(),
                                                                       .blockingIo = &test::blockingIoExecutor(),
                                                                       .configuration = &*kConfiguration}};
        RAWFRAME_EXPECT(composition.start().has_value());
        world_runtime::Simulation& simulation = movement->simulation();
        if (kPlayed) {
            simulation.playedHere();
            clock.advance(MonotonicDuration::fromSeconds(60));
        }
        std::uint64_t iteration = 0;
        iterate(composition, iteration++, clock.now());
        RAWFRAME_EXPECT(composition.health().health == composition::Health::Healthy && simulation.tick().value == 0);
        for (int round = 0; round < 100; ++round) {
            clock.advance(MonotonicDuration::fromMilliseconds(500));
            iterate(composition, iteration++, clock.now());
        }
        RAWFRAME_EXPECT(simulation.tick().value == 100);
        RAWFRAME_EXPECT(composition.health().health ==
                        (kPlayed ? composition::Health::Healthy : composition::Health::Unhealthy));
        // The clock stands: what is still owed is run, and it is little.
        for (int round = 0; round < 50; ++round) {
            iterate(composition, iteration++, clock.now());
        }
        RAWFRAME_EXPECT(simulation.tick().value == (kPlayed ? 101 : 150));
        composition.stop();
        movement = nullptr;
    }
}

namespace {

/// The values of every tick debt gauge the World said.
struct Debts final : diagnostics::Sink {
    std::vector<double> said;
    void accept(const diagnostics::Record& record) noexcept override {
        if (record.identity.code == "tick_debt") {
            said.push_back(record.value);
        }
    }
};

} // namespace

RAWFRAME_TEST(AWorldBehindSaysItsDebtOnceASecond) {
    // A machine that cannot keep up is behind every iteration: its debt is
    // said at most once a second, not once an iteration, and nought
    // once when it has caught up.
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration = composition::Configuration::parse(
        "world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 1\nworld.overload_ms = 0\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    Debts debts;
    diagnostics::Sink* const kSinks[] = {&debts};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .emitter = router.emitter(),
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    iterate(composition, iteration++, clock.now());
    // Ten seconds owe a hundred ticks; ninety iterations over 1.8 seconds,
    // each owing more than one: said at the first, and a second later.
    clock.advance(MonotonicDuration::fromSeconds(10));
    for (int round = 0; round < 90; ++round) {
        iterate(composition, iteration++, clock.now());
        clock.advance(MonotonicDuration::fromMilliseconds(20));
    }
    RAWFRAME_EXPECT(debts.said.size() == 2 && debts.said[0] > 0 && debts.said[1] > 0);
    // Caught up with no time passing, then a second on: nought, once.
    for (int round = 0; round < 200; ++round) {
        iterate(composition, iteration++, clock.now());
    }
    RAWFRAME_EXPECT(debts.said.size() == 2);
    for (int round = 0; round < 100; ++round) {
        clock.advance(MonotonicDuration::fromMilliseconds(20));
        iterate(composition, iteration++, clock.now());
    }
    RAWFRAME_EXPECT(debts.said.size() == 3 && debts.said.back() == 0);
    // A loaded machine falls a tick behind and catches up again and again:
    // six seconds of it, then caught up, say at most one a second and a
    // nought, not one each time.
    const std::size_t kBefore = debts.said.size();
    for (int round = 0; round < 40; ++round) {
        clock.advance(MonotonicDuration::fromMilliseconds(150));
        iterate(composition, iteration++, clock.now());
        iterate(composition, iteration++, clock.now());
        iterate(composition, iteration++, clock.now());
    }
    clock.advance(MonotonicDuration::fromSeconds(2));
    for (int round = 0; round < 40; ++round) {
        iterate(composition, iteration++, clock.now());
    }
    RAWFRAME_EXPECT(debts.said.size() - kBefore <= 9);
    composition.stop();
    movement = nullptr;
}

RAWFRAME_TEST(TimeAWorldStoodStillForIsNotOwed) {
    // A debugger's breakpoint holds a tick for two seconds: excused,
    // the World owes nothing for it, so it neither runs ahead to catch up
    // nor reports itself behind; the same two seconds unexcused are owed.
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration =
        composition::Configuration::parse("world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 1\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    iterate(composition, iteration++, clock.now());
    world_runtime::Simulation& simulation = movement->simulation();
    const world::TickIndex kBefore = simulation.tick();
    clock.advance(MonotonicDuration::fromSeconds(2));
    simulation.excuse(MonotonicDuration::fromSeconds(2));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Healthy && simulation.tick() == kBefore);
    // A tenth of a second later, one tick, as though no time had stood.
    clock.advance(MonotonicDuration::fromMilliseconds(100));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(simulation.tick() == world::TickIndex{kBefore.value + 1});
    // Unexcused, two seconds are owed and the World is behind.
    clock.advance(MonotonicDuration::fromSeconds(2));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Degraded &&
                    composition.health().reason == "tick_debt");
    composition.stop();
    movement = nullptr;
}

RAWFRAME_TEST(APausedWorldRunsOnlyItsStepsAndDoesNotHurryAfter) {
    // Paused for two seconds: no tick runs but the three stepped,
    // one an iteration at this catch-up, and nothing is owed for the time
    // it stood, so once let run it runs a tick a tenth of a second.
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration =
        composition::Configuration::parse("world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 1\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    iterate(composition, iteration++, clock.now());
    world_runtime::Simulation& simulation = movement->simulation();
    simulation.step(2);
    RAWFRAME_EXPECT(simulation.stepsLeft() == 0);
    simulation.pause(true);
    const world::TickIndex kPaused = simulation.tick();
    for (int round = 0; round < 10; ++round) {
        clock.advance(MonotonicDuration::fromMilliseconds(200));
        iterate(composition, iteration++, clock.now());
    }
    RAWFRAME_EXPECT(simulation.paused() && simulation.tick() == kPaused &&
                    composition.health().health == composition::Health::Healthy);
    simulation.step(3);
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(simulation.tick() == world::TickIndex{kPaused.value + 1} && simulation.stepsLeft() == 2);
    iterate(composition, iteration++, clock.now());
    iterate(composition, iteration++, clock.now());
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(simulation.tick() == world::TickIndex{kPaused.value + 3} && simulation.stepsLeft() == 0);
    // Steps asked and not run are dropped as it runs again.
    simulation.step(5);
    simulation.pause(false);
    RAWFRAME_EXPECT(simulation.stepsLeft() == 0);
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(simulation.tick() == world::TickIndex{kPaused.value + 3});
    clock.advance(MonotonicDuration::fromMilliseconds(100));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(simulation.tick() == world::TickIndex{kPaused.value + 4} &&
                    composition.health().health == composition::Health::Healthy);
    composition.stop();
    movement = nullptr;
}

RAWFRAME_TEST(SpecThresholdsDegradeAndOverloadAWorldSooner) {
    // The canonical thresholds: 100 ms behind is degraded,
    // and 500 ms behind is overloaded at once, however briefly.
    const auto kPlan = plan();
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration =
        composition::Configuration::parse("world.tick_rate = 10\nworld.maximum_ticks_per_iteration = 1\n"
                                          "world.degraded_ms = 100\nworld.debt_limit_ms = 500\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    iterate(composition, iteration++, clock.now());
    // Owing three ticks, one runs: two behind, 200 ms, degraded.
    clock.advance(MonotonicDuration::fromMilliseconds(300));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Degraded);
    // Owing six more, one runs: seven behind, 700 ms, overloaded.
    clock.advance(MonotonicDuration::fromMilliseconds(600));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(composition.health().health == composition::Health::Unhealthy &&
                    composition.health().reason == composition::kOverloaded);
    composition.stop();
    movement = nullptr;
}

RAWFRAME_TEST(BadWorldSettingsFailTheStart) {
    const auto kPlan = plan();
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    for (const std::string_view kText : {"world.tick_rate = 0",
                                         "world.maximum_ticks_per_iteration = 0",
                                         "world.root_seed = minus one",
                                         "world.degraded_ms = 0",
                                         "world.degraded_ms = 500\nworld.debt_limit_ms = 100"}) {
        const auto kConfiguration = composition::Configuration::parse(kText);
        composition::Composition composition{*kPlan,
                                             composition::HostServices{.clock = &clock,
                                                                       .scope = &root,
                                                                       .cpu = &test::cpuExecutor(),
                                                                       .blockingIo = &test::blockingIoExecutor(),
                                                                       .configuration = &*kConfiguration}};
        RAWFRAME_EXPECT(!composition.start().has_value());
    }
    movement = nullptr;
}

RAWFRAME_TEST(APlayersIdentityIsTheirSessions) {
    const auto kBytes = [](std::string_view text) {
        return std::as_bytes(std::span{text.data(), text.size()});
    };
    // A versioned derivation: this value, from SHA-256 of the label and
    // "runner-0", is its identity.
    const auto kRunner = world_runtime::playerIdentity(kBytes("runner-0"));
    RAWFRAME_EXPECT(kRunner.has_value() && kRunner->value.high == 0x26ad4e77a953e78c &&
                    kRunner->value.low == 0xf2efa79ded3521f7);
    RAWFRAME_EXPECT(world_runtime::playerIdentity(kBytes("runner-0")) == kRunner &&
                    world_runtime::playerIdentity(kBytes("runner-1")) != kRunner);
    // Asking for no session is playing without one.
    RAWFRAME_EXPECT(!world_runtime::playerIdentity({}).has_value());
}

namespace {

/// The records said, by their code and the count of failures each tells.
struct Said final : diagnostics::Sink {
    std::vector<std::pair<std::string, std::string>> records;
    void accept(const diagnostics::Record& record) noexcept override {
        records.emplace_back(record.identity.code, "");
        for (const diagnostics::Field& field : record.fields) {
            if (field.key.text == "failures") {
                records.back().second = std::to_string(field.value.integer);
            }
        }
    }
};

} // namespace

RAWFRAME_TEST(ASystemThatFailsEveryTickIsSaidOnceAMinute) {
    Said said;
    diagnostics::Sink* const kSinks[] = {&said};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    diagnostics::Emitter emitter = router.emitter();
    world_runtime::SystemFailures failures{{"test", "failed"}, {"test", "runs_again"}, "a system failed"};
    std::uint64_t tick = 0;
    const auto kRun = [&](int ticks, const char* error) {
        for (int each = 0; each < ticks; ++each, ++tick) {
            world::TickReport report{.tick = {tick}};
            if (error != nullptr) {
                report.failures.push_back({"game.dig",
                                           result::fail(result::ErrorClass::Internal,
                                                        world_runtime::kWorldRuntimeDomain,
                                                        code(world_runtime::WorldRuntimeError::AlreadyStarted),
                                                        error)
                                               .error()});
            }
            failures.report(report, tick, world::TickRate{}, emitter);
        }
    };
    // Ninety seconds of one error, a second of another, and then none.
    kRun(90 * 60, "too deep");
    kRun(60, "too wide");
    kRun(120, nullptr);
    RAWFRAME_EXPECT(said.records ==
                    (std::vector<std::pair<std::string, std::string>>{
                        {"failed", "1"}, {"failed", "3600"}, {"failed", "1800"}, {"runs_again", "5460"}}));
}

#if RAWFRAME_FILE_SYSTEM && RAWFRAME_THREADS
namespace {

/// A game that keeps the positions of its players and of what is its own.
class Visits final : public composition::Participant, public world_runtime::SavePlan {
public:
    explicit Visits(world_runtime::Simulation& of) noexcept : simulation(&of) {
    }
    [[nodiscard]] result::Result<const world_save::SaveDeclaration*> saveDeclaration() const override {
        return &hall;
    }
    [[nodiscard]] const world_save::SaveDeclaration* playerSaveDeclaration() const noexcept override {
        return &declaration;
    }
    composition::CapabilityObject provide(std::string_view) noexcept override {
        return composition::provideAs<world_runtime::SavePlan>(*this);
    }

    world_runtime::Simulation* simulation;
    world_save::SaveDeclaration declaration = keeping("visitor");
    world_save::SaveDeclaration hall = keeping("hall");

private:
    static world_save::SaveDeclaration keeping(std::string document) {
        return {.document = std::move(document),
                .components = {{.id = Position::kComponentTypeId,
                                .mark = 1,
                                .fields = {{.name = "x", .offset = 0, .kind = world_save::FieldKind::I64}}}}};
    }
};

class Door final : public composition::Participant {};

Visits* visits = nullptr;
world_runtime::PlayerPresence* presence = nullptr;

result::Result<composition::ParticipantOwner> makeVisits(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(world_runtime::Simulation* const kSimulation, context.capability(world_runtime::kSimulation));
    RAWFRAME_TRY(kSimulation->addComponent<world::Persistent>());
    RAWFRAME_TRY(kSimulation->addComponent<Position>());
    visits = new Visits{*kSimulation};
    return composition::ParticipantOwner{visits};
}

result::Result<composition::ParticipantOwner> makeDoor(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(presence, context.capability(world_runtime::kPlayerPresence));
    return composition::ParticipantOwner{new Door};
}

constexpr std::string_view kPlans[] = {world_runtime::kSavePlan.name};
constexpr std::string_view kNeedsPresence[] = {world_runtime::kPlayerPresence.name};

void registerVisits(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.visits",
        .factory = &makeVisits,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kPlans,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = MonotonicDuration::fromMilliseconds(10)},
    });
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.door",
        .factory = &makeDoor,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeedsPresence,
        .lifecycle = {.stopBudget = MonotonicDuration::fromMilliseconds(10)},
    });
}

} // namespace

RAWFRAME_TEST(APlayerFindsTheirNewestSaveAndOneRefusedIsKeptAgain) {
    const std::array<composition::RegistrarEntry, 3> kEntries = {
        composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
        composition::RegistrarEntry{"saves", &world_runtime::registerSaves, world_runtime::kScopes},
        composition::RegistrarEntry{"visits_test", &registerVisits, world_runtime::kScopes}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kEntries, .shutdownBudget = MonotonicDuration::fromSeconds(2)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value());
    const std::filesystem::path kDirectory = test::scratchDirectory("visits");
    const auto kConfiguration = composition::Configuration::parse(
        "save.namespace = 00000000000000000000000000000001\nsave.directory = " + kDirectory.generic_string() + "\n");
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    execution::Executor io{{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    Said said;
    diagnostics::Sink* const kSinks[] = {&said};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &io,
                                                                   .emitter = router.emitter(),
                                                                   .configuration = &*kConfiguration}};
    // What a server left that ended in the middle of a write is taken away.
    std::filesystem::create_directories(kDirectory);
    const std::filesystem::path kLeft = kDirectory / "world.rfsave.partial-7";
    std::ofstream{kLeft} << "half";
    std::filesystem::last_write_time(kLeft, std::filesystem::file_time_type::clock::now() - std::chrono::hours{2});
    RAWFRAME_EXPECT(composition.start().has_value() && visits != nullptr && presence != nullptr);
    if (visits == nullptr || presence == nullptr) {
        return;
    }
    world::World& world = *visits->simulation->world();
    const auto kPosition = *world.registry().key<Position>();
    const world_runtime::PlayerIdentity kWho{base::Bits128{.high = 7, .low = 9}};
    // Joins, says where they stand, and leaves from `x`.
    const auto kVisit = [&](std::int64_t x) {
        const world::EntityHandle kPlayer = *world.create();
        RAWFRAME_EXPECT(world.insert(kPlayer, kPosition, Position{0}).has_value());
        presence->joined(world, kPlayer, kWho);
        const std::int64_t kFound = world.get(kPlayer, kPosition)->x;
        RAWFRAME_EXPECT(world.insert(kPlayer, kPosition, Position{x}).has_value());
        presence->leaving(world, kPlayer, kWho);
        RAWFRAME_EXPECT(world.destroy(kPlayer).has_value());
        return kFound;
    };
    const auto kSaid = [&said](std::string_view code) {
        return std::ranges::count(said.records, code, &std::pair<std::string, std::string>::first);
    };
    RAWFRAME_EXPECT(!std::filesystem::exists(kLeft));
    // The disk is busy with another's: nothing they leave is written yet.
    std::atomic<bool> busy{true};
    const execution::OwnerId kOther{0x7e57};
    RAWFRAME_EXPECT(io.admitOwner(kOther, {.maximumPendingTasks = 1}).has_value());
    RAWFRAME_EXPECT(io.submit(kOther, execution::Priority::Normal, [&busy]() noexcept {
                          busy.wait(true);
                      }).has_value());
    RAWFRAME_EXPECT(kVisit(5) == 0);
    RAWFRAME_EXPECT(kVisit(6) == 5);
    RAWFRAME_EXPECT(kVisit(7) == 6);
    busy = false;
    busy.notify_all();
    const auto kSettled = [&] {
        for (int each = 0; each < 5000 && kSaid("save_kept") == 0; ++each) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
            iterate(composition, 0, clock.now());
        }
    };
    kSettled();
    // One write for the three.
    RAWFRAME_EXPECT(kSaid("save_kept") == 1);
    // With a folder where their save was, which cannot be read, they are not let
    // in, which is said once, and as the save is back they are. Not with the
    // whole directory away: Windows moves none that a server holds a file in.
    const std::filesystem::path kFile = kDirectory / "p-00000000000000070000000000000009.rfsave";
    std::filesystem::rename(kFile, kDirectory / "aside");
    std::filesystem::create_directory(kFile);
    RAWFRAME_EXPECT(!presence->admits(kWho) && !presence->admits(kWho) && kSaid("player_save_unread") == 1);
    std::filesystem::remove(kFile);
    std::filesystem::rename(kDirectory / "aside", kFile);
    RAWFRAME_EXPECT(presence->admits(kWho));
    iterate(composition, 0, clock.now());
    // Their file damaged, they play without it, and it is not written over;
    // that is said. The good one back, they are kept as before.
    std::filesystem::copy_file(kFile, kDirectory / "good");
    std::ofstream{kFile} << "damaged";
    RAWFRAME_EXPECT(kVisit(8) == 0);
    RAWFRAME_EXPECT(kSaid("player_save_refused") == 1 && kSaid("player_save_not_kept") == 1);
    std::filesystem::rename(kDirectory / "good", kFile);
    RAWFRAME_EXPECT(kVisit(9) == 7);
    RAWFRAME_EXPECT(kVisit(10) == 9);
    // The World follows ten seconds after somebody left, and with it one who
    // stays is kept, as they are every five minutes.
    const std::filesystem::path kWorld = kDirectory / "world.rfsave";
    RAWFRAME_EXPECT(!std::filesystem::exists(kWorld));
    const world::EntityHandle kStays = *world.create();
    RAWFRAME_EXPECT(world.insert(kStays, kPosition, Position{0}).has_value());
    presence->joined(world, kStays, kWho);
    clock.advance(MonotonicDuration::fromSeconds(10));
    iterate(composition, 0, clock.now());
    for (int each = 0; each < 5000 && !std::filesystem::exists(kWorld); ++each) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    RAWFRAME_EXPECT(std::filesystem::exists(kWorld));
    RAWFRAME_EXPECT(world.insert(kStays, kPosition, Position{11}).has_value());
    clock.advance(MonotonicDuration::fromSeconds(300));
    iterate(composition, 0, clock.now());
    RAWFRAME_EXPECT(kVisit(12) == 11);
    // A World that grows is told of before its save is past the limit, and
    // past it the error says by how much, while its players are still kept.
    const auto kPersistent = *world.registry().key<world::Persistent>();
    const auto kGrow = [&](std::uint64_t from, std::uint64_t to) {
        for (std::uint64_t each = from; each < to; ++each) {
            const world::EntityHandle kThing = *world.create();
            RAWFRAME_EXPECT(world.insert(kThing, kPersistent, world::Persistent{.high = 1, .low = each}).has_value());
            RAWFRAME_EXPECT(world.insert(kThing, kPosition, Position{1}).has_value());
        }
        clock.advance(MonotonicDuration::fromSeconds(300));
        iterate(composition, 0, clock.now());
    };
    kGrow(1, 50'000);
    RAWFRAME_EXPECT(kSaid("save_near_limit") == 0);
    kGrow(50'000, 53'000);
    RAWFRAME_EXPECT(kSaid("save_near_limit") == 1 && kSaid("save_keep_failed") == 0);
    kGrow(53'000, 66'000);
    RAWFRAME_EXPECT(kSaid("save_keep_failed") == 1 && kVisit(13) == 12);
    composition.stop();
    visits = nullptr;
    presence = nullptr;
    std::filesystem::remove_all(kDirectory);
}
#endif
