#pragma once

#include "rawframe/world/world.h"
#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/interpolation.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rawframe::world_replication {

/// `earlier` with its floating-point fields `fraction` of the way to
/// `later`'s, into `into`; both are values of `codec`'s component.
void blendFields(const ComponentCodec& codec,
                 std::span<const std::byte> earlier,
                 std::span<const std::byte> later,
                 double fraction,
                 std::vector<std::byte>& into);

/// A client's interpolation bookkeeping: the server tick estimate, and the
/// states received for each remote entity's interpolated components.
///
/// A component is sent only when it changed, so one that is not in a state is
/// as it was: its value holds until the last state of its entity before the
/// one it changed in, and only from there does it blend. All of an entity is
/// then shown as of one moment, and one that rested does not set out before
/// the others.
///
/// A value at its newest state is written once and then left alone until its
/// next, as the moment shown never goes back before a state it reached, or
/// until something else wrote where it stands (`wake`).
class Interpolation {
public:
    /// `interpolated` is by replication table index.
    Interpolation(const InterpolationSettings& settings,
                  std::span<const ComponentCodec> table,
                  std::vector<bool> interpolated);

    [[nodiscard]] bool interpolates(std::size_t component) const noexcept {
        return interpolated_[component];
    }

    /// Admitted at this tick rate.
    void admitted(std::uint64_t ticks, std::uint64_t seconds) noexcept;
    /// A state datagram for `serverTick` arrived just now.
    void heard(std::uint64_t serverTick);
    /// A received state of one entity's component, in memory layout.
    void sample(std::uint32_t net, std::size_t component, std::uint64_t tick, std::span<const std::byte> value);
    /// The value in the World may be another than was shown there: it is
    /// written again.
    void wake(std::uint32_t net, std::size_t component);
    void retire(std::uint32_t net);
    /// The newest state received of one entity's component; empty if none.
    [[nodiscard]] std::span<const std::byte> newest(std::uint32_t net, std::size_t component) const noexcept;
    void reset() noexcept;

    /// The server tick shown now, fractional; none before the first state.
    /// Never before one that was shown.
    [[nodiscard]] std::optional<double> perceivedTick() const noexcept;
    /// Writes into `world` what each interpolated value that does not rest is
    /// at the moment shown. `mirrored` maps IDs to entities and `table` indices to
    /// component IDs.
    void show(world::World& world,
              const std::map<std::uint32_t, world::EntityHandle>& mirrored,
              std::span<const schema::ComponentRuntimeId> table);

    [[nodiscard]] InterpolationStatistics statistics() const noexcept {
        return statistics_;
    }
    // MEASURING, never merged.
    double rfRaw() const noexcept {
        return offsets_.empty() ? 0 : nowTicks() + offsets_.front().second - static_cast<double>(settings_.delay);
    }
    double rfShown() const noexcept {
        return shownAt_;
    }
    double rfNewest() const noexcept {
        return newest_;
    }
    template <typename F> void rfMoving(F each) const {
        for (const auto& [key, states] : moving_) {
            each(key.first, key.second);
        }
    }

private:
    struct State {
        std::uint64_t tick = 0;
        /// The tick of the entity's state before this one; nought if unknown.
        std::uint64_t before = 0;
        /// Of `world::Jumps`: whether the entity jumped since the state before.
        bool rose = false;
        std::vector<std::byte> value;
    };

    /// The ticks of an entity's first state and of its last two.
    struct Ticks {
        std::uint64_t first = 0;
        std::uint64_t earlier = 0;
        std::uint64_t later = 0;
    };

    [[nodiscard]] double nowTicks() const noexcept;

    InterpolationSettings settings_;
    std::vector<ComponentCodec> table_;
    std::vector<bool> interpolated_;
    /// Where `world::Jumps` is in the table, if it is interpolated.
    std::optional<std::size_t> jumps_;
    double ticksPerNanosecond_ = 0;
    /// Server tick less the local time in ticks, per state datagram, the
    /// greatest first: its front is the least delayed of the window.
    std::deque<std::pair<std::int64_t, double>> offsets_;
    /// The newest tick heard, and the latest shown, never past it. The
    /// estimate falls as the least delayed state leaves the window, and by all
    /// of a pause of the server's: then what is shown stands until it is
    /// reached again.
    double newest_ = 0;
    double shownAt_ = 0;
    std::map<std::pair<std::uint32_t, std::size_t>, std::deque<State>> states_;
    /// Those of `states_` that do not rest.
    std::map<std::pair<std::uint32_t, std::size_t>, std::deque<State>*> moving_;
    std::map<std::uint32_t, Ticks> heard_;
    std::vector<std::byte> shown_;
    InterpolationStatistics statistics_;
};

/// A client's tick blending: each blended value's last two, by entity ID
/// and replication table index, and the moment each entity is shown at.
///
/// The moment is the entity's and not a component's: it goes from the state
/// before the newest to the newest, and a component that did not change in the
/// newest is as it was by then. Where two states arrive in one frame, a value
/// that changed only in the first is so shown with those that changed in both.
/// Blended to its end, a value is left alone until its next, as in
/// `Interpolation`.
class TickBlend {
public:
    /// Whose ticks a value is by, and how it is shown.
    enum class Kind : std::uint8_t {
        /// The server's tick, of a state heard.
        Heard,
        /// The client's input tick, of its own player's prediction.
        Predicted,
        /// The same, changed by a correction: shown at once.
        Corrected,
    };

    /// `blended` is by replication table index.
    TickBlend(const TickBlendSettings& settings, std::span<const ComponentCodec> table, std::vector<bool> blended);

    [[nodiscard]] bool blends(std::size_t component) const noexcept {
        return blended_[component];
    }

    /// Admitted at this tick rate.
    void admitted(std::uint64_t ticks, std::uint64_t seconds) noexcept;
    /// One entity's component's value at `tick`, in memory layout, arrived
    /// just now. One older than the newest held is passed over, but for a
    /// correction.
    void
    sample(std::uint32_t net, std::size_t component, std::uint64_t tick, std::span<const std::byte> value, Kind kind);
    /// As `Interpolation::wake`.
    void wake(std::uint32_t net, std::size_t component);
    /// The newest value held of one entity's component; empty if none.
    [[nodiscard]] std::span<const std::byte> newest(std::uint32_t net, std::size_t component) const noexcept;
    void retire(std::uint32_t net);
    void reset() noexcept;

    /// Writes into `world` what each value that does not rest is now. `mirrored` maps
    /// IDs to entities and `table` indices to component IDs.
    void show(world::World& world,
              const std::map<std::uint32_t, world::EntityHandle>& mirrored,
              std::span<const schema::ComponentRuntimeId> table);

    double rfShown(std::uint32_t net) const noexcept {
        const auto kAt = moments_.find(net);
        if (kAt == moments_.end() || !kAt->second.heard) {
            return 0;
        }
        const Moment& m = *kAt->second.heard;
        const double kLength = static_cast<double>(m.laterTick - m.earlierTick) * nanosecondsPerTick_;
        const double f = static_cast<double>(settings_.clock->now().nanoseconds - m.at) / kLength;
        return static_cast<double>(m.earlierTick) +
               (std::clamp(f, 0.0, 1.0) * static_cast<double>(m.laterTick - m.earlierTick));
    }
    void count(InterpolationStatistics& statistics) const noexcept {
        statistics.tickBlended = shownBlended_;
        statistics.tickJumps = shownAtOnce_;
    }

private:
    struct Held {
        std::vector<std::byte> earlier;
        std::vector<std::byte> later;
        std::uint64_t laterTick = 0;
        /// Whether the two still blend, and by which of the entity's moments.
        bool blending = false;
        bool predicted = false;
    };
    /// From which tick to which an entity is shown, and when the later came.
    struct Moment {
        std::uint64_t firstTick = 0;
        std::uint64_t earlierTick = 0;
        std::uint64_t laterTick = 0;
        std::int64_t at = 0;
        /// Whether the entity jumped on the way to the later.
        bool jumped = false;
    };
    struct Moments {
        std::optional<Moment> heard;
        std::optional<Moment> predicted;
    };

    TickBlendSettings settings_;
    std::vector<ComponentCodec> table_;
    std::vector<bool> blended_;
    /// Where `world::Jumps` is in the table, if it is blended.
    std::optional<std::size_t> jumps_;
    double nanosecondsPerTick_ = 0;
    std::map<std::pair<std::uint32_t, std::size_t>, Held> held_;
    /// Those of `held_` that do not rest.
    std::map<std::pair<std::uint32_t, std::size_t>, Held*> moving_;
    std::map<std::uint32_t, Moments> moments_;
    std::vector<std::byte> shown_;
    std::uint64_t shownBlended_ = 0;
    std::uint64_t shownAtOnce_ = 0;
};

} // namespace rawframe::world_replication
