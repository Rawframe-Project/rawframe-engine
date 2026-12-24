#pragma once

// What the game tests share: a composition of the game and the World
// runtime, a participant that finds the simulation the game was loaded
// into and one that finds its presentation plan, a game played tick by tick on a manual clock, reading and writing
// its components, the test games held as a host holds files, and small file
// helpers.

#include "../src/presentation.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/execution/time.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/files.h"
#include "rawframe/test/test.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world_kest/registrar.h"
#include "rawframe/world_replication/plan.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_runtime/simulation.h"

#include <array>
#include <cstdint>
#include <cstdio>
#if defined(_WIN32)
#include <filesystem>
#endif
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::game_test {

inline const std::array<composition::RegistrarEntry, 2> kRegistrars = {
    composition::RegistrarEntry{"world_kest", &world_kest::registerParticipants, world_kest::kScopes},
    composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
};

/// The simulation the game was loaded into, found through a participant of
/// the test's own.
inline world_runtime::Simulation* simulation = nullptr;

inline result::Result<composition::ParticipantOwner> makeWatcher(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(simulation, context.capability(world_runtime::kSimulation));
    struct Watcher final : composition::Participant {};
    return composition::ParticipantOwner{new Watcher{}};
}

inline constexpr std::string_view kNeeds[] = {world_runtime::kSimulation.name};

inline void registerWatcher(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.watcher",
        .factory = &makeWatcher,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

/// The loaded game's presentation plan, found as the simulation is, for a
/// test that presents its World as a client would.
inline world_kest::PresentationPlan* presentationPlan = nullptr;

inline result::Result<composition::ParticipantOwner>
makePlanWatcher(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(presentationPlan, context.capability(world_kest::kPresentationPlan));
    struct Watcher final : composition::Participant {};
    return composition::ParticipantOwner{new Watcher{}};
}

inline constexpr std::string_view kPlanNeeds[] = {world_kest::kPresentationPlan.name};

inline void registerPlanWatcher(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.plan_watcher",
        .factory = &makePlanWatcher,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kPlanNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

/// The loaded game's replication plan, found as the simulation is, for a
/// test that reads what a server would be handed.
inline const world_replication::ReplicationPlan* replicationPlan = nullptr;

inline result::Result<composition::ParticipantOwner>
makeReplicationWatcher(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(replicationPlan, context.capability(world_replication::kReplicationPlan));
    struct Watcher final : composition::Participant {};
    return composition::ParticipantOwner{new Watcher{}};
}

inline constexpr std::string_view kReplicationNeeds[] = {world_replication::kReplicationPlan.name};

inline void registerReplicationWatcher(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.replication_watcher",
        .factory = &makeReplicationWatcher,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kReplicationNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

inline const std::array<composition::RegistrarEntry, 3> kWatched = {
    kRegistrars[0], kRegistrars[1], composition::RegistrarEntry{"test", &registerWatcher, world_runtime::kScopes}};

inline std::vector<std::pair<float, float>> positions() {
    world::World& world = *simulation->world();
    const auto kId = world.registry().find(schema::ComponentTypeId::fromText("0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1"));
    const std::array<world::ColumnTerm, 1> kTerms = {world::ColumnTerm{*kId, world::Access::Read}};
    auto query = world::ColumnQuery::resolve(kTerms, world.registry());
    std::vector<std::pair<float, float>> found;
    query->forEachChunk(world, [&found](const world::ColumnChunk& chunk) {
        const auto* values = reinterpret_cast<const float*>(chunk.columns[0]);
        for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
            found.emplace_back(values[row * 2], values[(row * 2) + 1]);
        }
    });
    return found;
}

/// Every entity with component `id`, in World order.
inline std::vector<world::EntityHandle> holding(world::World& world, schema::ComponentTypeId id) {
    const std::array<world::ColumnTerm, 1> kTerms = {
        world::ColumnTerm{*world.registry().find(id), world::Access::Read}};
    auto query = world::ColumnQuery::resolve(kTerms, world.registry());
    std::vector<world::EntityHandle> found;
    query->forEachChunk(world, [&found](const world::ColumnChunk& chunk) {
        found.insert(found.end(), chunk.entities.begin(), chunk.entities.end());
    });
    return found;
}

/// An entity's component `id`, as the program lays it out, or none.
template <typename T> T* valueOf(world::World& world, world::EntityHandle entity, schema::ComponentTypeId id) {
    return static_cast<T*>(world.writeErased(entity, *world.registry().find(id)));
}

template <typename T> void put(world::World& world, world::EntityHandle entity, schema::ComponentTypeId id, T value) {
    RAWFRAME_EXPECT(world.insertErased(entity, *world.registry().find(id), &value).has_value());
}

/// A game composed with `registrars` and `configuration` and started,
/// reading `files` where given, ticked at 60 Hz on a manual clock.
class PlayedGame {
public:
    PlayedGame(std::span<const composition::RegistrarEntry> registrars,
               const std::string& configuration,
               const composition::HeldFiles* files = nullptr) {
        std::vector<composition::Problem> problems;
        auto plan = composition::compose(
            composition::CompositionRequest{.registrars = registrars,
                                            .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
            problems);
        auto parsed = composition::Configuration::parse(configuration);
        if (!plan.has_value() || !parsed.has_value()) {
            return;
        }
        plan_.emplace(std::move(*plan));
        configuration_.emplace(std::move(*parsed));
        composition_.emplace(*plan_,
                             composition::HostServices{.clock = &clock_,
                                                       .scope = &root_,
                                                       .cpu = &test::cpuExecutor(),
                                                       .blockingIo = &test::blockingIoExecutor(),
                                                       .configuration = &*configuration_,
                                                       .files = files});
        started_ = composition_->start().has_value();
    }

    PlayedGame(const PlayedGame&) = delete;
    PlayedGame& operator=(const PlayedGame&) = delete;

    ~PlayedGame() {
        if (started_) {
            composition_->stop();
        }
        simulation = nullptr;
    }

    [[nodiscard]] bool started() const noexcept {
        return started_;
    }

    void run(std::uint64_t ticks) {
        for (std::uint64_t tick = 0; tick < ticks; ++tick) {
            clock_.advance(execution::MonotonicDuration{16'666'667});
            composition_->runHostPhase(composition::HostPhase::RunWorlds,
                                       composition::HostFrame{.iteration = iteration_++, .now = clock_.now()});
        }
    }

    /// What a host does between frames, a checkpoint's writing among it.
    void maintain() {
        composition_->runHostPhase(composition::HostPhase::Maintenance,
                                   composition::HostFrame{.iteration = iteration_, .now = clock_.now()});
    }

private:
    std::optional<composition::Plan> plan_;
    std::optional<composition::Configuration> configuration_;
    execution::ManualClock clock_;
    execution::CancellationScope root_{clock_};
    std::optional<composition::Composition> composition_;
    std::uint64_t iteration_ = 0;
    bool started_ = false;
};

/// The test games' files, held under `game/` as a host holds what it
/// fetched, so that a game is played where there are no files.
inline const composition::HeldFiles& heldGames() {
    static const composition::HeldFiles kHeld = [] {
        std::vector<composition::HeldFiles::File> files;
        for (const std::string& path : test::filesUnder(RAWFRAME_WORLD_KEST_GAMES, "")) {
            const std::string kText = test::readFile(RAWFRAME_WORLD_KEST_GAMES + path);
            const auto kBytes = std::as_bytes(std::span{kText.data(), kText.size()});
            files.emplace_back("game/" + path, std::vector<std::byte>{kBytes.begin(), kBytes.end()});
        }
        return *composition::HeldFiles::of(std::move(files));
    }();
    return kHeld;
}

inline void writeText(const std::string& path, std::string_view text) {
    if (std::FILE* file = std::fopen(path.c_str(), "wb")) {
        std::fwrite(text.data(), 1, text.size(), file);
        std::fclose(file);
    }
}

inline std::string readText(const std::string& path) {
    std::string text;
    if (std::FILE* file = std::fopen(path.c_str(), "rb")) {
        char chunk[4096];
        std::size_t got = 0;
        while ((got = std::fread(chunk, 1, sizeof chunk, file)) != 0) {
            text.append(chunk, got);
        }
        std::fclose(file);
    }
    return text;
}

#if defined(_WIN32)
// A path is text only on POSIX; Windows' is wide.
inline void writeText(const std::filesystem::path& path, std::string_view text) {
    writeText(path.string(), text);
}

inline std::string readText(const std::filesystem::path& path) {
    return readText(path.string());
}
#endif

} // namespace rawframe::game_test
