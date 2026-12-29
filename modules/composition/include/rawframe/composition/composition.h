#pragma once

#include "rawframe/composition/configuration.h"
#include "rawframe/composition/errors.h"
#include "rawframe/composition/held_files.h"
#include "rawframe/composition/host_lifecycle.h"
#include "rawframe/composition/participant.h"
#include "rawframe/composition/plan.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/execution/time.h"
#include "rawframe/execution/timeline.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::composition {

class Composition;

/// The process authorities a Host owns and hands to its composition.
/// All must outlive the composition.
struct HostServices {
    /// The participants' time.
    const execution::MonotonicSource* clock = nullptr;
    /// The machine's time, by which is told how long something took, where
    /// `clock` is not that: a stepped Host's. Null where it is.
    const execution::MonotonicSource* machine = nullptr;
    /// The parent of every participant's cancellation scope.
    execution::CancellationScope* scope = nullptr;
    execution::Executor* cpu = nullptr;
    execution::Executor* blockingIo = nullptr;
    diagnostics::Emitter emitter;
    /// Where each participant's phases are recorded, by `machine`'s time; null
    /// for nowhere.
    execution::Timeline* timeline = nullptr;
    /// The Runtime's configuration snapshot; null reads as empty.
    const Configuration* configuration = nullptr;
    /// The Host's lifecycle; without one, admission is open while running.
    const HostLifecycle* lifecycle = nullptr;
    /// The files the Host holds, from which every path the configuration
    /// names is read; null where paths name the file system.
    const HeldFiles* files = nullptr;
    /// What the Host lends, each outliving the composition; the plan was
    /// composed with their names.
    std::span<const LentCapability> lent;
};

/// The health reason of a World behind by more than it can catch up, for
/// longer than it may be: a Host
/// ends such a run as a controlled overload, where a supervisor's retry may
/// help.
inline constexpr std::string_view kOverloaded = "overloaded";

/// The worst health a participant reported, and why.
struct HealthReport {
    Health health = Health::Healthy;
    /// A fixed category, such as `tick_failed`; empty while healthy.
    std::string_view reason;
    std::string_view participant;
};

/// Whether `report` is worse than `other`. A failure is worse than an
/// overload, though both are unhealthy.
[[nodiscard]] constexpr bool worse(const HealthReport& report, const HealthReport& other) noexcept {
    if (report.health != other.health) {
        return report.health > other.health;
    }
    return report.health == Health::Unhealthy && other.reason == kOverloaded && report.reason != kOverloaded;
}

/// Who has not done all it was asked for, and the reason it gave.
struct Undone {
    std::string_view reason;
    std::string_view participant;
};

/// What a participant's factory and `start` receive: its own identity, scope,
/// executor admission, and the capabilities planning resolved for it. Nothing
/// else is reachable, so there is nothing to look up.
class ParticipantContext {
public:
    ParticipantContext(Composition& composition, std::size_t index) noexcept
        : composition_(&composition), index_(index) {
    }
    ParticipantContext(const ParticipantContext&) = delete;
    ParticipantContext& operator=(const ParticipantContext&) = delete;

    /// A required or present optional capability, typed. Fails if planning did
    /// not resolve it for this participant, or if the provider supplies a
    /// different type or nothing under that name.
    template <typename Interface>
    [[nodiscard]] result::Result<Interface*> capability(const Capability<Interface>& capability) noexcept {
        RAWFRAME_TRY_ASSIGN(const CapabilityObject kObject, resolve(capability.name));
        if (kObject.typeTag != &detail::kTypeTag<Interface>) {
            return result::fail(result::ErrorClass::Internal,
                                kCompositionDomain,
                                code(CompositionError::CapabilityTypeMismatch),
                                "a capability's provider supplies a different type");
        }
        return static_cast<Interface*>(kObject.object);
    }

    /// Whether an optional capability is present in this plan.
    [[nodiscard]] bool has(std::string_view capability) const noexcept;

    [[nodiscard]] std::string_view identity() const noexcept;
    [[nodiscard]] execution::CancellationScope& scope() noexcept;
    [[nodiscard]] execution::CancellationToken token() noexcept {
        return execution::CancellationToken{scope()};
    }
    /// The owner this participant submits executor work as. Its quota was
    /// admitted from the declaration.
    [[nodiscard]] execution::OwnerId owner() const noexcept;
    [[nodiscard]] execution::Executor* cpuExecutor() const noexcept;
    [[nodiscard]] execution::Executor* blockingIoExecutor() const noexcept;
    [[nodiscard]] const execution::MonotonicSource& clock() const noexcept;
    /// The machine's time, for how long something took: `clock` stands within an
    /// iteration of a stepped Host.
    [[nodiscard]] const execution::MonotonicSource& machineClock() const noexcept;
    [[nodiscard]] diagnostics::Emitter emitter() const noexcept;
    /// Where it may record what it does, for whoever looks for what a frame
    /// waited for; null while nobody does.
    [[nodiscard]] execution::Timeline* timeline() const noexcept;
    /// The Runtime's configuration snapshot, empty if the host gave none.
    [[nodiscard]] const Configuration& configuration() const noexcept;
    /// The files the Host holds, or null: where there are some, a path the
    /// configuration names is one of them, never a file on a disk.
    [[nodiscard]] const HeldFiles* heldFiles() const noexcept;

    /// Whether gameplay admission is open: the Host is active.
    [[nodiscard]] bool admitting() const noexcept;
    /// Asks for this participant's `present` to run on the Host's thread, in one
    /// row with the other phases, from the next on: for what only that thread may
    /// do, or what another phase of its uses too. Said on the Host's thread,
    /// `presentation_extract` at the latest for the same iteration.
    void keepInRow(bool keeps) noexcept;
    /// Asks a stepped Host (`host.step_rate`) to let the time stand from the next
    /// iteration on, until this is taken back: for what takes the machine's time
    /// and not the game's. Any other Host's time goes on. Said on the Host's
    /// thread.
    void holdTime(bool holds) noexcept;
    /// Evidence for the Host, reported from the Host thread, or in `present` from
    /// the one that runs it, each replacing
    /// this participant's last: the admitted connections it still serves (a
    /// drain ends early once no participant serves any), and its health,
    /// with `reason` a fixed category that outlives the participant.
    void reportConnections(std::size_t connections) noexcept;
    void reportHealth(Health health, std::string_view reason) noexcept;
    /// For a tool, as it stops at the latest: it has not done all that it was
    /// asked for, and a run that ended in order fails for it. `reason` is a
    /// fixed category, as with the health.
    void reportUndone(std::string_view reason) noexcept;
    /// The bytes this participant holds, as it counts them: its
    /// memory attribution, what the Host logs beside the process's resident
    /// memory. Nought until reported.
    void reportMemory(std::uint64_t bytes) noexcept;

private:
    [[nodiscard]] result::Result<CapabilityObject> resolve(std::string_view capability) noexcept;

    Composition* composition_;
    std::size_t index_;
};

/// The lifecycle states for one participant.
enum class ParticipantState : std::uint8_t {
    Planned,
    Constructed,
    Starting,
    Running,
    Quiescing,
    Stopped,
    Destroyed,
};

/// A running instance of a plan. `start` constructs every participant in plan
/// order, then starts them in the same order; any failure rolls back exactly
/// what was done, in reverse, and returns the original Error. Those that start
/// ahead come first in plan order. `stop` quiesces,
/// stops, and destroys in reverse start order. A stopped composition may start
/// again, with new participant instances.
class Composition {
public:
    Composition(const Plan& plan, const HostServices& services) noexcept;
    Composition(const Composition&) = delete;
    Composition& operator=(const Composition&) = delete;
    /// Stops if running.
    ~Composition();

    [[nodiscard]] result::Status start();
    /// The same in four steps, for a Host that shows something meanwhile. Where
    /// one of them fails, or the last does not follow, `stop` takes down what
    /// there is. This constructs those that start ahead.
    [[nodiscard]] result::Status constructAhead();
    /// Whether one of those shows something until the rest runs.
    [[nodiscard]] bool showsLoading() const noexcept;
    /// Starts them: their phases run from here on.
    [[nodiscard]] result::Status startAhead();
    /// Constructs the others, on any thread, beside the start and the phases of
    /// those ahead.
    [[nodiscard]] result::Status constructRest();
    /// Starts the others, on the Host's thread between two iterations, once they
    /// are constructed.
    [[nodiscard]] result::Status startRest();
    void stop() noexcept;

    [[nodiscard]] bool running() const noexcept {
        return running_;
    }
    /// Whether the last stop, from the first quiesce until everything was
    /// destroyed, took longer than the plan's shutdown budget: a
    /// shutdown timeout, which a Host reports as how its run ended.
    [[nodiscard]] bool overran() const noexcept {
        return overran_;
    }

    /// Runs one Host phase: every running participant that declared it, in
    /// plan order. Does nothing unless running.
    void runHostPhase(HostPhase phase, const HostFrame& frame) noexcept;
    /// `runHostPhase` for `present` on another thread, while the Host goes on
    /// with every phase but the two that present: between `beginBeside`, before
    /// it, and `endBeside`, after it, both on the Host's thread. What its
    /// participants report meanwhile, and how long they took, counts from
    /// `endBeside` on.
    void beginBeside() noexcept;
    void endBeside() noexcept;
    /// Whether a participant asked for its next `present` to run on the Host's
    /// thread (`ParticipantContext::keepInRow`).
    [[nodiscard]] bool keepsInRow() const noexcept;
    /// Whether a participant asks for the time to stand
    /// (`ParticipantContext::holdTime`).
    [[nodiscard]] bool holdsTime() const noexcept;
    /// How long each participant took the last time each of its phases ran,
    /// phase by phase and in plan order within one; the identities outlive the
    /// composition.
    struct PhaseTime {
        std::string_view participant;
        HostPhase phase{};
        execution::MonotonicDuration took;
    };
    void phaseTimes(std::vector<PhaseTime>& into) const;
    [[nodiscard]] ParticipantState state(std::string_view identity) const noexcept;

    /// The evidence participants reported: connections served, all
    /// together, and the worst health, the first reporter's on a tie.
    [[nodiscard]] std::size_t connections() const noexcept;
    [[nodiscard]] HealthReport health() const noexcept;
    /// The first participant that has not done all it was asked for, and why;
    /// known after a stop too.
    [[nodiscard]] const std::optional<Undone>& undone() const noexcept {
        return undone_;
    }
    /// The bytes each running participant last reported holding, by its
    /// identity, which outlives the composition; those that reported none
    /// are left out.
    struct MemoryReport {
        std::string_view participant;
        std::uint64_t bytes = 0;
    };
    void memory(std::vector<MemoryReport>& into) const;

    /// Stable owner identity for a participant: FNV-1a over its identity.
    [[nodiscard]] static execution::OwnerId ownerFor(std::string_view identity) noexcept;

private:
    friend class ParticipantContext;

    /// A participant's own cancellation scope, built in place because scopes
    /// cannot move.
    struct ScopeHolder {
        ScopeHolder(execution::CancellationScope& parent, execution::FailurePolicy policy)
            : scope(execution::CancellationScope::child(parent, policy)) {
        }
        result::Result<execution::CancellationScope> scope;
    };

    struct Slot {
        const PlannedParticipant* planned = nullptr;
        ParticipantState state = ParticipantState::Planned;
        std::unique_ptr<ScopeHolder> scope;
        std::unique_ptr<ParticipantContext> context;
        ParticipantOwner object;
        bool cpuAdmitted = false;
        bool blockingIoAdmitted = false;
        std::size_t connections = 0;
        std::uint64_t memory = 0;
        std::array<execution::MonotonicDuration, kHostPhaseCount> took{};
        std::array<execution::SpanName, kHostPhaseCount> named{};
        Health health = Health::Healthy;
        std::string_view healthReason;
        bool inRow = false;
        bool holdsTime = false;
        /// What it reported while it ran beside the Host.
        std::optional<std::size_t> besideConnections;
        std::optional<std::uint64_t> besideMemory;
        std::optional<std::pair<Health, std::string_view>> besideHealth;
        std::string_view besideUndone;
        execution::MonotonicDuration besideTook;
    };

    /// Whether what `slot` reports now comes from the thread beside.
    [[nodiscard]] bool reportsBeside(const Slot& slot) const noexcept;

    /// Constructs, or starts, the slots from `from` to `to`.
    [[nodiscard]] result::Status construct(std::size_t from, std::size_t to);
    [[nodiscard]] result::Status begin(std::size_t from, std::size_t to);
    /// Those whose phases run.
    [[nodiscard]] std::span<const Slot> run() const noexcept {
        return std::span{slots_}.first(started_);
    }

    /// Undoes a partial or complete start: quiesce and stop the first
    /// `started` slots in reverse, then destroy every constructed one.
    void unwind(std::size_t started) noexcept;
    [[nodiscard]] result::Status admit(Slot& slot);

    const Plan* plan_;
    HostServices services_;
    std::vector<Slot> slots_;
    /// How many started, and whether all did. While another thread constructs
    /// the rest, that one alone touches the slots past the started ones.
    std::size_t started_ = 0;
    bool running_ = false;
    /// Written by the Host's thread before the one beside begins and after it
    /// ended, so both read it as it stands.
    bool beside_ = false;
    bool overran_ = false;
    std::optional<Undone> undone_;
};

} // namespace rawframe::composition
