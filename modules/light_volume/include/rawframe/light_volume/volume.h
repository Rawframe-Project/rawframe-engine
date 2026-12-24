#pragma once

// A box of places and what each sees, and the light at any point in it once
// the light from outside is known: in plain code, which the device's own
// reading is held to.

#include "rawframe/light_volume/seen.h"
#include "rawframe/light_volume/trace.h"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace rawframe::light_volume {

/// Light from all around by direction, as nine spherical harmonics' terms of
/// the irradiance over pi, each red, green and blue.
using Terms = std::array<Vector3, 9>;

/// What a surface facing `normal` takes of it, over pi.
[[nodiscard]] Vector3 taken(const Terms& terms, const Vector3& normal) noexcept;

/// The light that comes from each side where surfaces take `terms`, as far as
/// nine terms tell it. What gathers light from all around gathers this:
/// `terms` themselves are gathered already, and would come out a third too
/// even.
[[nodiscard]] Terms comingOf(const Terms& terms) noexcept;

/// The light of `coming` along `way`. Beside one far brighter side the terms
/// fall below nought elsewhere, and so does this: a sum cut off there would
/// be too bright. What reads the sum cuts it off, as `taken` does.
[[nodiscard]] Vector3 along(const Terms& coming, const Vector3& way) noexcept;

/// The places stand in rows along the box's axes, x first, then y, then z,
/// the first and the last of a row a little before the box's sides.
struct Volume {
    Vector3 half{};
    std::array<std::uint32_t, 3> count{};
    std::vector<Seen> seen;

    friend bool operator==(const Volume&, const Volume&) noexcept = default;
};

/// How many places a box of `half` sides has along each axis, no farther
/// apart than `apart`; two at the least.
[[nodiscard]] std::array<std::uint32_t, 3> countsOf(const Vector3& half, float apart) noexcept;
/// How far a place looks for what stands before it: twice as far as the one
/// across the cell lies.
[[nodiscard]] float farthestOf(const Volume& volume) noexcept;
/// Where the place `at` of the list stands, along the box's axes.
[[nodiscard]] Vector3 placeOf(const Volume& volume, std::size_t at) noexcept;

/// Asks each place of a box of `half` sides what it sees, the places no
/// farther apart than `apart`.
[[nodiscard]] Volume volumeOf(const Tracer& tracer, std::span<const Skin> skins, const Vector3& half, float apart);

/// The light at a place that sees `seen`, where `outside` says what comes
/// from beyond everything each way.
[[nodiscard]] Terms litBy(const Seen& seen, const std::function<Vector3(const Vector3&)>& outside);

/// The eight places round a point along the box's axes, by their places in
/// the list, and how much each counts there: less the farther off it is, and
/// next to nothing where something stands between. The shares sum to one.
struct Round {
    std::array<std::size_t, 8> at{};
    std::array<float, 8> share{};
};
[[nodiscard]] Round roundOf(const Volume& volume, const Vector3& point) noexcept;

/// The light at `point`, along the box's axes, on a surface facing `normal`:
/// from the eight places round it, `terms` each place's, without those that
/// something stands before.
[[nodiscard]] Vector3
lightAt(const Volume& volume, std::span<const Terms> terms, const Vector3& point, const Vector3& normal) noexcept;

} // namespace rawframe::light_volume
