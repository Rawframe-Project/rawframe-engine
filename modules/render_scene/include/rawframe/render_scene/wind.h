#pragma once

// The World's wind as what is drawn takes it: the one formula its gusts
// follow, which steam, leaves and grass share, so a gust that bends the
// grass carries the smoke over it. The device's `windAt`
// (render_scene_gpu's shaders/material.slang) is the same formula,
// and a drawn test holds the two together.
//
// A gust is a pattern lying on the ground, carried along by the wind. How
// far it was carried, the drift, is summed on the client over the presented
// time: a change of wind bends its way and never makes it jump. It wraps at
// kWindWrap, where the pattern repeats, so the wrap does not show. It begins
// as if the wind had blown so since the World began, so every client has the
// same gusts of a wind that never changed; one that joined after a change has
// others. So the drift is for drawing alone; the World holds the wind's
// velocity and gusts, which the server reads too.

#include "rawframe/render_scene/air.h"
#include "rawframe/render_scene/components.h"

#include <array>
#include <optional>
#include <vector>

namespace rawframe::render_scene {

/// The meters the drift wraps at. What a material moves by the drift has to
/// repeat over a whole fraction of them, or it jumps at the wrap.
inline constexpr float kWindWrap = 4096;

/// The wind of a presented moment: its velocity in meters a second along
/// the World's X and Z, how far its gusts swing it, nought to one, how many
/// meters apart they lie, a whole fraction of kWindWrap, and its drift in
/// meters, each axis from nought to below kWindWrap. The drift is a sum over
/// every frame, which in a float would stray by meters within the hour.
struct SceneWind {
    std::array<float, 2> velocity{};
    float gust = 0;
    float gustSize = kWindWrap;
    std::array<double, 2> drift{};
    /// What the World's sources move besides (`MovedAir`).
    std::vector<AirPiece> moved{};

    friend bool operator==(const SceneWind&, const SceneWind&) = default;
};

/// The wind `now` names, its gusts where it had carried them had it blown so
/// for `seconds`: what is not a number is nought, its size held from a meter
/// to kWindWrap and rounded to where the pattern repeats.
[[nodiscard]] SceneWind windFrom(const Wind& now, double seconds) noexcept;

/// The wind `seconds` of presented time after `before`, where the World names
/// `now`: its velocity and its gusts' swing go over to what is named within
/// about a second, however many frames that takes, so what bends to it does
/// not jump. The gusts' size is `now`'s at once.
[[nodiscard]] SceneWind windAfter(const SceneWind& before, const Wind& now, double seconds) noexcept;

/// The wind one client draws a World in, from frame to frame.
class CarriedWind {
public:
    /// The wind at `seconds` of the World's presented time, where the World
    /// names `named`: the first is taken whole, and so is any in an edited
    /// World, whose time stands, and after the time went back, as a replay's
    /// does; from then on it changes as `windAfter` has it, and one no longer
    /// named dies down.
    const SceneWind& at(const std::optional<Wind>& named, double seconds, bool edited) noexcept;

private:
    SceneWind wind_;
    /// The World's time `wind_` was carried to, once it was given one.
    std::optional<double> at_;
};

/// How far one client's clouds were carried, from frame to frame, in meters
/// along the World's X and Z.
class CarriedClouds {
public:
    /// How far at `seconds` of the World's presented time, where the World
    /// names `named`: the first as if their wind had blown so since the World
    /// began, and so in an edited World and after the time went back; from
    /// then on by the wind of each frame, so another turns them where they
    /// are. Not wrapped: a double holds a storm's way for longer than any
    /// World stands.
    const std::array<double, 2>& at(const std::optional<Clouds>& named, double seconds, bool edited) noexcept;

private:
    std::array<double, 2> drift_{};
    std::optional<double> at_;
};

/// The wind's velocity at `x` and `z` of the World, along X and Z: the
/// steady velocity, stronger in a gust and weaker between two, never turned.
[[nodiscard]] std::array<float, 2> windAt(const SceneWind& wind, double x, double z) noexcept;

} // namespace rawframe::render_scene
