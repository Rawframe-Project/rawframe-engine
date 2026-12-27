// A game's own admission rule: what it answers reaches the client as the
// reason, a rule that fails or answers out of turn refuses as unavailable,
// and a rule of the wrong shape stops the game loading.

#include "game_harness.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/test.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/program_check.h"
#include "rawframe/world_replication/plan.h"

#include <algorithm>
#include <string>
#include <string_view>

using namespace rawframe;

namespace {

world_replication::ReplicationPlan* plan = nullptr;

result::Result<composition::ParticipantOwner> makeAsker(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(plan, context.capability(world_replication::kReplicationPlan));
    struct Asker final : composition::Participant {};
    return composition::ParticipantOwner{new Asker{}};
}

constexpr std::string_view kNeeds[] = {world_replication::kReplicationPlan.name};

void registerAsker(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.asker",
        .factory = &makeAsker,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 3> kAsked = {
    game_test::kRegistrars[0],
    game_test::kRegistrars[1],
    composition::RegistrarEntry{"test", &registerAsker, world_runtime::kScopes}};

std::vector<std::byte> bytes(std::string_view text) {
    std::vector<std::byte> made;
    for (const char kCharacter : text) {
        made.push_back(static_cast<std::byte>(kCharacter));
    }
    return made;
}

network::Hello hello(std::string_view session, std::string_view ticket) {
    return network::Hello{.requestedSession = bytes(session), .ticket = bytes(ticket)};
}

std::optional<network::RejectReason>
verdict(std::string_view session, std::string_view ticket, std::uint64_t from = 0) {
    const auto kRefusal = plan->admit(hello(session, ticket), from);
    return kRefusal.has_value() ? std::optional{kRefusal->reason} : std::nullopt;
}

struct Run {
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    std::optional<composition::Plan> composed;
    std::optional<composition::Configuration> configuration;
    std::optional<composition::Composition> composition;

    result::Status start(std::string_view game, diagnostics::Emitter emitter = {}) {
        std::vector<composition::Problem> problems;
        auto made = composition::compose(
            composition::CompositionRequest{.registrars = kAsked,
                                            .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
            problems);
        RAWFRAME_EXPECT(made.has_value());
        composed = std::move(*made);
        configuration = *composition::Configuration::parse("kest.game = game/" + std::string{game} + "\n");
        composition.emplace(*composed,
                            composition::HostServices{.clock = &clock,
                                                      .scope = &root,
                                                      .cpu = &test::cpuExecutor(),
                                                      .blockingIo = &test::blockingIoExecutor(),
                                                      .emitter = emitter,
                                                      .configuration = &*configuration,
                                                      .files = &game_test::heldGames()});
        return composition->start();
    }
};

} // namespace

RAWFRAME_TEST(AnAdmissionLineIsParsedAndChecked) {
    const auto kGame = world_kest::parseGame(
        "program p.kest\ncomponent 2b7d4e61-0c93-4a58-b1f2-7e9a3c5d8f04 g.s S\nreplicate g.s\nadmission admit\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->admission == "admit");
    // Twice, with nothing or too much, and without a networked game.
    RAWFRAME_EXPECT(!world_kest::parseGame("program p.kest\nadmission a\nadmission b\n").has_value());
    RAWFRAME_EXPECT(!world_kest::parseGame("program p.kest\nadmission\n").has_value());
    RAWFRAME_EXPECT(!world_kest::parseGame("program p.kest\nadmission a b\n").has_value());
    RAWFRAME_EXPECT(!world_kest::parseGame("program p.kest\nadmission a\n").has_value());
}

RAWFRAME_TEST(AGamesRuleDecidesWhoJoins) {
    class Reasons final : public diagnostics::Sink {
    public:
        void accept(const diagnostics::Record& record) noexcept override {
            for (const diagnostics::Field& field : record.fields) {
                if (record.identity.code == "admission_rule_failed" && field.key.text == "report") {
                    said.emplace_back(field.value.text);
                }
            }
        }
        std::vector<std::string> said;
    };
    Reasons reasons;
    const std::array<diagnostics::Sink*, 1> kSinks = {&reasons};
    diagnostics::Router router{diagnostics::RouterSettings{}, kSinks};
    Run run;
    const auto kStarted = run.start("gate.game", router.emitter());
    RAWFRAME_EXPECT(kStarted.has_value() && plan != nullptr);
    if (!kStarted.has_value() || plan == nullptr) {
        return;
    }
    RAWFRAME_EXPECT(verdict("solo", "pass") == std::nullopt);
    RAWFRAME_EXPECT(verdict("solo", "nope") == network::RejectReason::TicketInvalid);
    RAWFRAME_EXPECT(verdict("solo", "") == network::RejectReason::TicketInvalid);
    RAWFRAME_EXPECT(verdict("full", "pass") == network::RejectReason::Capacity);
    RAWFRAME_EXPECT(verdict("late", "pass") == network::RejectReason::Unavailable);
    // A rule that runs out of fuel, answers what it may not or calls a door
    // of its game's systems keeps the client out, and the log says why; the next hello is asked afresh.
    RAWFRAME_EXPECT(verdict("loop", "pass") == network::RejectReason::Unavailable);
    RAWFRAME_EXPECT(verdict("odd ", "pass") == network::RejectReason::Unavailable);
    RAWFRAME_EXPECT(verdict("door", "pass") == network::RejectReason::Unavailable);
    RAWFRAME_EXPECT(verdict("solo", "pass") == std::nullopt);
    RAWFRAME_EXPECT(reasons.said.size() == 3 && reasons.said[0].contains("gate.kest") &&
                    reasons.said[1].contains("does not name") &&
                    reasons.said[2].contains("the session and the ticket alone"));
    // Whoever asks again and again for a rule that spends all of its steps has
    // it asked for a twentieth of the time, and who comes a moment later is let in.
    std::size_t asked = 0;
    for (int knock = 0; knock < 1000; ++knock) {
        const std::size_t kSaid = reasons.said.size();
        RAWFRAME_EXPECT(verdict("loop", "pass") == network::RejectReason::Unavailable);
        asked += reasons.said.size() - kSaid;
    }
    RAWFRAME_EXPECT(asked > 0 && asked <= 14 && verdict("solo", "pass") == network::RejectReason::Unavailable);
    run.clock.advance(execution::MonotonicDuration::fromMilliseconds(100));
    RAWFRAME_EXPECT(verdict("solo", "pass") == std::nullopt);
    // One network has no more than its share of that, so others are let in.
    run.clock.advance(execution::MonotonicDuration::fromSeconds(1));
    for (int knock = 0; knock < 1000; ++knock) {
        RAWFRAME_EXPECT(verdict("loop", "pass", 7) == network::RejectReason::Unavailable);
    }
    RAWFRAME_EXPECT(verdict("solo", "pass", 7) == network::RejectReason::Unavailable &&
                    verdict("solo", "pass", 8) == std::nullopt);
    run.composition->stop();
    plan = nullptr;
}

RAWFRAME_TEST(ARuleOfTheWrongShapeStopsTheGameLoading) {
    Run run;
    const auto kStarted = run.start("misadmitted.game");
    RAWFRAME_EXPECT(!kStarted.has_value());
    plan = nullptr;
    // The cook asks before any server does: a rule, one of the wrong shape,
    // and one the program does not have, each of the last two by its name.
    const std::string kGames = RAWFRAME_WORLD_KEST_GAMES;
    const auto kFiles = world_kest::GameFiles::fromHeld(
        "gate.game",
        {{"gate.game", test::readFile(kGames + "gate.game")}, {"gate.kest", test::readFile(kGames + "gate.kest")}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    const auto kProgram = kFiles->compile("gate.kest");
    RAWFRAME_EXPECT(kProgram.has_value());
    if (!kProgram.has_value()) {
        return;
    }
    world_kest::GameDescription game = kFiles->description();
    RAWFRAME_EXPECT(world_kest::checkProgram(game, *kProgram).has_value());
    for (const std::string_view kRule : {"twice", "nobody"}) {
        game.admission = kRule;
        const auto kChecked = world_kest::checkProgram(game, *kProgram);
        RAWFRAME_EXPECT(!kChecked.has_value() &&
                        std::ranges::contains(kChecked.error().context(), kRule, &result::ContextField::value));
    }
}
