#pragma once
// A drag in the edit view as it goes: what it holds while the press is
// held, drawn by the preview where the drag has it and written to the
// scene once let go, and the press a drag was called off for.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace rawframe::studio {

struct Dragging {
    /// The drag held: what it moves, its pose when it began, which press
    /// it is, and the place and turn last drawn (x, y, z, qx, qy, qz, qw).
    struct Held {
        std::string source;
        std::map<std::string, double, std::less<>> pose;
        std::int64_t press = 0;
        std::optional<std::array<double, 7>> shown;
    };
    std::optional<Held> held;
    /// The press a drag was called off for, whose moves are left alone
    /// until another.
    std::int64_t calledOff = 0;
    /// How many of its steps the preview drew.
    std::uint64_t steps = 0;
    /// The entity whose drag was committed while its hold may stand: the
    /// World follows the scene's files a while later, and an edit before
    /// it does moves the hold to where the scene then has it.
    std::string committed;
};

} // namespace rawframe::studio
