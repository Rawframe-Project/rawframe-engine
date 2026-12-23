#pragma once

// What a place sees: how much of the light from outside comes to it each way,
// worked out from the geometry round it. It holds no light, so it stays right
// whatever the sky does.

#include "rawframe/light_volume/trace.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::light_volume {

/// The ways a place is asked: a square of them for the half above the horizon
/// and one for the half below, so that none sees both the sky and the ground,
/// each half unfolded from half an octahedron. Each is some 25 degrees wide.
inline constexpr std::size_t kWaysAcross = 6;
inline constexpr std::size_t kWays = 2 * kWaysAcross * kWaysAcross;

/// The middle of a way, of unit length, and how much of all directions it
/// has: the shares of all ways sum to one.
struct Way {
    Vector3 toward{};
    float share = 0;
};

[[nodiscard]] const std::array<Way, kWays>& ways() noexcept;
/// The direction `from` (as `Seen` has it) of a way, of unit length.
[[nodiscard]] Vector3 within(std::size_t way, std::uint8_t from) noexcept;
/// The way `toward` lies in; it need not be of unit length.
[[nodiscard]] std::size_t wayOf(const Vector3& toward) noexcept;

struct Seen {
    /// How much of the light from outside comes in each way, in 255ths.
    std::array<std::uint8_t, kWays> outside{};
    /// Where within the way that light comes from, on the whole: sixteenths
    /// across the way's square in the low four bits, and along it in the high.
    std::array<std::uint8_t, kWays> from{};
    /// How far off the first thing each way is, on the whole, in 255ths of
    /// the `farthest` it was asked with; nought where it is, within half
    /// of that, the back of something that has one: a place outside a room
    /// looks so at the room's walls.
    std::array<std::uint8_t, kWays> distance{};
    /// Of all that the place meets, however far off, how much is the back of
    /// something that has one, in 128ths. In a wall, or outside a room of one
    /// sheet, it meets little else; by a window it meets its own room's fronts
    /// too, however much out there turns its back.
    std::uint8_t backs = 0;

    friend bool operator==(const Seen&, const Seen&) noexcept = default;
};

/// Whether the place stands in a wall or outside the room, by meeting more
/// backs than fronts: it then counts only where all the others do too.
[[nodiscard]] constexpr bool standsOutside(const Seen& seen) noexcept {
    return seen.backs > 64;
}

/// What a face is to the light.
struct Skin {
    /// How much of it goes on past the face: nought for a wall, more for
    /// glass.
    float through = 0;
    /// Whether it is a wall from both sides, as a curtain is or a partition of
    /// one sheet: its back is then no sign that a place lies inside something.
    bool sheet = false;
};

/// What `at` sees, how far off up to `farthest`: twice as far as the surfaces
/// that ask it are, since a wall's back past those stands before none of
/// them. `skins` says what each face is; walls of one side where it
/// names none.
[[nodiscard]] Seen
seenFrom(const Tracer& tracer, std::span<const Skin> skins, const Vector3& at, float farthest) noexcept;

} // namespace rawframe::light_volume
