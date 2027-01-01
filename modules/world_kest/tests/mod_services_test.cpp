// Service points: a game's program asks `Mods.<point>` and gets what
// the mod's provider left in the value it was lent, or the value it asked
// about when no mod provides it or the provider fails.

#include "../src/mod_services.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/test/test.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/kest_systems.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace rawframe;
using namespace rawframe::world_kest;

namespace {

constexpr std::string_view kGame = "program game.kest\n"
                                   "component 3d8b6f21-7c4e-4a95-b0d3-e6f1a2c95b78 test.penalty Penalty\n"
                                   "modapi test 1\nextension penalty service test.penalty exclusive\n"
                                   "extension before service test.penalty exclusive\n";

constexpr std::string_view kGameProgram = R"(module game

struct Penalty {
    taken: i32
}

extern fn Mods.penalty(value: Penalty) -> Penalty
extern fn Mods.before(value: Penalty) -> Penalty

fn ask(taken: i32) -> i32 {
    let before = Mods.before(Penalty(taken))
    return Mods.penalty(Penalty(taken)).taken
}
)";

constexpr std::string_view kModProgram = R"(module mod

struct Penalty {
    taken: i32
}

fn double(values: [Penalty]) {
    values[0].taken = values[0].taken * 2
}

fn spin(values: [Penalty]) {
    values[0].taken = 99
    while true {
    }
}

fn stray(values: [Penalty]) {
    values[0].taken = 99
    values[3].taken = 1
}

fn choosy(values: [Penalty]) {
    if values[0].taken < 0 {
        values[3].taken = 1
    }
}
)";

std::shared_ptr<const kest::Program> compiled(std::string_view path, std::string_view text) {
    const std::array<kest::SourceFile, 1> kFiles = {
        kest::SourceFile{.path = std::string{path}, .text = std::string{text}}};
    auto program = kest::Program::compile(kFiles, {});
    RAWFRAME_EXPECT(program.has_value());
    return program.has_value() ? *program : nullptr;
}

/// What the game's program is answered for `taken` with `provider` of the
/// mod's program providing the penalty, or none for an empty name; and with
/// `before` providing what the program asks just before it.
struct Asked {
    std::int64_t answer = 0;
    std::uint64_t failures = 0;
    /// What the log then says, a line for each record.
    std::string said;
};

/// Each record's code, and the system it names.
struct Said final : diagnostics::Sink {
    std::string lines;
    void accept(const diagnostics::Record& record) noexcept override {
        lines += record.identity.code;
        for (const diagnostics::Field& field : record.fields) {
            if (field.key.text == "system") {
                lines += " " + std::string{field.value.text};
            }
        }
        lines += "\n";
    }
};

/// Asked once in each of `ticks`, or in every `every`th; the mod is put aside
/// after two spent ones. The first tick asks for `first` where that is given.
Asked ask(std::string_view provider,
          std::int64_t taken,
          std::string_view before = {},
          std::uint64_t ticks = 1,
          std::uint64_t every = 1,
          std::optional<std::int64_t> first = {}) {
    const auto kGameDescription = parseGame(kGame);
    RAWFRAME_EXPECT(kGameDescription.has_value());
    if (!kGameDescription.has_value()) {
        return {};
    }
    const std::array<std::size_t, 1> kSizes = {sizeof(std::int32_t)};
    ModServices services{*kGameDescription, kSizes};
    std::vector<std::unique_ptr<KestSystems>> machines;
    std::vector<GameModProgram> programs;
    if (!provider.empty()) {
        auto mod = KestSystems::create(KestSystemsSettings{.program = compiled("mod.kest", kModProgram),
                                                           .doors = {},
                                                           .components = {},
                                                           .prefabs = {},
                                                           .limits = {.heapBytes = 1U << 16U, .fuelPerCall = 10'000},
                                                           .sharedFuel = std::make_shared<SharedFuel>(10'000, 2),
                                                           .trust = kest::Trust::Untrusted,
                                                           .systems = {}});
        RAWFRAME_EXPECT(mod.has_value());
        if (!mod.has_value()) {
            return {};
        }
        machines.push_back(std::move(*mod));
        programs.push_back(GameModProgram{.mod = "fan/penalty",
                                          .entry = "mod.kest",
                                          .files = {},
                                          .handlers = {},
                                          .providers = {{.point = "penalty", .function = std::string{provider}}}});
        if (!before.empty()) {
            programs[0].providers.push_back({.point = "before", .function = std::string{before}});
        }
    }
    RAWFRAME_EXPECT(services.bind(programs, machines).has_value());
    kest::DoorTable doors;
    RAWFRAME_EXPECT(services.addDoors(doors).has_value());
    auto machine = kest::Machine::start(compiled("game.kest", kGameProgram),
                                        doors,
                                        kest::Trust::Trusted,
                                        {.heapBytes = 1U << 16U, .fuelPerCall = 100'000});
    RAWFRAME_EXPECT(machine.has_value());
    if (!machine.has_value()) {
        return {};
    }
    const auto kEntry = (*machine)->entry("ask");
    RAWFRAME_EXPECT(kEntry.has_value());
    if (!kEntry.has_value()) {
        return {};
    }
    std::vector<kest::Value> frame(std::max<std::size_t>(kEntry->frameSlots, 1), kest::Value{.integer = 0});
    Said said;
    diagnostics::Sink* const kSinks[] = {&said};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    diagnostics::Emitter emitter = router.emitter();
    world::World world{*schema::RegistryBuilder{}.freeze()};
    world::CommandBuffer commands;
    for (std::uint64_t tick = 0; tick < ticks; ++tick) {
        world::SystemContext context{.world = world,
                                     .commands = commands,
                                     .tick = world::TickIndex{tick},
                                     .rate = *world::TickRate::of(60),
                                     .emitter = emitter,
                                     .system = "game.ask",
                                     .declaredStreams = {}};
        services.begin(context);
        if (tick % every == 0) {
            frame[0].integer = tick == 0 ? first.value_or(taken) : taken;
            RAWFRAME_EXPECT((*machine)->call(*kEntry, frame).hasValue());
        }
        // Told once.
        services.tellFailures(emitter);
        services.tellFailures(emitter);
    }
    return Asked{.answer = frame[0].integer, .failures = services.failures(), .said = std::move(said.lines)};
}

} // namespace

RAWFRAME_TEST(AProviderAnswersWhatItLeftInTheValue) {
    const Asked kAsked = ask("double", 3);
    RAWFRAME_EXPECT(kAsked.answer == 6 && kAsked.failures == 0);
}

RAWFRAME_TEST(WithoutAProviderTheValueComesBack) {
    const Asked kAsked = ask("", 3);
    RAWFRAME_EXPECT(kAsked.answer == 3 && kAsked.failures == 0);
}

RAWFRAME_TEST(ProvidersShareTheStepsOfATick) {
    // A provider that loops spends them all, and the one asked after it in the
    // same tick is not run.
    const Asked kAfterOne = ask("double", 3, "double");
    RAWFRAME_EXPECT(kAfterOne.answer == 6 && kAfterOne.failures == 0 && kAfterOne.said.empty());
    const Asked kAfterLoop = ask("double", 3, "spin");
    RAWFRAME_EXPECT(kAfterLoop.answer == 3 && kAfterLoop.failures == 2);
    RAWFRAME_EXPECT(kAfterLoop.said == "mod_service_failed fan/penalty/penalty/double\n"
                                       "mod_service_failed fan/penalty/before/spin\n");
}

RAWFRAME_TEST(AServiceOfAModPutAsideIsNotSaidToRunAgain) {
    const Asked kAsked = ask("spin", 3, {}, 120);
    RAWFRAME_EXPECT(kAsked.answer == 3 && kAsked.failures == 2);
    RAWFRAME_EXPECT(kAsked.said == "mod_service_failed fan/penalty/penalty/spin\n");
}

RAWFRAME_TEST(AServiceRunsAgainOnceItAnswered) {
    // Asked every second and a half: between two calls nobody knows.
    const Asked kFails = ask("choosy", -1, {}, 200, 90);
    RAWFRAME_EXPECT(kFails.failures == 3 && kFails.said == "mod_service_failed fan/penalty/penalty/choosy\n");
    const Asked kAnswers = ask("choosy", 3, {}, 200, 90, -1);
    RAWFRAME_EXPECT(kAnswers.failures == 1 && kAnswers.said == "mod_service_failed fan/penalty/penalty/choosy\n"
                                                               "mod_service_runs_again fan/penalty/penalty/choosy\n");
}

RAWFRAME_TEST(AFailingProviderChangesNothing) {
    // One that never ends runs out of fuel; one that strays past its value
    // is refused. Either way, what it wrote before failing is not the
    // answer.
    for (const std::string_view kProvider : {"spin", "stray"}) {
        const Asked kAsked = ask(kProvider, 3);
        RAWFRAME_EXPECT(kAsked.answer == 3 && kAsked.failures == 1);
    }
}
