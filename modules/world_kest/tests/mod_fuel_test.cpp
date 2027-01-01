// The steps a mod may take in a tick, whatever it is asked for in it: a mod
// that spends them all tick after tick is put aside, and a World restored in
// the middle of that puts it aside in the same tick as the one that ran on.

#include "rawframe/diagnostics/router.h"
#include "rawframe/test/test.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/kest_systems.h"
#include "rawframe/world_kest/mod_fuel.h"
#include "rawframe/world_runtime/system_failures.h"
#include "rawframe/world_snapshot/checkpoint.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using world_kest::KestSystems;
using world_kest::ModFuelPart;
using world_kest::SharedFuel;

namespace {

constexpr auto kCountId = schema::ComponentTypeId::fromText("b7f0c1d2-3a4e-4c58-9d16-7e8a5b2c0f93");
constexpr std::uint64_t kSteps = 10'000;
constexpr std::string_view kProgram = R"(module greedy

struct Count {
    ticks: u32
}

fn count(rows: i32, counts: [Count]) {
    counts[0] = Count(counts[0].ticks + u32(1))
}

fn spin(rows: i32, counts: [Count]) {
    while true {
    }
}
)";

/// The codes of what was logged.
struct Codes final : diagnostics::Sink {
    std::vector<std::string> codes;
    void accept(const diagnostics::Record& record) noexcept override {
        codes.emplace_back(record.identity.code);
    }
};

/// A World with one count, which a mod's first handler raises each tick; its
/// second never ends, so its third is left no steps.
struct Greedy {
    std::shared_ptr<const schema::SchemaRegistry> registry;
    std::unique_ptr<world::World> world;
    std::shared_ptr<SharedFuel> fuel;
    ModFuelPart part;
    std::unique_ptr<KestSystems> systems;
    std::optional<world::Schedule> schedule;
    world::TickIndex tick;
    int spent = 0;
    /// What the log says of its handlers.
    Codes codes;
    std::array<diagnostics::Sink*, 1> sinks = {&codes};
    diagnostics::Router router{diagnostics::RouterSettings{}, sinks};
    world_runtime::SystemFailures told{{"test", "failed"}, {"test", "runs_again"}, "a handler failed"};

    explicit Greedy(std::string mod = "fan/greedy", std::uint64_t steps = kSteps)
        : fuel(std::make_shared<SharedFuel>(steps, 3)) {
        part.add(std::move(mod), fuel);
        schema::RegistryBuilder builder;
        builder.add(schema::ComponentDescriptor{
            .id = kCountId, .name = "test.count", .size = 4, .alignment = 4, .plainData = true, .operations = {}});
        registry = *builder.freeze();
        world = std::make_unique<world::World>(registry);
        auto program = kest::Program::compile(
            std::array{kest::SourceFile{.path = "greedy.kest", .text = std::string{kProgram}}}, {});
        constexpr std::array<world_kest::KestColumn, 1> kCounts = {
            world_kest::KestColumn{.component = kCountId, .element = "Count", .access = world::Access::Write}};
        const std::array<world_kest::KestSystemDeclaration, 3> kHandlers = {
            world_kest::KestSystemDeclaration{.identity = "greedy.a_count", .entry = "count", .columns = kCounts},
            world_kest::KestSystemDeclaration{.identity = "greedy.b_spin", .entry = "spin", .columns = kCounts},
            world_kest::KestSystemDeclaration{.identity = "greedy.c_late", .entry = "count", .columns = kCounts}};
        auto made = KestSystems::create({.program = *program,
                                         .limits = {.heapBytes = 1U << 16U, .fuelPerCall = kSteps},
                                         .sharedFuel = fuel,
                                         .trust = kest::Trust::Untrusted,
                                         .systems = kHandlers});
        RAWFRAME_EXPECT(made.has_value());
        systems = std::move(*made);
        std::vector<world::SystemDeclaration> declarations;
        RAWFRAME_EXPECT(systems->declareSystems(*registry, declarations).has_value());
        schedule.emplace(*world::Schedule::compile(declarations, *registry));
    }

    void fill() {
        std::uint32_t none = 0;
        RAWFRAME_EXPECT(world->insertErased(*world->create(), *registry->find(kCountId), &none).has_value());
    }

    void run(int ticks) {
        for (int each = 0; each < ticks; ++each) {
            auto report = schedule->runTick(*world, tick, *world::TickRate::of(60));
            RAWFRAME_EXPECT(report.has_value());
            if (report.has_value()) {
                diagnostics::Emitter emitter = router.emitter();
                told.report(*report, report->tick.value, *world::TickRate::of(60), emitter);
            }
            if (report.has_value() && !report->failures.empty()) {
                RAWFRAME_EXPECT(report->failures.size() == 2 &&
                                report->failures[1].error.code() ==
                                    world_kest::code(world_kest::WorldKestError::SharedFuelExhausted));
                // Each says what the mod had.
                for (const auto& failure : report->failures) {
                    const auto kContext = failure.error.context();
                    RAWFRAME_EXPECT(std::ranges::any_of(kContext, [](const result::ContextField& field) {
                        return field.key == "mod_steps_a_tick" && field.value == std::to_string(kSteps);
                    }));
                }
                ++spent;
            }
        }
    }

    [[nodiscard]] static world_snapshot::SnapshotProjection projection() {
        world_snapshot::SnapshotProjection made;
        made.components.push_back(
            {.id = kCountId, .size = 4, .fields = {{.offset = 0, .kind = world_snapshot::FieldKind::U32}}});
        return made;
    }
    [[nodiscard]] std::vector<std::byte> capture() {
        world_snapshot::StatePart* const kPart = &part;
        auto made = world_snapshot::capture(*world,
                                            projection(),
                                            {.tick = tick,
                                             .rate = *world::TickRate::of(60),
                                             .identity = {},
                                             .limits = {},
                                             .parts = std::span{&kPart, 1}});
        RAWFRAME_EXPECT(made.has_value());
        return made.has_value() ? std::move(*made) : std::vector<std::byte>{};
    }
    /// How many parts were left aside.
    std::size_t restore(std::span<const std::byte> taken) {
        world_snapshot::StatePart* const kPart = &part;
        const auto kFacts = world_snapshot::restore(taken, projection(), {}, {}, *world, std::span{&kPart, 1});
        RAWFRAME_EXPECT(kFacts.has_value());
        tick = kFacts.has_value() ? kFacts->tick : world::TickIndex{};
        return kFacts.has_value() ? kFacts->leftAside.size() : 0;
    }
};

/// Whether `bytes` are taken as the state of one mod, or refused.
result::Result<bool> taken(std::span<const std::byte> bytes, const world::World& world) {
    ModFuelPart part;
    part.add("a", std::make_shared<SharedFuel>(kSteps, 3));
    world_snapshot::PartReader reader{bytes, {}};
    return part.restorePart(world, reader);
}

} // namespace

RAWFRAME_TEST(AModsCallsShareTheStepsOfATick) {
    // Kept to what is left of the tick, and refused once nothing is.
    SharedFuel fuel{1'000};
    RAWFRAME_EXPECT(fuel.left(7) == 1'000);
    fuel.take(400);
    RAWFRAME_EXPECT(fuel.left(7) == 600);
    fuel.take(5'000);
    RAWFRAME_EXPECT(fuel.left(7) == 0 && fuel.left(8) == 1'000);
    // Put aside after two spent ticks in a row: one with steps left, or one
    // in which nothing was asked for, starts the row anew.
    SharedFuel greedy{1'000, 2};
    for (const std::uint64_t kTick : {1U, 3U, 4U, 5U}) {
        RAWFRAME_EXPECT(greedy.left(kTick) == 1'000);
        greedy.take(kTick == 4 ? 999 : 1'000);
    }
    RAWFRAME_EXPECT(greedy.left(6) == 1'000 && !greedy.aside());
    greedy.take(1'000);
    RAWFRAME_EXPECT(greedy.left(7) == 0 && greedy.aside() && greedy.left(100) == 0);
}

RAWFRAME_TEST(WhatIsCopiedForAModIsPaidInItsSteps) {
    // The first handler touches one value of 256 KiB that it may write, and
    // those are copied for it: 128 steps, one for the call and one for the lend.
    constexpr std::uint64_t kCopying = (std::uint64_t{65536} * 4 / world_kest::kCopiedBytesAStep) + 2;
    for (const bool kEnough : {false, true}) {
        Greedy mod{"fan/greedy", kCopying + (kEnough ? 100 : 0)};
        for (int each = 0; each < 65536; ++each) {
            mod.fill();
        }
        auto report = mod.schedule->runTick(*mod.world, mod.tick, *world::TickRate::of(60));
        RAWFRAME_EXPECT(report.has_value() && report->failures.size() == (kEnough ? 2U : 3U));
    }
}

RAWFRAME_TEST(AModThatSpendsTickAfterTickIsPutAside) {
    Greedy first;
    first.fill();
    first.run(2);
    const std::vector<std::byte> kTaken = first.capture();
    first.run(4);
    // Three ticks in which it counted and then never ended, and none after
    // them.
    RAWFRAME_EXPECT(first.spent == 3 && first.fuel->aside());
    std::vector<std::string> told;
    for (int round = 0; round < 2; ++round) {
        first.part.tellAside([&told](std::string_view mod, std::uint32_t ticks) {
            told.push_back(std::string{mod} + " " + std::to_string(ticks));
        });
    }
    RAWFRAME_EXPECT(told == std::vector<std::string>{"fan/greedy 3"});

    // Restored in the middle of the row, it is put aside in the same tick.
    Greedy second;
    RAWFRAME_EXPECT(second.restore(kTaken) == 0 && second.capture() == kTaken);
    second.run(4);
    RAWFRAME_EXPECT(second.spent == 1 && second.capture() == first.capture());
    // Two seconds on, the log has told of the two that failed and says of
    // none that it runs again.
    first.run(120);
    RAWFRAME_EXPECT(first.codes.codes == std::vector<std::string>({"failed", "failed"}));

    // Beside another mod the state is left aside, and that one starts anew.
    Greedy other{"fan/other"};
    RAWFRAME_EXPECT(other.restore(kTaken) == 1);
    other.run(4);
    RAWFRAME_EXPECT(other.spent == 3);
}

RAWFRAME_TEST(AReplacedSystemRunsAgainOnceItsModIsPutAside) {
    schema::RegistryBuilder builder;
    builder.add(schema::ComponentDescriptor{
        .id = kCountId, .name = "test.count", .size = 4, .alignment = 4, .plainData = true, .operations = {}});
    const auto kRegistry = *builder.freeze();
    world::World world{kRegistry};
    auto program =
        kest::Program::compile(std::array{kest::SourceFile{.path = "greedy.kest", .text = std::string{kProgram}}}, {});
    constexpr std::array<world_kest::KestColumn, 1> kCounts = {
        world_kest::KestColumn{.component = kCountId, .element = "Count", .access = world::Access::Write}};
    const auto kMade = [&](std::string_view entry, std::shared_ptr<SharedFuel> fuel, bool replaces) {
        const std::array<world_kest::KestSystemDeclaration, 1> kSystem = {world_kest::KestSystemDeclaration{
            .identity = "game.count", .entry = entry, .columns = kCounts, .replaces = replaces}};
        return std::move(*KestSystems::create({.program = *program,
                                               .limits = {.heapBytes = 1U << 16U, .fuelPerCall = kSteps},
                                               .sharedFuel = std::move(fuel),
                                               .systems = kSystem}));
    };
    const std::unique_ptr<KestSystems> kMod = kMade("spin", std::make_shared<SharedFuel>(kSteps, 3), true);
    const std::unique_ptr<KestSystems> kGame = kMade("count", nullptr, false);
    kGame->replacedBy("game.count", *kMod);
    std::vector<world::SystemDeclaration> declarations;
    RAWFRAME_EXPECT(kMod->declareSystems(*kRegistry, declarations).has_value() && declarations.empty());
    RAWFRAME_EXPECT(kGame->declareSystems(*kRegistry, declarations).has_value() && declarations.size() == 1);
    auto schedule = world::Schedule::compile(declarations, *kRegistry);
    const world::EntityHandle kEntity = *world.create();
    std::uint32_t none = 0;
    const schema::ComponentRuntimeId kCount = *kRegistry->find(kCountId);
    RAWFRAME_EXPECT(world.insertErased(kEntity, kCount, &none).has_value());
    world::TickIndex tick;
    std::size_t failures = 0;
    for (int each = 0; each < 5; ++each) {
        const auto kReport = schedule->runTick(world, tick, *world::TickRate::of(60));
        failures += kReport.has_value() ? kReport->failures.size() : 0;
    }
    // Three ticks in which the mod never ended, and two of the game's own.
    std::uint32_t counted = 0;
    std::memcpy(&counted, world.getErased(kEntity, kCount), sizeof counted);
    RAWFRAME_EXPECT(failures == 3 && counted == 2);
}

RAWFRAME_TEST(ACheckpointsFuelIsReadAsUntrusted) {
    const Greedy kGreedy;
    const world_snapshot::PartWriter::Places kPlaces;
    const auto kWritten =
        [&kPlaces](std::uint32_t version, std::string_view name, std::uint8_t flags, std::uint32_t row) {
            world_snapshot::PartWriter writer{kPlaces};
            writer.u32(version);
            writer.u32(1);
            writer.u32(static_cast<std::uint32_t>(name.size()));
            writer.bytes(std::as_bytes(std::span{name}));
            writer.u8(flags);
            writer.u32(row);
            writer.u64(0);
            return std::move(writer.data());
        };
    const std::vector<std::byte> kWhole = kWritten(1, "a", 7, 3);
    const auto kTaken = [&kGreedy](std::span<const std::byte> bytes) {
        return taken(bytes, *kGreedy.world);
    };
    RAWFRAME_EXPECT(kTaken(kWhole).value_or(false));
    // Another version, and another mod.
    RAWFRAME_EXPECT(!kTaken(kWritten(2, "a", 7, 3)).value_or(true) && !kTaken(kWritten(1, "b", 7, 3)).value_or(true));
    // Cut short anywhere, too long, and in a state no mod can be in.
    for (std::size_t length = 0; length < kWhole.size(); ++length) {
        RAWFRAME_EXPECT(!kTaken(std::span{kWhole}.first(length)).has_value());
    }
    std::vector<std::byte> longer = kWhole;
    longer.push_back({});
    RAWFRAME_EXPECT(!kTaken(longer).has_value() && !kTaken(kWritten(1, "a", 8, 0)).has_value() &&
                    !kTaken(kWritten(1, "a", 4, 0)).has_value() && !kTaken(kWritten(1, "a", 0, 1)).has_value());
}
