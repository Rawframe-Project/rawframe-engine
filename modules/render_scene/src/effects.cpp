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

std::array<float, 3> sunArriving(double height, const std::array<float, 3>& toSun, float haze) noexcept {
    // What a meter of the air at the sea takes of red, green and blue light, a 2.7th
    // as much every 8,000 meters up; what a haze so deep takes, thinning over 1,200;
    // and the ozone's most, 25,000 meters up and none 15,000 from there (Bruneton and
    // Neyret 2008, Hillaire 2020).
    constexpr std::array<double, 3> kAir = {5.802e-6, 13.558e-6, 33.1e-6};
    const double kHaze = (std::isfinite(haze) ? std::clamp(haze, 0.0F, 2.0F) : 0.0F) / 1200.0;
    constexpr std::array<double, 3> kOzone = {0.650e-6, 1.881e-6, 0.085e-6};
    constexpr double kEarth = 6'360'000;
    constexpr double kTop = kEarth + 60'000;
    constexpr double kSunHalf = 0.00465;
    constexpr int kSteps = 32;
    const double kAt = kEarth + std::clamp(std::isfinite(height) ? height : 0.0, 0.0, 59'000.0);
    const double kStraight = std::asin(std::clamp(std::isfinite(toSun[1]) ? toSun[1] : 0.0F, -1.0F, 1.0F));
    // The air bends the sun's light down to the ground, by half a degree with the sun on
    // the horizon (Saemundsson 1986), and the less the thinner it is. Without that what
    // arrives of a sun a degree up is half of what is measured.
    constexpr double kDegree = std::numbers::pi / 180;
    const double kUpBy = std::max(kStraight / kDegree, -1.0);
    const double kMiddle = kStraight + ((1.02 / 60) * kDegree * std::exp(-(kAt - kEarth) / 8000) /
                                        std::tan((kUpBy + (10.3 / (kUpBy + 5.11))) * kDegree));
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

namespace {

/// How much of the light of a sun `up` over the level (the sine of its height) each of
/// the heaps gets that hide `cover` of the sky, by a surface that faces it. What they
/// take of it together is what they shade of the level ground: all of it is the sine,
/// and heaps 0.6 as high as wide throw shadows on what lies between them the farther
/// the lower the sun. So a heap by itself stands in the sun with its side, and a closed
/// cover has no sides. It is never quite level, 0.1 on the mean; and a sun beneath it
/// shines on it from below.
///
/// What goes into one of many comes out below or above and not by its sides: those get
/// it back from the others. So under a closed cover more of the sun comes through each,
/// as much as a quarter of what fell on it, by any height of the sun.
///
/// Both 0.6 here and the 0.65 of `heapsAroundOf` are fitted: with them what a cover
/// would leave of a clear sky's light on level ground is within 0.07 of the 1 - 0.75 N^3.4
/// that Kasten and Czeplak measured for a share N of the sky (Solar Energy 24, 1980),
/// with the sun at 15, 35 and 60 degrees.
float heapsShareOf(float cover, float up) noexcept {
    const float kCover = std::clamp(cover, 0.001F, 0.999F);
    const float kLevel = std::sqrt(std::max(1 - (up * up), 0.0F));
    const float kRises = std::hypot(up, 0.1F);
    const float kShaded = 1 - std::pow(1 - kCover, 1 + (0.6F * kLevel / kRises));
    return std::min(kRises * kShaded / kCover, 1.0F) * (1 + (0.6F * kCover));
}

/// How much of the sky's light the heaps get that hide `cover` of it. One by itself has
/// it from all around, and the under side of a closed cover only what comes through, no
/// more of it than of the sun's. Fitted as above.
float heapsAroundOf(float cover) noexcept {
    return 1 - (0.65F * cover * cover * cover);
}

/// What the shaded side of a heap has and its lit one, as many times what heaps have on
/// the mean that hide `cover` of the sky and get `share` each. A low sun does not dim all
/// of them alike: it reaches the few edges that face it past the others, and hardly their
/// backs. So the lit side has as much as a surface that faces the sun, and a little for
/// what comes back to it, as long as there is enough for that; and the other the rest.
///
/// `clouds.slang` tells how far a place is on either by two looks along the sun's way.
/// `kReached` is the mean of that over the heaps and `kMean` what they gave on the mean
/// when the numbers above were fitted, both by the noise's own spread.
std::array<float, 2> heapsSidesOf(float cover, float share) noexcept {
    const float kCover2 = cover * cover;
    const float kReached = 0.42F * std::pow(1 - cover, 1.6F);
    const float kMean = 0.72F - (0.38F * cover) - (0.06F * kCover2 * kCover2 * kCover2 * kCover2);
    const float kLit = std::min(1.15F, share * kMean / std::max(kReached, 1e-4F));
    return {std::max(((share * kMean) - (kLit * kReached)) / (1 - kReached), 0.0F) / share, kLit / share};
}

/// How much of a sun `up` of whose way is up is seen from `height` meters, where a game
/// names no light above the air and leaves on what it turned under the ground: all of it
/// while the ground sees the whole disc, `width` across, and none once it is under the
/// horizon from there, a degree further down a kilometer up.
float seenFrom(double height, float up, float width) noexcept {
    constexpr double kEarth = 6'360'000;
    const double kHigh = std::clamp(height, 0.0, 59'000.0);
    const auto kDips = static_cast<float>(std::acos(kEarth / (kEarth + kHigh)));
    const float kHalf = std::max(std::isfinite(width) ? std::atan(width / 2) : 0.0F, 0.001F);
    return std::clamp((std::asin(up) + kDips + kHalf) / (kDips + (2 * kHalf)), 0.0F, 1.0F);
}

} // namespace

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
    const float kUp = std::isfinite(lights.toSun[1]) ? std::clamp(lights.toSun[1], -1.0F, 1.0F) : 0.0F;
    const auto kSunAt = [&](double height) {
        const bool kKnown = lights.sunAbove != std::array<float, 3>{};
        std::array<float, 3> light = kKnown ? sunArriving(height, lights.toSun, lights.haze) : lights.sun;
        const float kSeen = kKnown ? 1.0F : seenFrom(height, kUp, lights.sunWidth);
        for (std::size_t channel = 0; channel < light.size(); ++channel) {
            light[channel] *= kTimes * kSeen * (kKnown ? lights.sunAbove[channel] : 1.0F);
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
    const float kShare = heapsShareOf(made.cover, kUp);
    for (float& channel : made.heapsSun) {
        channel *= kShare;
    }
    made.heapsSides = heapsSidesOf(made.cover, kShare);
    made.heapsAround = heapsAroundOf(made.cover);
    made.enabled = made.cover > 0 || made.streaks > 0;
    return made.enabled ? made : SceneClouds{};
}

/// One share for all that is lit, and no shadow of one heap: the sun comes past what of
/// the sky they leave. What they give besides is their light as `clouds.slang` draws it,
/// summed over the whole sky for level ground: `kGives` times that of one that faces the
/// sun, and `skyThrough` of the sky's, both fitted by the noise's own spread. All of it
/// together is within a tenth of Kasten and Czeplak's rule. So the sun's path on the sea,
/// the shadows and the glow go as its disc goes, and a broken cover leaves the ground
/// nearly as light as a clear sky.
void lightUnder(SceneLights& lights, const SceneClouds& clouds) noexcept {
    if (!clouds.enabled || !(clouds.cover > 0)) {
        return;
    }
    const float kCover = std::min(clouds.cover, 1.0F);
    const float kCover2 = kCover * kCover;
    const float kGives = kCover * (0.64F - (0.42F * kCover) - (0.065F * kCover2 * kCover2 * kCover2));
    const float kOnGround = std::max(lights.toSun[1], 0.0F) / std::numbers::pi_v<float>;
    lights.sunThrough = 1 - kCover;
    lights.skyThrough = 1 - (0.16F * kCover) - (0.595F * kCover2 * kCover2);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        const float kClear = (lights.sun[channel] * kOnGround) + lights.sky[channel];
        lights.clouds[channel] = clouds.albedo[channel] * clouds.heapsSun[channel] * kGives / std::numbers::pi_v<float>;
        lights.sun[channel] *= lights.sunThrough;
        lights.halo[channel] *= lights.sunThrough;
        const float kAbove = (lights.sky[channel] * lights.skyThrough) + lights.clouds[channel];
        const float kLeft = (lights.sun[channel] * kOnGround) + kAbove;
        lights.ground[channel] *= kClear > 0 ? kLeft / kClear : 1.0F;
        if (lights.clear.has_value()) {
            // What the surfaces take of the clear sky's picture goes by this light now.
            lights.clear->ground[channel] = lights.ground[channel] / kAbove;
        }
    }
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
