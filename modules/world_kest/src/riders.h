#pragma once

// What rides in another entity of the World a client mirrors (physics3d's
// Attach3D, physics2d's Attach2D), shown at its place in that one as it is
// shown. The two are heard by clocks of their own: a player's own values are
// newer than those of the train they sit in, and at 18 m/s that is a meter.

#include "rawframe/physics2d/components.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/query.h"
#include "rawframe/world/world.h"
#include "rawframe/world_kest/shown_riders.h"
#include "rawframe/world_replication/shown_instead.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::world_kest {

/// Seconds over which one that gets in or out goes from the place their own
/// clock shows to the one their seat has, and back; one that jumps there, by its
/// count (world::Jumps), is there at once.
inline constexpr double kBoardingSeconds = 0.15;

/// `Attach`, `Pose` and `Body` are those of one of the two physics.
template <typename Attach, typename Pose, typename Body> class RidersOf {
public:
    [[nodiscard]] static result::Result<RidersOf> resolve(const schema::SchemaRegistry& registry);

    /// Shows each at its seat, by `instead`, and tells in `shown` who was moved
    /// on the way there. Each frame, `seconds` after the last, with every pose as
    /// its own clock shows it: what was shown so before is put back first.
    void carry(world::World& world, world_replication::ShownInstead& instead, float seconds, ShownRiders& shown);

private:
    struct Ride {
        Attach attach;
        /// How much of the way from its own place to its seat it has gone, and
        /// whether it goes there or back.
        double gone = 0;
        bool rides = false;
        std::array<double, 3> shift{};
        /// How far from its own place it was shown last.
        std::array<double, 3> aside{};
    };
    struct Row {
        world::EntityHandle entity;
        std::size_t depth = 0;
        Ride* ride = nullptr;
        double gone = 0;
    };

    std::optional<world::Query<world::Read<Attach>, world::Read<Pose>>> query_;
    schema::ComponentRuntimeId pose_{};
    schema::ComponentRuntimeId body_{};
    /// The counts of jumps, in a World that has them, by entity: this frame's
    /// and the last one's.
    using Counted = std::pair<world::EntityHandle, std::uint32_t>;
    std::optional<world::Query<world::Read<world::Jumps>>> jumps_;
    std::vector<Counted> counted_;
    std::vector<Counted> before_;
    std::map<world::EntityHandle, Ride> rides_;
    std::vector<Row> rows_;
};

using Riders3D = RidersOf<physics3d::Attach3D, physics3d::Pose3D, physics3d::Body3D>;
using Riders2D = RidersOf<physics2d::Attach2D, physics2d::Pose2D, physics2d::Body2D>;

extern template class RidersOf<physics3d::Attach3D, physics3d::Pose3D, physics3d::Body3D>;
extern template class RidersOf<physics2d::Attach2D, physics2d::Pose2D, physics2d::Body2D>;

} // namespace rawframe::world_kest
