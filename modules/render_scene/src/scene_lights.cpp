#include "rawframe/render_scene/clear_sky.h"
#include "rawframe/render_scene/scene.h"
#include "scene_state.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace rawframe::render_scene {

namespace {

/// A clear sky's color, sRGB: the sky's default.
constexpr std::uint32_t kClearSky = 0x8FB8EBFF;
/// The default ground's albedo, sRGB: a fifth, near the Earth's land's.
constexpr std::uint32_t kGround = 0x7C7C7CFF;
/// The angle the Sun's disc spans seen from the Earth, in radians, the
/// default sun's; and the most a sun's may, twenty degrees.
constexpr float kSunAngle = 0.0093F;
constexpr float kMostSunAngle = 0.35F;
/// How bright the sun's disc is on the average beside its middle, dimming to
/// its edge as 0.4 + 0.6 cos (sky.slang); and the most its middle is times as
/// bright, in candela per square meter, as its light is in lux: a disc of a
/// thousandth the sun's width.
constexpr float kLimb = 0.8F;
constexpr float kMostDisc = 1.9e10F;

} // namespace

void Scene::State::lights() {
    const Sun kSun = sunNow.value_or(Sun{.directionX = -0.3F,
                                         .directionY = -1.0F,
                                         .directionZ = -0.4F,
                                         .illuminance = 100000,
                                         .color = 0xFFFFFFFF,
                                         .angle = kSunAngle});
    const Vector kToSun = normalized({-kSun.directionX, -kSun.directionY, -kSun.directionZ});
    const Vector kSunColor = colorOf(kSun.color);
    const float kHaze = clearSkyNow.has_value() ? clearSkyNow->haze : SceneLights{}.haze;
    // Named above the air, it comes to the ground as the air and the ground let it.
    const float kAboveAir = std::isfinite(kSun.above) ? std::clamp(kSun.above, 0.0F, 1e6F) : 0.0F;
    const Vector kArrives = kAboveAir > 0 ? sunArriving(0, kToSun, kHaze) : Vector{1, 1, 1};
    // A clear day's sky: its light, and its blue. One worked out from the sun has no light
    // of its own unless the game gives it some.
    const bool kWorkedOut = clearSkyNow.has_value() && kAboveAir > 0 && skyNow.value_or(Sky{}).environment == 0;
    const Sky kSky =
        skyNow.value_or(Sky{.luminance = kWorkedOut ? 0.0F : 5000.0F, .color = kClearSky, .ground = kGround});
    const Vector kSkyColor = colorOf(kSky.color);
    const float kNamed = kAboveAir > 0 ? kAboveAir : kSun.illuminance;
    const float kIlluminance = std::isfinite(kNamed) ? std::max(kNamed, 0.0F) : 0.0F;
    const float kLuminance = std::isfinite(kSky.luminance) ? std::max(kSky.luminance, 0.0F) : 0.0F;
    frame.lights = SceneLights{
        .toSun = kToSun,
        .sun = {kSunColor[0] * kIlluminance * kArrives[0],
                kSunColor[1] * kIlluminance * kArrives[1],
                kSunColor[2] * kIlluminance * kArrives[2]},
        .sky = {kSkyColor[0] * kLuminance, kSkyColor[1] * kLuminance, kSkyColor[2] * kLuminance},
        .sunWidth = 2 * std::tan(std::clamp(std::isfinite(kSun.angle) ? kSun.angle : 0.0F, 0.0F, kMostSunAngle) / 2),
        .sunAbove = {kSunColor[0] * kAboveAir, kSunColor[1] * kAboveAir, kSunColor[2] * kAboveAir},
        .environment = kSky.environment,
        .haze = kHaze,
        .graded = gradedSky};
    if (kWorkedOut) {
        takeClearSky();
    }
    // The ground, level and unshadowed: what reaches it, the sun's at
    // its height and the whole upper sky's (π times its luminance),
    // given back evenly by its albedo.
    const Vector kAlbedo = colorOf(kSky.ground);
    const float kSunOnGround = std::max(kToSun[1], 0.0F) / std::numbers::pi_v<float>;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        frame.lights.ground[channel] =
            kAlbedo[channel] * ((frame.lights.sun[channel] * kSunOnGround) + frame.lights.sky[channel]);
        if (frame.lights.clear.has_value()) {
            frame.lights.clear->ground[channel] = frame.lights.ground[channel] / frame.lights.sky[channel];
        }
    }
    // A light is finite and not below nought, or none.
    const auto kSound = [](float value) {
        return std::isfinite(value) ? std::max(value, 0.0F) : 0.0F;
    };
    if (skyLightNow.has_value()) {
        frame.lights.skyShare = kSound(skyLightNow->share);
        const float kGiven = kSound(skyLightNow->luminance);
        const Vector kAbove = colorOf(skyLightNow->above);
        const Vector kBelow = colorOf(skyLightNow->below);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            frame.lights.above[channel] = kAbove[channel] * kGiven;
            frame.lights.below[channel] = kBelow[channel] * kGiven;
        }
    }
    if (skyChangeNow.has_value() && skyChangeNow->environment != 0) {
        frame.lights.nextEnvironment = skyChangeNow->environment;
        frame.lights.nextShare = std::min(kSound(skyChangeNow->share), 1.0F);
    }
    if (sunDiscNow.has_value()) {
        const float kSpread = kSound(sunDiscNow->spread);
        // The disc's middle, whose light over all the disc is the sun's: that
        // over the disc's solid angle, and over the four fifths of the middle
        // that a disc dimming to its edge has on the average. One as wide as
        // nothing is not seen.
        const float kHalf = frame.lights.sunWidth / 2;
        const float kDisc = std::numbers::pi_v<float> * kHalf * kHalf * kLimb;
        const float kShare = kDisc > 0 ? std::min(kSound(sunDiscNow->share) / kDisc, kMostDisc) : 0;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            frame.lights.disc[channel] = frame.lights.sun[channel] * kShare;
            // A glow no wider than nought is none. It comes through the air as the sun does.
            frame.lights.halo[channel] =
                kSpread > 0 ? kSunColor[channel] * kArrives[channel] * kSound(sunDiscNow->halo) : 0;
        }
        frame.lights.haloSpread = kSpread;
    }
}

/// The sky as the air makes it of the sun's light, over what it has of its own: `sky` is
/// then its mean, and the picture's light is told beside that, so that whatever goes by
/// the sky's light goes by this one's.
void Scene::State::takeClearSky() {
    SceneSky made = skies->about(clearSkyNow->haze, frame.lights.toSun);
    const Vector kMean = meanOf(made);
    Vector light{};
    float most = 0;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        light[channel] = (kMean[channel] * frame.lights.sunAbove[channel]) + frame.lights.sky[channel];
        most = std::max(most, light[channel]);
    }
    if (!(most > 0)) {
        return;
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        // A color that is not there has nothing beside which to tell its light.
        light[channel] = std::max(light[channel], most * 1e-3F);
        made.by[channel] = frame.lights.sunAbove[channel] / light[channel];
        made.night[channel] = frame.lights.sky[channel] / light[channel];
    }
    frame.lights.sky = light;
    frame.lights.clear = std::move(made);
}

} // namespace rawframe::render_scene
