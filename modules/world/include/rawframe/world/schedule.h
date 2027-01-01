#pragma once

#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/time.h"
#include "rawframe/execution/timeline.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/command_buffer.h"
#include "rawframe/world/time.h"
#include "rawframe/world/world.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world {

/// The World schedule's phases, in order. The set is closed: nothing adds a
/// phase or a position.
enum class Phase : std::uint8_t {
    BeginTick,
    ApplyInputs,
    PreSimulation,
    Simulation,
    PostSimulation,
    Commit,
    Replication,
    EndTick,
};

inline constexpr std::size_t kPhaseCount = 8;

[[nodiscard]] std::string_view describe(Phase phase) noexcept;

/// What a system sees while it runs: the World with its structure locked, its
/// own command buffer, and the tick.
struct SystemContext {
    World& world;
    CommandBuffer& commands;
    TickIndex tick;
    TickRate rate;
    diagnostics::Emitter emitter;
    std::string_view system;
    std::span<const std::string> declaredStreams;
    /// Set by a system that does not run any more, as of a mod put aside: a
    /// tick without a failure then says nothing of it.
    bool retired = false;
    /// Set by a system that found nothing to run over this tick: that it did
    /// not fail says nothing of one that failed before.
    bool idle = false;

    /// A random stream this system declared, owned by the World and derived
    /// from the system's identity and the stream's name. `not_found` for a
    /// stream the system did not declare.
    [[nodiscard]] result::Result<Pcg32*> random(std::string_view name);
};

/// Behaviour over World data. Returning an Error discards the commands the
/// system recorded this tick and is reported; other systems still run.
class System {
public:
    System() = default;
    System(const System&) = delete;
    System& operator=(const System&) = delete;
    virtual ~System() = default;

    [[nodiscard]] virtual result::Status run(SystemContext& context) noexcept = 0;
};

/// One system as declared. Borrowed only for
/// the duration of `Schedule::compile`, which copies it.
struct SystemDeclaration {
    std::string_view identity;
    Phase phase = Phase::Simulation;
    std::span<const schema::ComponentRuntimeId> reads;
    std::span<const schema::ComponentRuntimeId> writes;
    /// Systems in the same phase this one runs after, or before.
    std::span<const std::string_view> after;
    std::span<const std::string_view> before;
    /// Runs before every system of its phase that is not `first` too: what
    /// the engine reads for the whole tick, whatever a game names its own.
    bool first = false;
    /// Runs alone for its World: conflicts with every other system.
    bool exclusive = false;
    /// The random streams it draws from, by lower_snake_case name; at most
    /// kMaximumRandomStreamsPerOwner.
    std::span<const std::string_view> randomStreams;
    /// Runs while the World is edited: an editor's World, built from
    /// the documents, ticks only such systems, so it shows what is written
    /// and nothing plays.
    bool editing = false;
    System* system = nullptr;
};

/// What one tick did.
struct TickReport {
    TickIndex tick;
    std::size_t commandsApplied = 0;
    std::size_t commandsSkipped = 0;
    struct Failure {
        std::string system;
        result::Error error;
    };
    /// Systems that returned an Error; their commands were discarded.
    std::vector<Failure> failures;
    /// Systems that said they do not run any more (`SystemContext::retired`).
    std::vector<std::string_view> retired;
    /// Systems that have not run well since they failed: every tick since, they
    /// failed again or were idle (`SystemContext::idle`).
    std::vector<std::string_view> unproven;
    /// How long each system ran, in execution order, where the tick was
    /// timed: what a profiler shows, never what a system sees.
    struct SystemTime {
        std::string_view system;
        std::int64_t nanoseconds = 0;
    };
    std::vector<SystemTime> times;
};

/// A compiled, immutable system order. Each phase runs its systems in a
/// topological order of the declared before/after edges, with stable identity
/// breaking ties, so worker timing can never become gameplay order. Declared
/// reads and writes do not change that order; they say which systems may later
/// run side by side. Commands recorded before the commit phase are applied at
/// its start, and the rest at the end of the tick, each system's in order.
class Schedule {
public:
    /// Validates and orders the declarations. Refuses an empty or duplicate
    /// identity, a missing system, an unknown before/after target, an edge to a
    /// system in another phase, a cycle, and access to a component outside the
    /// registry.
    [[nodiscard]] static result::Result<Schedule> compile(std::span<const SystemDeclaration> declarations,
                                                          const schema::SchemaRegistry& registry,
                                                          CommandBufferSettings commandSettings = {});

    /// Runs one tick: drops the queued messages whose ticks are over, runs
    /// every phase in order, then advances `tick`. With a
    /// `clock`, each system's run is timed into the report's `times`.
    /// `edited`, only the systems declared to run while editing run.
    [[nodiscard]] result::Result<TickReport> runTick(World& world,
                                                     TickIndex& tick,
                                                     TickRate rate,
                                                     diagnostics::Emitter emitter = {},
                                                     const execution::MonotonicSource* clock = nullptr,
                                                     bool edited = false);

    /// Has every system's run, and every barrier, recorded on `timeline` from
    /// the next tick on, or nowhere where that is null. No system sees it.
    void recordOn(execution::Timeline* timeline);

    /// Identities in execution order, phase by phase.
    [[nodiscard]] std::vector<std::string> order() const;

    /// Whether two systems' declared access conflicts: a write overlaps a read
    /// or write of the other, or either is exclusive.
    [[nodiscard]] bool conflicts(std::string_view first, std::string_view second) const;

private:
    struct Entry {
        std::string identity;
        Phase phase;
        std::vector<schema::ComponentRuntimeId> reads;
        std::vector<schema::ComponentRuntimeId> writes;
        bool exclusive = false;
        std::vector<std::string> randomStreams;
        bool editing = false;
        bool unproven = false;
        System* system = nullptr;
        std::unique_ptr<CommandBuffer> commands;
        execution::SpanName name;
    };

    [[nodiscard]] result::Status
    applyCommands(World& world, std::size_t firstPhase, std::size_t endPhase, TickReport& report);
    [[nodiscard]] const Entry* find(std::string_view identity) const;

    std::vector<Entry> entries_; // in execution order
    std::array<std::size_t, kPhaseCount + 1> phaseStart_{};
    execution::Timeline* timeline_ = nullptr;
    execution::SpanName barrier_;
};

} // namespace rawframe::world
