#pragma once

// What a client's presentation tells of those who get in and out: who rides
// in another entity is shown by that one's moment, who does not by their own,
// and between the two they are moved over a short while without going there.

#include "rawframe/composition/participant.h"
#include "rawframe/world/world.h"

#include <algorithm>
#include <array>
#include <functional>
#include <vector>

namespace rawframe::world_kest {

struct ShownRiders {
    struct Shift {
        const world::World* world = nullptr;
        world::EntityHandle entity;
        std::array<float, 3> by{};
    };
    /// Those moved so in this frame, in meters, in `before`'s order: a hearer
    /// takes it for no speed.
    std::vector<Shift> shifts;
};

[[nodiscard]] inline bool before(const ShownRiders::Shift& one, const ShownRiders::Shift& other) noexcept {
    return one.world != other.world ? std::less<>{}(one.world, other.world) : one.entity < other.entity;
}

/// How far `entity` of `world` was moved so in this frame.
[[nodiscard]] inline std::array<float, 3>
shiftOf(const ShownRiders& riders, const world::World& world, world::EntityHandle entity) noexcept {
    const ShownRiders::Shift kAsked{.world = &world, .entity = entity};
    const auto kFound = std::ranges::lower_bound(riders.shifts, kAsked, before);
    return kFound != riders.shifts.end() && !before(kAsked, *kFound) ? kFound->by : std::array<float, 3>{};
}

inline constexpr composition::Capability<ShownRiders> kShownRiders{"rawframe.world_kest.shown_riders"};

} // namespace rawframe::world_kest
