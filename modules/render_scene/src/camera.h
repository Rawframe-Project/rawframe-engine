#pragma once

// A camera as the scene uses it: its metering made sound, and
// the eye's axes (the view's geometry) and matrix products its
// matrices are made with.

#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>

namespace rawframe::render_scene {

/// The camera's metering made sound: off when it asks for none, a
/// value is not finite, or its maximum is not above its minimum (a camera's
/// meter not yet set is all nought); the rates not negative, the fractions
/// within nought and one with low below high, the middle's weight within
/// nought and one, and the seconds since the frame drawn last,
/// `unmetered` of them before the camera's own, at most a quarter.
[[nodiscard]] SceneMetering meteringOf(const SceneCamera& camera, float unmetered) noexcept;

/// `left` times `right`, column-major.
[[nodiscard]] Matrix times(const Matrix& left, const Matrix& right) noexcept;

/// The eye's axes, by the view's geometry: right, up, forward.
[[nodiscard]] std::array<Vector, 3> axesOf(float yaw, float pitch) noexcept;
/// The camera's axes: its orientation's where it has one, else its
/// yaw's and pitch's.
[[nodiscard]] std::array<Vector, 3> axesOf(const SceneCamera& camera) noexcept;
/// The quaternion of a turn whose axes are `right`, `up`, and `back`.
[[nodiscard]] std::array<float, 4> quaternionOf(const Vector& right, const Vector& up, const Vector& back) noexcept;
/// Where `local`, a point in a headset's local space, is in the World: the
/// play space's origin the player's eye and its heading the player's yaw.
[[nodiscard]] std::array<double, 3> inPlaySpace(const SceneCamera& player, const std::array<float, 3>& local) noexcept;
/// Whether the camera's orientation, if it has one, is a quaternion of
/// finite parts and about unit length.
[[nodiscard]] bool orientationSound(const SceneCamera& camera) noexcept;
/// Whether the camera sees anything: its place, aim and lens finite, the
/// lens open and its near plane before it.
[[nodiscard]] bool seesOf(const SceneCamera& camera) noexcept;

} // namespace rawframe::render_scene
