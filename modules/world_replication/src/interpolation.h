#pragma once

#include "late_states.h"
#include "rawframe/world/world.h"
#include "rawframe/world_replication/codec.h"
#include "rawframe/world_replication/interpolation.h"
#include "shown_clock.h"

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

/// Takes the component off, where the entity still has it.
void takeOff(world::World& world, world::EntityHandle entity, schema::ComponentRuntimeId component);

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
    /// A received state of one entity's component, in memory layout; none where
    /// the entity has it no more. `waited` as its record says.
    void sample(std::uint32_t net,
                std::size_t component,
                std::uint64_t tick,
                std::optional<std::span<const std::byte>> value,
                std::uint64_t waited = 0);
    /// The value in the World may be another than was shown there: it is
    /// written again.
    void wake(std::uint32_t net, std::size_t component);
    void retire(std::uint32_t net);
    /// The newest state received of one entity's component; none if none was, or
    /// where it is gone.
    [[nodiscard]] std::optional<std::span<const std::byte>> newest(std::uint32_t net,
                                                                   std::size_t component) const noexcept;
    void reset() noexcept;

    /// The server tick last shown, fractional; none before the first state.
    [[nodiscard]] std::optional<double> perceivedTick() const noexcept {
        return clock_.shown();
    }
    /// Writes into `world` what each interpolated value that does not rest is
    /// at the moment shown. `mirrored` maps IDs to entities and `table` indices to
    /// component IDs.
    void show(world::World& world,
              const std::map<std::uint32_t, world::EntityHandle>& mirrored,
              std::span<const schema::ComponentRuntimeId> table);

    [[nodiscard]] InterpolationStatistics statistics() const noexcept {
        return statistics_;
    }

private:
    struct State {
        std::uint64_t tick = 0;
        /// The tick of the entity's state before this one; nought if unknown.
        std::uint64_t before = 0;
        /// Of one that waited for room, the moment until which the entity was as
        /// the state before says.
        std::optional<double> until;
        /// Whether that is no earlier than the entity was shown at as it came.
        bool placed = false;
        /// Of `world::Jumps`: whether the entity jumped since the state before.
        bool rose = false;
        /// None from this tick on where it is gone.
        std::optional<std::vector<std::byte>> value;
    };

    /// The ticks of an entity's first state and of its last two, and its states
    /// that had to wait.
    struct Ticks {
        std::uint64_t first = 0;
        std::uint64_t earlier = 0;
        std::uint64_t later = 0;
        LateStates late;
    };

    InterpolationSettings settings_;
    std::vector<ComponentCodec> table_;
    std::vector<bool> interpolated_;
    /// Where `world::Jumps` is in the table, if it is interpolated.
    std::optional<std::size_t> jumps_;
    ShownClock clock_;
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
///
/// A value is taken at its tick's own moment and not in the turn it was seen in,
/// which is up to a turn later: the server's ticks and the client's own each have
/// a clock, as far behind as the latest of them comes, a tick at the most.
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
    /// A state datagram for `serverTick` arrived just now.
    void heard(std::uint64_t serverTick);
    /// One entity's component's value at `tick`, in memory layout, arrived
    /// just now, or none where the entity has it no more. One older than the
    /// newest held is passed over, but for a correction.
    void sample(std::uint32_t net,
                std::size_t component,
                std::uint64_t tick,
                std::optional<std::span<const std::byte>> value,
                Kind kind);
    /// As `Interpolation::wake`.
    void wake(std::uint32_t net, std::size_t component);
    /// The newest that is held of one entity's component: nothing, its value, or
    /// that it is gone.
    [[nodiscard]] std::optional<std::optional<std::span<const std::byte>>> newest(std::uint32_t net,
                                                                                  std::size_t component) const noexcept;
    void retire(std::uint32_t net);
    void reset() noexcept;

    /// Writes into `world` what each value that does not rest is now. `mirrored` maps
    /// IDs to entities and `table` indices to component IDs.
    void show(world::World& world,
              const std::map<std::uint32_t, world::EntityHandle>& mirrored,
              std::span<const schema::ComponentRuntimeId> table);

    void count(InterpolationStatistics& statistics) const noexcept {
        statistics.tickBlended = shownBlended_;
        statistics.tickJumps = shownAtOnce_;
    }

private:
    struct Held {
        std::vector<std::byte> earlier;
        std::vector<std::byte> later;
        /// Whether it is gone in the later, which holds nothing then.
        bool gone = false;
        std::uint64_t laterTick = 0;
        /// Whether the two still blend, and by which of the entity's moments.
        bool blending = false;
        bool predicted = false;

        void take(std::optional<std::span<const std::byte>> value) {
            gone = !value.has_value();
            later.assign(gone ? nullptr : value->data(), gone ? nullptr : value->data() + value->size());
        }
    };
    /// From which tick to which an entity is shown, and when the later came.
    struct Moment {
        std::uint64_t firstTick = 0;
        std::uint64_t earlierTick = 0;
        std::uint64_t laterTick = 0;
        /// Of its clock.
        double at = 0;
        /// Whether the entity jumped on the way to the later.
        bool jumped = false;
    };
    struct Moments {
        std::optional<Moment> heard;
        std::optional<Moment> predicted;
    };

    /// The clock of one kind's ticks, and the values that wait for their moment
    /// on it, in the order they came.
    struct Waiting {
        std::uint32_t net = 0;
        std::size_t component = 0;
        std::uint64_t tick = 0;
        std::optional<std::vector<std::byte>> value;
    };
    struct Side {
        ShownClock clock;
        std::uint64_t newest = 0;
        /// When the last of what blends on it is there.
        double through = 0;
        std::deque<Waiting> waiting;
    };

    [[nodiscard]] Side& sideOf(Kind kind) noexcept {
        return kind == Kind::Heard ? heardOf_ : predictedOf_;
    }
    /// Takes `value` as come at `at` of its clock.
    void take(std::uint32_t net,
              std::size_t component,
              std::uint64_t tick,
              std::optional<std::span<const std::byte>> value,
              Kind kind,
              double at);
    /// Takes what waited for its moment.
    void release(Kind kind, std::int64_t now);
    /// Shows `value` at once: what was predicted for `tick` was not so.
    void correct(std::uint32_t net,
                 std::size_t component,
                 std::uint64_t tick,
                 std::optional<std::span<const std::byte>> value);

    TickBlendSettings settings_;
    std::vector<ComponentCodec> table_;
    std::vector<bool> blended_;
    /// Where `world::Jumps` is in the table, if it is blended.
    std::optional<std::size_t> jumps_;
    Side heardOf_;
    Side predictedOf_;
    std::map<std::pair<std::uint32_t, std::size_t>, Held> held_;
    /// Those of `held_` that do not rest.
    std::map<std::pair<std::uint32_t, std::size_t>, Held*> moving_;
    std::map<std::uint32_t, Moments> moments_;
    std::vector<std::byte> shown_;
    std::uint64_t shownBlended_ = 0;
    std::uint64_t shownAtOnce_ = 0;
};

} // namespace rawframe::world_replication
