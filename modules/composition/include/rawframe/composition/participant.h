#pragma once

#include "rawframe/execution/time.h"
#include "rawframe/result/result.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rawframe::composition {

class ParticipantContext;

/// The Host schedule's phases, in order. A
/// composition may leave a phase without providers; a dedicated server has no
/// presentation phases at all. Nothing may reorder them.
enum class HostPhase : std::uint8_t {
    PlatformPoll,
    Ingress,
    AdvanceClocks,
    RunWorlds,
    PresentationExtract,
    Present,
    Egress,
    Maintenance,
    FrameEnd,
};

inline constexpr std::size_t kHostPhaseCount = 9;

[[nodiscard]] constexpr std::uint16_t hostPhaseBit(HostPhase phase) noexcept {
    return static_cast<std::uint16_t>(1U << static_cast<unsigned>(phase));
}

/// Its name in a log, as `run_worlds`.
[[nodiscard]] std::string_view describe(HostPhase phase) noexcept;

/// How a program's window stands before the person at it.
enum class Shown : std::uint8_t {
    /// It has the focus, or there is no window to ask.
    InFront,
    /// Another has the focus; it may be seen beside that one, or lie under it, which not
    /// every system tells.
    Behind,
    /// It is minimized.
    Minimized,
};

/// One Host iteration, as each phase sees it.
struct HostFrame {
    std::uint64_t iteration = 0;
    /// Sampled once per iteration, in `advance_clocks`.
    execution::MonotonicInstant now;
    /// The platform suspended the program (the `suspending` until
    /// `resumed`), or the headset it shows on shows the person
    /// nothing: it runs on, but nothing reaches a person, neither
    /// pictures nor sound.
    bool suspended = false;
    Shown shown = Shown::InFront;
    /// The participants that do not start ahead are still being constructed:
    /// only those that do run.
    bool loading = false;
};

namespace detail {

// One distinct address per type: a type tag without RTTI.
template <typename T> inline constexpr char kTypeTag = 0;

} // namespace detail

/// A named interface one participant provides and others require. Declared
/// once, as a constant next to the interface, so provider and consumer agree on
/// both the name and the type.
template <typename Interface> struct Capability {
    std::string_view name;
};

/// A provided interface as the plan carries it: the object and a tag naming its
/// type, checked when a consumer asks for it.
struct CapabilityObject {
    const void* typeTag = nullptr;
    void* object = nullptr;
};

template <typename Interface> [[nodiscard]] CapabilityObject provideAs(Interface& object) noexcept {
    return CapabilityObject{&detail::kTypeTag<Interface>, &object};
}

/// An object a Host owns and lends its participants under a capability's
/// name, the way a participant provides one (CompositionRequest::lent).
struct LentCapability {
    std::string_view name;
    CapabilityObject object;
};

/// Whether the Host was asked to stop, for a participant that waits
/// inside a phase, where the Host cannot drain: a game stopped at a
/// breakpoint. The Host lends it to every composition.
class StopRequest {
public:
    explicit StopRequest(const std::atomic<bool>* flag) noexcept : flag_(flag) {
    }
    [[nodiscard]] bool requested() const noexcept {
        return flag_ != nullptr && flag_->load(std::memory_order_acquire);
    }

private:
    const std::atomic<bool>* flag_;
};

inline constexpr Capability<StopRequest> kStopRequest{"rawframe.host.stop_request"};

/// A runtime participant: a service or system that composition constructs,
/// starts, quiesces, stops, and destroys.
/// Construction happens in its factory and must not start work; running
/// begins only when `start` succeeds.
class Participant {
public:
    Participant() = default;
    Participant(const Participant&) = delete;
    Participant& operator=(const Participant&) = delete;
    virtual ~Participant() = default;

    /// Begins owned work and publishes readiness. A failure here rolls the
    /// whole composition back.
    [[nodiscard]] virtual result::Status start(ParticipantContext& context) noexcept;

    /// Closes admission and cancels owned work. Called before `stop`, in
    /// reverse start order, and also when a later participant failed to start.
    virtual void quiesce() noexcept;

    /// Drains and joins owned work within the declared stop budget, then
    /// releases what it holds. Called only after `quiesce`.
    virtual void stop() noexcept;

    /// Work for one Host phase this participant declared in `hostPhases`.
    /// Called in plan order, once per iteration at the most, and never twice at
    /// once. On the Host's thread, but for `present`: that may run on another,
    /// beside this iteration's `maintenance` and the next one's phases up to
    /// `presentation_extract`, unless a participant keeps the row
    /// (`ParticipantContext::keepInRow`). An iteration whose picture before is
    /// still being made runs neither `presentation_extract` nor `present`.
    virtual void runHostPhase(HostPhase phase, const HostFrame& frame) noexcept;

    /// Of one that starts ahead, once constructed: whether it has something to show
    /// while the rest is constructed. Where none has, a Host constructs the rest
    /// at once instead.
    [[nodiscard]] virtual bool showsLoading() const noexcept;

    /// The object behind one of the capabilities this participant declared it
    /// provides, via `provideAs`, or an empty object for any other name.
    [[nodiscard]] virtual CapabilityObject provide(std::string_view capability) noexcept;
};

} // namespace rawframe::composition
