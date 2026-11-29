// The game Studio edits, run in Studio's own process: its set composed and
// started within the stop budget Studio gives it, run in every phase, and
// stopped whole; one that cannot be composed or started refused, saying why.

#include "../src/edited_game.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/time.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;

namespace {

/// The edited game, found through a participant of the test's own.
studio::EditedGame* edited = nullptr;

constexpr std::string_view kNeeds[] = {studio::kEditedGame.name};

result::Result<composition::ParticipantOwner> makeFinder(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(edited, context.capability(studio::kEditedGame));
    struct Finder final : composition::Participant {};
    return composition::ParticipantOwner{new Finder{}};
}

void registerFinder(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.edited_game_finder",
        .factory = &makeFinder,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

constexpr std::uint8_t kWorld = composition::scopeBit(composition::LifetimeScope::World);

const std::array<composition::RegistrarEntry, 2> kRegistrars = {
    composition::RegistrarEntry{"studio", &studio::registerEditedGame, kWorld},
    composition::RegistrarEntry{"test", &registerFinder, kWorld},
};

void iterate(composition::Composition& composition, std::uint64_t iteration, execution::MonotonicInstant now) {
    for (std::size_t phase = 0; phase < composition::kHostPhaseCount; ++phase) {
        composition.runHostPhase(static_cast<composition::HostPhase>(phase),
                                 composition::HostFrame{.iteration = iteration, .now = now});
    }
}

void said(const result::Status& status) {
    if (!status.has_value()) {
        std::fprintf(stderr,
                     "said: %.*s\n",
                     static_cast<int>(status.error().description().size()),
                     status.error().description().data());
    }
}

} // namespace

RAWFRAME_TEST(AnEditedGameRunsInStudiosProcessUntilItIsClosed) {
    // Within Studio's own budget for it beside its shell's: its set's
    // stops together fit inside it.
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromMilliseconds(6000)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value());
    for (const composition::Problem& kProblem : problems) {
        std::fprintf(stderr, "problem: %s: %s\n", kProblem.subject.c_str(), kProblem.detail.c_str());
    }
    const auto kConfiguration = composition::Configuration::parse("");
    RAWFRAME_EXPECT(kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    const result::Status kStarted = composition.start();
    said(kStarted);
    RAWFRAME_EXPECT(kStarted.has_value() && edited != nullptr);
    if (!kStarted.has_value() || edited == nullptr) {
        return;
    }
    RAWFRAME_EXPECT(!edited->running());
    // A game from its sources, edited: composed, started and run in every
    // phase as Studio's own iterations run.
    const std::filesystem::path kRunners = std::filesystem::path{RAWFRAME_SAMPLE_GAMES} / "runners" / "runners.game";
    const result::Status kOpened = edited->open(studio::EditedGameSettings{.game = kRunners});
    said(kOpened);
    RAWFRAME_EXPECT(kOpened.has_value() && edited->running());
    for (std::uint64_t iteration = 0; iteration < 10; ++iteration) {
        clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
        iterate(composition, iteration, clock.now());
    }
    RAWFRAME_EXPECT(edited->running());
    // Closed, it has stopped whole.
    edited->close();
    RAWFRAME_EXPECT(!edited->running());
    // One whose settings are not settings is refused, and none runs.
    const result::Status kRefused =
        edited->open(studio::EditedGameSettings{.game = kRunners, .settings = "not a setting\n"});
    RAWFRAME_EXPECT(!kRefused.has_value() && !edited->running());
    composition.stop();
}
