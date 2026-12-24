#pragma once

// What a camera's lens and the eye behind it make of the light, as a frame has
// it: the bloom and the local exposure.

#include "rawframe/render_scene/components.h"

#include <optional>

namespace rawframe::render_scene {

/// The bloom: whether the view has it, how much of the
/// spread light is mixed with the light as it is (up to one), and how
/// bright light must be to spread, as the exposure scales it: nought for
/// all, and above that what spreads is added.
struct SceneBloom {
    bool enabled = false;
    float intensity = 0;
    float threshold = 0;

    friend bool operator==(const SceneBloom&, const SceneBloom&) = default;
};

/// The bloom a camera's `Bloom` asks for, made sound: none for an
/// intensity not finite or not above nought, or a threshold not finite.
[[nodiscard]] SceneBloom bloomOf(const std::optional<Bloom>& asked) noexcept;

/// The local exposure: whether the view has it, and how far places darker
/// than middle grey are lifted toward it and brighter ones lowered, fractions.
struct SceneLocalExposure {
    bool enabled = false;
    float shadows = 0;
    float highlights = 0;

    friend bool operator==(const SceneLocalExposure&, const SceneLocalExposure&) = default;
};

/// The local exposure a camera's `LocalExposure` asks for, made sound: at most
/// `kMostLocalExposure` of each, and none for a value not finite or for neither
/// above nought.
inline constexpr float kMostLocalExposure = 0.9F;
[[nodiscard]] SceneLocalExposure localExposureOf(const std::optional<LocalExposure>& asked) noexcept;

} // namespace rawframe::render_scene
