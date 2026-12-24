#include "rawframe/render_scene/scene.h"
#include "space.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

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
        .albedo = colorOf(asked->color),
        .glow = std::clamp(kFinite(asked->glow), 0.0F, 0.95F)};
    made.enabled = (made.extinction[0] > 0 || made.extinction[1] > 0) && std::isfinite(made.above);
    return made.enabled ? made : SceneAir{};
}

SceneStars starsOf(const std::optional<Stars>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->luminance) || asked->luminance <= 0 || asked->count == 0) {
        return {};
    }
    // Of a face's cells about half hold a star, so that they stand as thick
    // everywhere: π times the side's square over the six. More than a
    // million would be smaller than their cells' pixels.
    const double kCount = std::min(asked->count, 1'000'000U);
    return SceneStars{.luminance = asked->luminance,
                      .side =
                          std::max(static_cast<std::uint32_t>(std::lround(std::sqrt(kCount / std::numbers::pi))), 1U),
                      .twinkle = std::isfinite(asked->twinkle) ? std::clamp(asked->twinkle, 0.0F, 1.0F) : 0.0F};
}

SceneClouds cloudsOf(const std::optional<Clouds>& asked,
                     const std::array<double, 3>& eye,
                     const std::array<double, 2>& drift) noexcept {
    const auto kFinite = [](float value) {
        return std::isfinite(value) ? value : 0.0F;
    };
    if (!asked.has_value() || !std::isfinite(asked->size) || asked->size <= 0) {
        return {};
    }
    const double kSize = std::max(asked->size, 1.0F);
    const float kWindX = kFinite(asked->windX);
    const float kWindZ = kFinite(asked->windZ);
    // Where the eye is among the heaps, wound back over a stretch far longer
    // than any session drifts, where a float still holds a pixel.
    constexpr double kStretch = 65536;
    const auto kPlaced = [&](double along, double went) {
        const double kAt = std::fmod((along - went) / kSize, kStretch);
        return std::isfinite(kAt) ? static_cast<float>(kAt) : 0.0F;
    };
    const float kSpeed = std::hypot(kWindX, kWindZ);
    SceneClouds made{.cover = std::clamp(kFinite(asked->cover), 0.0F, 1.0F),
                     .streaks = std::clamp(kFinite(asked->streaks), 0.0F, 1.0F),
                     // Never less than a twentieth of a heap over the eye.
                     .above = static_cast<float>(std::clamp((kFinite(asked->height) - eye[1]) / kSize, 0.05, 1000.0)),
                     .place = {kPlaced(eye[0], drift[0]), kPlaced(eye[2], drift[1])},
                     // From the ground's dusk to a noon up there, at most.
                     .sunlight = std::clamp(kFinite(asked->sunlight), 0.0F, 1e6F),
                     .albedo = colorOf(asked->color)};
    if (kSpeed > 0 && std::isfinite(kSpeed)) {
        made.wind = {kWindX / kSpeed, kWindZ / kSpeed};
    }
    made.enabled = made.cover > 0 || made.streaks > 0;
    return made.enabled ? made : SceneClouds{};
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
