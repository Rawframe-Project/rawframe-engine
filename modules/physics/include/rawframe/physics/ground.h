#pragma once

#include <cstdint>

namespace rawframe::physics {

/// What a character stands on after a step, its ground state,
/// the same in both dimensions.
enum class Ground : std::uint8_t {
    Airborne = 0,
    /// On a surface no steeper than the character's `groundNormal` allows.
    Grounded = 1,
    /// Pressed against a surface too steep to stand on.
    Sliding = 2,
};

/// What a character keeps in the air of the speed of the ground it left, the
/// same in both dimensions.
enum class Keeps : std::uint8_t {
    /// All of it: up a rising lift it jumps higher.
    All = 0,
    /// What of it is level.
    Level = 1,
    Nothing = 2,
};

} // namespace rawframe::physics
