#pragma once

// A stand document: plants at given places without being anyone's entity,
// such as the trees of a wood, as text. A client draws them, each with the
// mesh for its distance from the camera. The simulation knows of it only what
// is `solid`, where the game makes a body of it.
//
//     stand 1
//     kind oak 14 6.5
//     level 52 6 b0c3f1a2d4e59687 a1e844c906888b94
//     level 174 16 77aa1c02be4d9f35 a1e844c906888b94
//     level 2900 300 0c1d2e3f40516273 d42b8d7ca0f22201
//     shadow 200 77aa1c02be4d9f35 a1e844c906888b94
//     outline 660 5b6c7d8e9fa0b1c2 e53c9e8db1a33302
//     solid 0.4 9
//     plant oak 12.5 0.25 -340
//     plant oak 31 0.5 -322.25 90 1.2 1.1 e0ffd0
//
// A `kind` is its name, then how high its mesh stands and how far it
// reaches from its foot, in meters. A `level` is where the kind's mesh and
// material end, in meters from the camera, and the length before that over
// which a plant changes to the next, fewer and fewer of its pixels the one's
// and the others the next one's; past the last one nothing is drawn. A `shadow` is
// what casts where the shadow falls up to that many meters from the camera, a
// mesh and a material of its own, and an `outline` a flat one that is turned
// about the vertical square to the sun; a plant farther off than the last of
// them casts none, nor does a kind without any. `solid` is how wide
// from its middle and how high what stops others is, in meters at a plant's
// size of one: an upright post with a round top, or a dome where it is lower
// than it is wide. Without it one passes through the kind.
//
// A `plant` is a kind and where its foot is, from the entity that shows the
// stand; then, each left out with those after it, its turn about the
// vertical in degrees, how many times as high and as wide as its mesh it
// is, and the color its material is multiplied by, red, green and blue in
// two hexadecimal digits each. `#` begins a comment.

#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::stand {

struct Level {
    /// Meters from the camera its plants end at, and the length before it
    /// over which they change.
    double to = 0;
    double margin = 0;
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;

    friend bool operator==(const Level&, const Level&) = default;
};

struct Shadow {
    /// Meters from the camera the shadows it casts fall at the farthest.
    double to = 0;
    std::uint64_t mesh = 0;
    std::uint64_t material = 0;
    /// A flat shape, turned about the vertical square to the sun.
    bool outline = false;

    friend bool operator==(const Shadow&, const Shadow&) = default;
};

/// What of a plant stops others, in meters at its size of one.
struct Solid {
    double radius = 0;
    double height = 0;

    friend bool operator==(const Solid&, const Solid&) = default;
};

struct Kind {
    std::string name;
    /// How high its mesh stands and how far it reaches from its foot.
    double height = 1;
    double reach = 1;
    std::vector<Level> levels;
    /// The nearest first.
    std::vector<Shadow> shadows;
    std::optional<Solid> solid;

    friend bool operator==(const Kind&, const Kind&) = default;
};

struct Plant {
    std::uint32_t kind = 0;
    std::array<double, 3> at{};
    /// Degrees about the vertical, from 0 to below 360.
    double turn = 0;
    /// Times its mesh's height and width.
    double high = 1;
    double wide = 1;
    /// Red, green and blue, eight bits each, red the highest.
    std::uint32_t color = 0xFFFFFF;

    friend bool operator==(const Plant&, const Plant&) = default;
};

struct Stand {
    std::vector<Kind> kinds;
    std::vector<Plant> plants;

    friend bool operator==(const Stand&, const Stand&) = default;
};

/// The explicit limit profile of one stand.
struct StandLimits {
    std::size_t mostKinds = 64;
    std::size_t mostLevels = 4;
    std::size_t mostShadows = 4;
    /// The levels of all kinds together, each a draw of its own in every pass
    /// that draws the stand.
    std::size_t mostLevelsInAll = 192;
    std::size_t mostPlants = 1U << 20U;
    std::size_t mostNameBytes = 64;
    /// How far from its entity a plant may stand, along any axis.
    double mostMeters = 100'000;
    /// How high or wide a kind's mesh may be.
    double mostSize = 200;
    /// How wide from its middle what is solid of a kind may be.
    double mostSolidRadius = 20;
    /// Times its mesh's size a plant may be.
    double leastTimes = 0.01;
    double mostTimes = 15;
};

/// Refuses (`BadSource`, naming the line) what is not a stand document of
/// this form within `limits`: a kind at least, of distinct names, each with
/// a level at least and each level past the one before it and its margin;
/// each shadow past the one before it; what is solid of a kind said once; and every number finite and in its
/// range.
[[nodiscard]] result::Result<Stand> parseStand(std::string_view text, const StandLimits& limits = {});

/// The document `stand` is, in the form `parseStand` reads back to it.
[[nodiscard]] std::string writeStand(const Stand& stand);

} // namespace rawframe::stand
