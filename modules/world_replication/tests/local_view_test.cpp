#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/time.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/test.h"
#include "rawframe/world_replication/client_worlds.h"
#include "rawframe/world_replication/registrar.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_runtime/simulation.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

using namespace rawframe;

namespace {

/// What the test's own participant was lent: the client worlds and the
/// simulation they show.
world_replication::ClientWorlds* shown = nullptr;
world_runtime::Simulation* simulated = nullptr;

constexpr std::string_view kNeeds[] = {world_replication::kClientWorlds.name, world_runtime::kSimulation.name};

result::Result<composition::ParticipantOwner> makeReader(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(shown, context.capability(world_replication::kClientWorlds));
    RAWFRAME_TRY_ASSIGN(simulated, context.capability(world_runtime::kSimulation));
    struct Reader final : composition::Participant {};
    return composition::ParticipantOwner{new Reader{}};
}

void registerReader(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.reader",
        .factory = &makeReader,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 3> kRegistrars = {
    composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
    composition::RegistrarEntry{"local_view", &world_replication::registerLocalView, world_replication::kScopes},
    composition::RegistrarEntry{"test", &registerReader, world_runtime::kScopes},
};

} // namespace

RAWFRAME_TEST(ALocalViewShowsTheWorldWhereItIsKept) {
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value());
    const auto kConfiguration = composition::Configuration::parse("world.tick_rate = 10\nworld.edited = true\n");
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
    RAWFRAME_EXPECT(composition.start().has_value());
    RAWFRAME_EXPECT(shown != nullptr && simulated != nullptr);
    if (shown == nullptr || simulated == nullptr) {
        return;
    }
    // One client, the World itself, with no player and none of the
    // process's own.
    RAWFRAME_EXPECT(shown->clientCount() == 1);
    RAWFRAME_EXPECT(shown->localPlayers() == 1);
    RAWFRAME_EXPECT(!shown->playerClient().has_value());
    const world_replication::ClientView kView = shown->client(0);
    RAWFRAME_EXPECT(kView.world != nullptr && kView.world == simulated->world());
    RAWFRAME_EXPECT(kView.owned.isNull());
    // Shown at the tick it runs next, over its rate.
    for (std::uint64_t iteration = 0; iteration < 2; ++iteration) {
        clock.advance(execution::MonotonicDuration::fromMilliseconds(300));
        for (std::size_t phase = 0; phase < composition::kHostPhaseCount; ++phase) {
            composition.runHostPhase(static_cast<composition::HostPhase>(phase),
                                     composition::HostFrame{.iteration = iteration, .now = clock.now()});
        }
    }
    const world_replication::ClientView kLater = shown->client(0);
    RAWFRAME_EXPECT(kLater.seconds.has_value() &&
                    *kLater.seconds == static_cast<double>(simulated->tick().value) / 10.0);
    RAWFRAME_EXPECT(simulated->tick().value > 0);
    RAWFRAME_EXPECT(kLater.tick == simulated->tick().value &&
                    kLater.moment == static_cast<double>(simulated->tick().value));
    // No client past the one.
    RAWFRAME_EXPECT(shown->client(1).world == nullptr);
    composition.stop();
    shown = nullptr;
    simulated = nullptr;
}

RAWFRAME_TEST(ALocalViewOfAPlayedGameIsRefused) {
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
        problems);
    // Not an editor's World: it runs a game, which a server decides.
    const auto kConfiguration = composition::Configuration::parse("world.tick_rate = 10\n");
    RAWFRAME_EXPECT(kPlan.has_value() && kConfiguration.has_value());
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
    RAWFRAME_EXPECT(!kStarted.has_value());
    RAWFRAME_EXPECT(shown == nullptr);
    composition.stop();
    shown = nullptr;
    simulated = nullptr;
}
