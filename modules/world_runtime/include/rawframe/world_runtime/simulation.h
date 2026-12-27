#pragma once

#include "rawframe/composition/participant.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/component.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/schedule.h"
#include "rawframe/world/time.h"
#include "rawframe/world/world.h"
#include "rawframe/world_snapshot/part.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rawframe::world_runtime {

/// What the World's last ticks took, for a profiler: each tick's
/// duration, oldest first, and each system's time over the same ticks.
struct TickProfile {
    /// The ticks counted, and the last one's index.
    std::uint64_t ticks = 0;
    std::uint64_t lastTick = 0;
    std::vector<std::int64_t> tickNanoseconds;
    struct SystemTime {
        std::string system;
        std::int64_t totalNanoseconds = 0;
        std::int64_t mostNanoseconds = 0;
    };
    /// In execution order.
    std::vector<SystemTime> systems;
};

/// Declares systems once the World's registry is frozen, since a system's
/// declared access names runtime component IDs. The declarations, and the
/// systems they point at, must stay valid until the World stops.
class SystemContributor {
public:
    SystemContributor() = default;
    SystemContributor(const SystemContributor&) = delete;
    SystemContributor& operator=(const SystemContributor&) = delete;
    virtual ~SystemContributor() = default;

    [[nodiscard]] virtual result::Status declareSystems(const schema::SchemaRegistry& registry,
                                                        std::vector<world::SystemDeclaration>& systems) noexcept = 0;
};

/// The World a Runtime simulates, as other participants see it. Components and
/// system contributors are added while participants are constructed; the
/// World itself exists from start.
class Simulation {
public:
    Simulation() = default;
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;
    virtual ~Simulation() = default;

    /// Before start only; `failed_precondition` afterwards.
    [[nodiscard]] virtual result::Status addComponent(const schema::ComponentDescriptor& descriptor) = 0;
    [[nodiscard]] virtual result::Status addSystems(SystemContributor& contributor) = 0;

    /// Something that steps with the World and has state its components do not
    /// say: its checkpoints hold it too. It must stay valid until the World
    /// stops.
    [[nodiscard]] virtual result::Status addCheckpointPart(world_snapshot::StatePart& part) = 0;
    [[nodiscard]] virtual std::span<world_snapshot::StatePart* const> checkpointParts() const noexcept = 0;

    template <schema::Component T> [[nodiscard]] result::Status addComponent() {
        return addComponent(schema::describeComponent<T>());
    }

    /// The World, or null before start and after stop.
    [[nodiscard]] virtual world::World* world() noexcept = 0;
    /// The next tick to run.
    [[nodiscard]] virtual world::TickIndex tick() const noexcept = 0;
    [[nodiscard]] virtual world::TickRate rate() const noexcept = 0;
    /// How far the Host's time was into the tick after the last one run,
    /// from nought to one, as of the last iteration; nought while paused or
    /// stopped. Presentation draws between the last two ticks by it; no
    /// simulation reads it.
    [[nodiscard]] virtual double overstep() const noexcept = 0;

    /// Counts World replacements. A participant that keeps entity handles
    /// checks it and lets them go when it changes: they name nothing in the
    /// new World.
    [[nodiscard]] virtual std::uint64_t generation() const noexcept = 0;
    /// An empty World with the running one's registry and settings, for a
    /// restore to build off to the side. `failed_precondition` before start.
    [[nodiscard]] virtual result::Result<std::unique_ptr<world::World>> candidate() const = 0;
    /// Replaces the World, between ticks and on the Host thread only; `next`
    /// is the next tick to run. It cannot fail once called: the old World is
    /// gone and the new one ticks from `next`.
    virtual void replace(std::unique_ptr<world::World> world, world::TickIndex next) noexcept = 0;
    /// Runs no tick at or past `limit` until the limit moves or is lifted, so
    /// something can happen at an exact tick between two of them.
    virtual void holdAt(std::optional<world::TickIndex> limit) noexcept = 0;
    /// Pauses the World or lets it run again. Paused, it runs no tick
    /// but those stepped, and the time it stands is not owed, so it does not
    /// hurry once let go; steps not yet run are dropped when it is.
    virtual void pause(bool paused) noexcept = 0;
    [[nodiscard]] virtual bool paused() const noexcept = 0;
    /// While paused, `ticks` more to run, as many each Host iteration as a
    /// running World catches up at most; nothing while running.
    virtual void step(std::uint32_t ticks) noexcept = 0;
    /// Stepped ticks not yet run.
    [[nodiscard]] virtual std::uint32_t stepsLeft() const noexcept = 0;
    /// Time the World stood still on purpose inside a tick, a debugger's
    /// breakpoint holding it: owed no ticks, so carrying on runs the
    /// game from where it stood, not ahead to catch up; nor is it behind.
    virtual void excuse(execution::MonotonicDuration stood) noexcept = 0;
    /// A person plays the World here: this is their own client, or the server
    /// started along with it. Where the machine cannot keep the rate, such a
    /// World goes slower: time it is behind by more than a quarter of a second
    /// is let go, and it is never overloaded, which would end the game before
    /// their eyes. A server for others stays with its clock and its limits: do
    /// not say this of one that others may join, whose time is not one
    /// player's to lose.
    virtual void playedHere() noexcept = 0;
    /// The last ticks' profile, at most a window's.
    [[nodiscard]] virtual TickProfile profile() const = 0;
};

inline constexpr composition::Capability<Simulation> kSimulation{"rawframe.world.simulation"};

} // namespace rawframe::world_runtime
