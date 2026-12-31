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

std::array<float, 3> sunArriving(double height, const std::array<float, 3>& toSun) noexcept {
    // What a meter of the air at the sea takes of red, green and blue light, a 2.7th
    // as much every 8,000 meters up; what a haze 0.1 deep takes, thinning over 1,200;
    // and the ozone's most, 25,000 meters up and none 15,000 from there (Bruneton and
    // Neyret 2008, Hillaire 2020).
    constexpr std::array<double, 3> kAir = {5.802e-6, 13.558e-6, 33.1e-6};
    constexpr double kHaze = 0.1 / 1200;
    constexpr std::array<double, 3> kOzone = {0.650e-6, 1.881e-6, 0.085e-6};
    constexpr double kEarth = 6'360'000;
    constexpr double kTop = kEarth + 60'000;
    constexpr double kSunHalf = 0.00465;
    constexpr int kSteps = 32;
    const double kAt = kEarth + std::clamp(std::isfinite(height) ? height : 0.0, 0.0, 59'000.0);
    const double kMiddle = std::asin(std::clamp(std::isfinite(toSun[1]) ? toSun[1] : 0.0F, -1.0F, 1.0F));
    std::array<double, 3> arrives{};
    double whole = 0;
    // Its disc in five bands, so that it sets by and by.
    for (const double kBand : {-0.8, -0.4, 0.0, 0.4, 0.8}) {
        const double kWide = std::sqrt(1 - (kBand * kBand));
        whole += kWide;
        const double kUp = std::sin(kMiddle + (kBand * kSunHalf));
        if (kUp < 0 && kAt * std::sqrt(1 - (kUp * kUp)) < kEarth) {
            continue;
        }
        const double kFar = (-kAt * kUp) + std::sqrt((kTop * kTop) - (kAt * kAt * (1 - (kUp * kUp))));
        const double kStep = kFar / kSteps;
        std::array<double, 3> taken{};
        for (int step = 0; step < kSteps; ++step) {
            const double kAlong = (step + 0.5) * kStep;
            const double kHigh = std::sqrt((kAt * kAt) + (kAlong * kAlong) + (2 * kAt * kAlong * kUp)) - kEarth;
            const double kThin = std::exp(-kHigh / 8000);
            const double kHazy = kHaze * std::exp(-kHigh / 1200);
            const double kOzonous = std::max(1 - (std::abs(kHigh - 25'000) / 15'000), 0.0);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                taken[channel] += ((kAir[channel] * kThin) + kHazy + (kOzone[channel] * kOzonous)) * kStep;
            }
        }
        for (std::size_t channel = 0; channel < 3; ++channel) {
            arrives[channel] += kWide * std::exp(-taken[channel]);
        }
    }
    return {static_cast<float>(arrives[0] / whole),
            static_cast<float>(arrives[1] / whole),
            static_cast<float>(arrives[2] / whole)};
}

SceneClouds cloudsOf(const std::optional<Clouds>& asked,
                     const std::array<double, 3>& eye,
                     const std::array<double, 2>& drift,
                     const SceneLights& lights) noexcept {
    const auto kFinite = [](float value) {
        return std::isfinite(value) ? value : 0.0F;
    };
    if (!asked.has_value() || !std::isfinite(asked->size) || asked->size <= 0) {
        return {};
    }
    const double kSize = std::max(asked->size, 1.0F);
    // Where the eye is among the heaps, within what a double holds to far
    // less than a pixel: 30,000 years of a storm.
    constexpr double kFarthest = 1099511627776;
    const auto kPlaced = [&](double along, double went) {
        const double kAt = std::fmod((along - went) / kSize, kFarthest);
        return std::isfinite(kAt) ? kAt : 0.0;
    };
    // Never less than a twentieth of a heap over the eye.
    const auto kAbove = [&](double height) {
        return static_cast<float>(std::clamp((height - eye[1]) / kSize, 0.05, 4000.0));
    };
    const double kHeight = kFinite(asked->height);
    const float kBearing = kFinite(asked->bearing);
    // The sun's light above the air as it comes down to a layer, or what the ground
    // has where the game names none, as many times as asked.
    const float kTimes = std::clamp(kFinite(asked->sunlight), 0.0F, 1e6F);
    const auto kSunAt = [&](double height) {
        std::array<float, 3> light = lights.sunAbove > 0 ? sunArriving(height, lights.toSun) : lights.sun;
        for (float& channel : light) {
            channel *= kTimes * (lights.sunAbove > 0 ? lights.sunAbove : 1.0F);
        }
        return light;
    };
    SceneClouds made{.cover = std::clamp(kFinite(asked->cover), 0.0F, 1.0F),
                     .streaks = std::clamp(kFinite(asked->streaks), 0.0F, 1.0F),
                     .above = kAbove(kHeight),
                     .streaksAbove = kAbove(kHeight * 4),
                     .place = {kPlaced(eye[0], drift[0]), kPlaced(eye[2], drift[1])},
                     .along = {std::cos(kBearing), std::sin(kBearing)},
                     .heapsSun = kSunAt(kHeight),
                     .streaksSun = kSunAt(kHeight * 4),
                     .albedo = colorOf(asked->color)};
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

SceneLocalExposure localExposureOf(const std::optional<LocalExposure>& asked) noexcept {
    if (!asked.has_value() || !std::isfinite(asked->shadows) || !std::isfinite(asked->highlights) ||
        (asked->shadows <= 0 && asked->highlights <= 0)) {
        return {};
    }
    return SceneLocalExposure{.enabled = true,
                              .shadows = std::clamp(asked->shadows, 0.0F, kMostLocalExposure),
                              .highlights = std::clamp(asked->highlights, 0.0F, kMostLocalExposure)};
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
