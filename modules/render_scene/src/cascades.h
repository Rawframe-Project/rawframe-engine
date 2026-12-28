#pragma once

// The sun's shadow cascades: each slice of the view's
// depth fitted with a square seen from the sun, its texels snapped to the
// World's, so the shadows hold still as the eye moves.

#include "lights.h"
#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <array>
#include <cstddef>
#include <span>

namespace rawframe::render_scene {

/// Fits `settings.cascades` slices of the view from `near` to the shadows'
/// distance, split between uniform and logarithmic by its blend, each a
/// sphere about the view's axis seen from `toSun`, into `shadows`; `axes`
/// are the view's right, up, and forward, `half` its half vertical angle. None
/// goes farther than `ahead`, past which the view shows nothing.
void fitCascades(const ShadowSettings& settings,
                 const Vector& toSun,
                 const SceneCamera& camera,
                 const std::array<Vector, 3>& axes,
                 float half,
                 float aspect,
                 float near,
                 float ahead,
                 SceneShadows& shadows);

/// A part of the World whose shadows a cascade holds: of a view, from one
/// distance ahead of its eye to another, or a box about what asks for them out
/// of view. The cascade's square is a good deal wider, so that it need not turn
/// with the eye; what throws its shadow past these parts is not asked for.
class ShadowedSlice {
public:
    /// Of what `camera` sees from `from` to `to`, relative to `eye`; `margin` is
    /// how far off a surface its shadow is still asked.
    ShadowedSlice(const Vector& toSun,
                  const SceneCamera& camera,
                  const std::array<double, 3>& eye,
                  float from,
                  float to,
                  float margin) noexcept;

    /// Of all between `least` and `most`, relative to the eye.
    ShadowedSlice(const Vector& toSun, const Vector& least, const Vector& most, float margin) noexcept;

    /// Whether the shadow of `caster` may fall into it: no way across the
    /// sunlight parts the two.
    [[nodiscard]] bool shadowedBy(const ShadowCandidate& caster) const noexcept;
    /// The same of what lies within a sphere.
    [[nodiscard]] bool shadowedBy(const Vector& center, float radius) const noexcept;

private:
    /// Its ways across the sunlight, once its corners are known, one for each of
    /// its `edges`.
    void measure(const std::array<Vector, 6>& edges) noexcept;
    /// How far it reaches along a way, the least and the most.
    [[nodiscard]] std::array<float, 2> reachAlong(const Vector& way) const noexcept;

    std::array<Vector, 8> corners_{};
    /// Across the sunlight and one of its own edges each, and its reach there.
    std::array<Vector, 6> ways_{};
    std::array<std::array<float, 2>, 6> reach_{};
    /// The way the light goes, and how far that is the last of it.
    Vector light_{};
    float last_ = 0;
    float margin_ = 0;
};

/// Adds to `shadows` what `candidate` casts into the square of `cascade`, one
/// of its own, where a shadow may fall into one of `parts`: no more casters
/// than `room`, those past it counted.
void castInto(const ShadowCascade& cascade,
              std::span<const ShadowedSlice> parts,
              const ShadowCandidate& candidate,
              std::size_t room,
              SceneShadows& shadows);

} // namespace rawframe::render_scene
