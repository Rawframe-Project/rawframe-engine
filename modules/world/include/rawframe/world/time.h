#pragma once

#include "rawframe/execution/time.h"
#include "rawframe/result/result.h"

#include <compare>
#include <cstdint>

namespace rawframe::world {

/// Which authoritative tick. Never derived from accumulated float seconds, and
/// never skipped. 64 bits: at 1000 Hz it lasts
/// longer than any process.
struct TickIndex {
    std::uint64_t value = 0;
    friend constexpr auto operator<=>(const TickIndex&, const TickIndex&) noexcept = default;
};

/// Ticks per second as an exact fraction, `ticks / seconds`.
struct TickRate {
    std::uint32_t ticks = 60;
    std::uint32_t seconds = 1;

    /// The rate, or `invalid_argument` if either part is zero.
    [[nodiscard]] static result::Result<TickRate> of(std::uint32_t ticks, std::uint32_t seconds = 1);

    /// How many whole ticks fit in `elapsed`, exactly.
    [[nodiscard]] std::uint64_t ticksIn(execution::MonotonicDuration elapsed) const noexcept;
};

/// Decides how many ticks a Host iteration runs. Ticks owed accumulate from
/// monotonic time; at most `maximumTicksPerIteration` run in one iteration and
/// the rest stays measured as debt, never dropped and never folded into a
/// larger delta.
class TickPacer {
public:
    TickPacer(TickRate rate, std::uint32_t maximumTicksPerIteration, execution::MonotonicInstant start) noexcept
        : rate_(rate), maximumTicksPerIteration_(maximumTicksPerIteration), start_(start) {
    }

    struct Due {
        std::uint32_t run = 0;  // ticks to run now
        std::uint64_t debt = 0; // ticks owed beyond those
    };

    /// What is owed at `now`. Call `ran` with the ticks actually run.
    [[nodiscard]] Due due(execution::MonotonicInstant now) const noexcept;
    /// How far `now` is into the tick after those run, from nought below
    /// one, and one while a tick is owed and not run: for presentation to
    /// draw between the last two ticks. It reaches no simulation.
    [[nodiscard]] double overstep(execution::MonotonicInstant now) const noexcept;
    void ran(std::uint32_t ticks) noexcept {
        executed_ += ticks;
    }
    /// Time the World stood still on purpose, a debugger's breakpoint
    /// holding a tick: not owed, as though it began that much later.
    void excuse(execution::MonotonicDuration stood) noexcept {
        if (stood.nanoseconds > 0) {
            start_ = start_ + stood;
        }
    }

    /// Lets go of what is owed at `now` past `most` ticks, as though the World
    /// had begun that much later, and says how much time that was. Only time
    /// goes: every tick still runs, whole and in its order.
    execution::MonotonicDuration letGo(execution::MonotonicInstant now, std::uint64_t most) noexcept;

    [[nodiscard]] std::uint64_t executed() const noexcept {
        return executed_;
    }

private:
    TickRate rate_;
    std::uint32_t maximumTicksPerIteration_;
    execution::MonotonicInstant start_;
    std::uint64_t executed_ = 0;
};

} // namespace rawframe::world
