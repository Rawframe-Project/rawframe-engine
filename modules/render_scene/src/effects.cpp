#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <algorithm>
#include <cmath>

namespace rawframe::render_scene {

SceneAir airOf(const std::optional<Fog>& asked, double eyeHeight) noexcept {
    if (!asked.has_value()) {
        return {};
    }
    // Koschmieder's: a fiftieth of the contrast is left after a visibility
    // of ln 50 over the extinction. None shorter than a centimeter.
    const auto kExtinction = [](float sees) {
        return std::isfinite(sees) && sees > 0 ? 3.912023F / std::max(sees, 0.01F) : 0.0F;
    };
    const auto kThinning = [](float depth) {
        return std::isfinite(depth) && depth > 0 ? 1 / std::max(depth, 0.01F) : 0.0F;
    };
    const auto kFinite = [](float value) {
        return std::isfinite(value) ? value : 0.0F;
    };
    SceneAir made{
        .extinction = {kExtinction(asked->visibility), kExtinction(asked->mist)},
        .thinning = {kThinning(asked->depth), kThinning(asked->mistDepth)},
        // None is a million meters from its height: what the shaders
        // take across it stays a number.
        .above = static_cast<float>(std::clamp(eyeHeight - static_cast<double>(kFinite(asked->height)), -1e6, 1e6)),
        .start = std::max(kFinite(asked->start), 0.0F),
        .ease = std::max(kFinite(asked->ease), 0.0F),
        .albedo = colorOf(asked->color),
        .glow = std::clamp(kFinite(asked->glow), 0.0F, 0.95F)};
    made.enabled = (made.extinction[0] > 0 || made.extinction[1] > 0) && std::isfinite(made.above);
    return made.enabled ? made : SceneAir{};
}

SceneOcclusion occlusionOf(const std::optional<AmbientOcclusion>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->radius) || !std::isfinite(asked->intensity) || asked->radius <= 0 ||
        asked->intensity <= 0) {
        return {};
    }
    return SceneOcclusion{.enabled = true,
                          .radius = std::clamp(asked->radius, 0.01F, 10.0F),
                          .intensity = std::min(asked->intensity, 4.0F)};
}

ShadowSettings shadowsOf(const std::optional<SunShadows>& asked, const ShadowSettings& settings) noexcept {
    ShadowSettings made = settings;
    if (!asked.has_value() || !std::isfinite(asked->distance) || asked->distance <= 0) {
        return made;
    }
    // As far as the client's own setting may say.
    made.distance = std::clamp(asked->distance, 1.0F, 10000.0F);
    made.first = std::isfinite(asked->first) ? std::clamp(asked->first, 0.0F, made.distance) : 0.0F;
    return made;
}

SceneBloom bloomOf(const std::optional<Bloom>& asked) noexcept {
    // A threshold that is no number is none that light can pass, and not the
    // nought that spreads it all.
    if (!asked.has_value() || !std::isfinite(asked->intensity) || asked->intensity <= 0 ||
        !std::isfinite(asked->threshold)) {
        return {};
    }
    return SceneBloom{
        .enabled = true, .intensity = std::min(asked->intensity, 1.0F), .threshold = std::max(asked->threshold, 0.0F)};
}

SceneScreenReflections reflectionsOf(const std::optional<ScreenSpaceReflections>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->distance) || asked->distance <= 0) {
        return {};
    }
    return SceneScreenReflections{.enabled = true, .distance = std::clamp(asked->distance, 0.1F, 100.0F)};
}

SceneMotionBlur motionBlurOf(const std::optional<MotionBlur>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->shutter) || asked->shutter <= 0) {
        return {};
    }
    return SceneMotionBlur{.enabled = true, .shutter = std::min(asked->shutter, 1.0F)};
}

SceneDepthOfField depthOfFieldOf(const std::optional<DepthOfField>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->focus) || asked->focus <= 0 || !std::isfinite(asked->aperture) ||
        asked->aperture <= 0) {
        return {};
    }
    return SceneDepthOfField{.enabled = true,
                             .focus = std::clamp(asked->focus, 0.1F, 10'000.0F),
                             .aperture = std::clamp(asked->aperture, 0.5F, 64.0F)};
}

SceneContactShadows contactShadowsOf(const std::optional<ContactShadows>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->length) || asked->length <= 0) {
        return {};
    }
    return SceneContactShadows{.enabled = true, .length = std::clamp(asked->length, 0.01F, 10.0F)};
}

} // namespace rawframe::render_scene
