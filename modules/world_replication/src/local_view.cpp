#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/world_replication/client_worlds.h"
#include "rawframe/world_replication/errors.h"
#include "rawframe/world_replication/registrar.h"
#include "rawframe/world_runtime/simulation.h"

#include <memory>
#include <string_view>

namespace rawframe::world_replication {

namespace {

constexpr std::string_view kLocalNeeds[] = {world_runtime::kSimulation.name};
constexpr std::string_view kLocalProvides[] = {kClientWorlds.name};

/// The process's own World lent as the one client's, with no player: an
/// editor's World, drawn where it is kept instead of through a server and a
/// replica. Nothing is replicated, so nothing a client sends reaches it, and
/// it is never a played game's.
class LocalView final : public composition::Participant, public ClientWorlds {
public:
    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kClientWorlds.name) {
            return composition::provideAs<ClientWorlds>(*this);
        }
        return {};
    }

    result::Status load(composition::ParticipantContext& context) {
        // Shown where it is kept only while it is edited: a World that runs
        // a game is the server's, and a client sees it through replication.
        RAWFRAME_TRY_ASSIGN(const bool kEdited, context.configuration().truth("world.edited", false));
        if (!kEdited) {
            return result::fail(result::ErrorClass::FailedPrecondition,
                                kReplicationDomain,
                                code(ReplicationError::NotEdited),
                                "a local view shows an editor's World alone (world.edited = true)");
        }
        RAWFRAME_TRY_ASSIGN(simulation_, context.capability(world_runtime::kSimulation));
        return {};
    }

    [[nodiscard]] std::size_t clientCount() const noexcept override {
        return 1;
    }

    /// The World as it stands, shown at the tick it is to run next.
    [[nodiscard]] ClientView client(std::size_t index) const noexcept override {
        world::World* world = simulation_ != nullptr ? simulation_->world() : nullptr;
        if (index != 0 || world == nullptr) {
            return {};
        }
        const world::TickRate kRate = simulation_->rate();
        return ClientView{.world = world,
                          .seconds = static_cast<double>(simulation_->tick().value) *
                                     static_cast<double>(kRate.seconds) / static_cast<double>(kRate.ticks),
                          .moment = static_cast<double>(simulation_->tick().value),
                          .tick = simulation_->tick().value};
    }

private:
    world_runtime::Simulation* simulation_ = nullptr;
};

result::Result<composition::ParticipantOwner> makeLocalView(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<LocalView>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerLocalView(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.replication.local_view",
        .factory = &makeLocalView,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kLocalProvides,
        .requiredCapabilities = kLocalNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "replication.local_view",
        .budgetOwner = "network",
    });
}

} // namespace rawframe::world_replication
