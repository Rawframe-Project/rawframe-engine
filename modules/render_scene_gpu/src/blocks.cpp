#include "blocks.h"

#include "rawframe/base/color.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// The light an EV100 exposes to one: a sensor's saturation at
/// 1.2 times two to the EV100.
float factorOf(float ev100) noexcept {
    return 1.0F / (1.2F * std::exp2(ev100));
}

/// A time in seconds as its whole seconds and the fraction left:
/// a float holds each finely where it would hold their sum coarsely once
/// a game has run for days.
std::array<float, 2> split(double seconds) noexcept {
    const double kWhole = std::floor(seconds);
    return {static_cast<float>(kWhole), static_cast<float>(seconds - kWhole)};
}

} // namespace

ExposureBlock exposureOf(float ev100) noexcept {
    return {.value = {ev100, factorOf(ev100), 0, 0}};
}

PictureBlock pictureOf(const render_scene::SceneFrame& frame) noexcept {
    const render_scene::SceneGrading& kGrade = frame.grading;
    PictureBlock block;
    for (std::size_t row = 0; row < 3; ++row) {
        block.balance[row] = {kGrade.balance[row * 3], kGrade.balance[(row * 3) + 1], kGrade.balance[(row * 3) + 2], 0};
    }
    block.slope = {kGrade.slope[0], kGrade.slope[1], kGrade.slope[2], kGrade.saturation};
    block.offset = {kGrade.offset[0], kGrade.offset[1], kGrade.offset[2], kGrade.contrast};
    block.power = {kGrade.power[0], kGrade.power[1], kGrade.power[2], kGrade.enabled ? 1.0F : 0.0F};
    // What middle grey (0.18) is scaled by for each operator to come out
    // as AgX's 0.1865.
    switch (frame.tonemapper) {
    case render_scene::Tonemapper::Natural:
        block.tonemapper = {-1, 1, 0, 0};
        break;
    case render_scene::Tonemapper::Agx:
        block.tonemapper = {0, 1, 0, 0};
        break;
    case render_scene::Tonemapper::PbrNeutral:
        block.tonemapper = {1, 1.25836F, 0, 0};
        break;
    case render_scene::Tonemapper::Linear:
        block.tonemapper = {2, 1.03614F, 0, 0};
        break;
    case render_scene::Tonemapper::Aces:
        block.tonemapper = {3, 1.50194F, 0, 0};
        break;
    }
    block.display = {frame.dither ? 1.0F : 0.0F, 0, 0, 0};
    return block;
}

MeterBlock meterOf(const render_scene::SceneFrame& frame) noexcept {
    const render_scene::SceneMetering& kMetering = frame.metering;
    const render_scene::AutoExposure& kAsked = kMetering.settings;
    const bool kByHour = !kAsked.flat && kAsked.bright <= kAsked.dark;
    return {.bounds = {kAsked.minimum, kAsked.maximum, kAsked.brighten, kAsked.darken},
            .fractions = {kAsked.low, kAsked.high, kAsked.compensation, kMetering.elapsed},
            .snap = {kMetering.snap ? 1.0F : 0.0F, kAsked.centered, 0, 0},
            .dusk = {kAsked.dark, kAsked.bright, kAsked.darkCompensation, kByHour ? 1.0F : 0.0F}};
}

FrameBlock blockOf(const render_scene::SceneFrame& frame, std::uint32_t width, std::uint32_t height) noexcept {
    FrameBlock block;
    // The projection times the view, column-major; jittered, a point ahead
    // moves right by twice the jitter over the width in clip space, and
    // down likewise, as the distance ahead divides it. A frame not
    // antialiased over time is never jittered.
    render_scene::Matrix jittered = frame.projection;
    if (frame.temporal.enabled) {
        jittered[8] -= 2 * frame.temporal.jitter[0] / static_cast<float>(std::max<std::uint32_t>(width, 1));
        jittered[9] += 2 * frame.temporal.jitter[1] / static_cast<float>(std::max<std::uint32_t>(height, 1));
    }
    for (const auto& [kProjection, kInto] :
         {std::pair{static_cast<const render_scene::Matrix*>(&jittered), &block.viewProjection},
          std::pair{&frame.projection, &block.unjittered}}) {
        for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t row = 0; row < 4; ++row) {
                float sum = 0;
                for (std::size_t k = 0; k < 4; ++k) {
                    sum += (*kProjection)[(k * 4) + row] * frame.view[(column * 4) + k];
                }
                (*kInto)[(column * 4) + row] = sum;
            }
        }
    }
    block.previous = frame.temporal.enabled ? frame.temporal.previousViewProjection : block.unjittered;
    const render_scene::SceneLights& kLights = frame.lights;
    block.toSun = {kLights.toSun[0], kLights.toSun[1], kLights.toSun[2], 0};
    block.sun = {kLights.sun[0], kLights.sun[1], kLights.sun[2], kLights.sunWidth};
    const float kShare = kLights.skyShare;
    block.sky = {kLights.sky[0] * kShare, kLights.sky[1] * kShare, kLights.sky[2] * kShare, 0};
    block.ground = {kLights.ground[0] * kShare, kLights.ground[1] * kShare, kLights.ground[2] * kShare, 0};
    block.above = {kLights.above[0], kLights.above[1], kLights.above[2], 0};
    block.below = {kLights.below[0], kLights.below[1], kLights.below[2], 0};
    for (std::array<float, 4>& ways : block.skyline) {
        ways.fill(render_scene::kNothingStands);
    }
    for (std::size_t way = 0; way < frame.skyline.size() && way < render_scene::kSkylineWays; ++way) {
        block.skyline[way / 4][way % 4] = frame.skyline[way];
    }
    block.exposure = {factorOf(frame.exposure), 0, 0, 0};
    // By an eighth of the noise's range a frame, all eight in turn as the
    // jitter goes, in another order than its own, so that a pixel's level does
    // not go with where in it the scene is asked. The jitter's own last step
    // is a sixteenth, which counts as nought.
    const float kEighth = frame.temporal.enabled ? std::floor((frame.temporal.jitter[0] + 0.5F) * 8) : 0.0F;
    block.occlusion = {frame.occlusion.enabled ? 1.0F : 0.0F, std::fmod(kEighth * 3, 8.0F) / 8, 0, 0};
    block.forward = {frame.forward[0], frame.forward[1], frame.forward[2], 0};
    block.eye = {
        static_cast<float>(frame.eye[0]), static_cast<float>(frame.eye[1]), static_cast<float>(frame.eye[2]), 0};
    const std::array<float, 2> kNow = split(frame.time[0]);
    const std::array<float, 2> kBefore = split(frame.time[1]);
    block.time = {kNow[0], kNow[1], kBefore[0], kBefore[1]};
    const auto kWindOf = [](const render_scene::SceneWind& wind) {
        return std::array<float, 4>{wind.velocity[0], wind.velocity[1], wind.gust, wind.gustSize};
    };
    block.wind = kWindOf(frame.wind[0]);
    block.windBefore = kWindOf(frame.wind[1]);
    for (std::size_t axis = 0; axis < 2; ++axis) {
        block.drift.at(axis) = static_cast<float>(frame.wind[0].drift.at(axis));
        block.drift.at(axis + 2) = static_cast<float>(frame.wind[1].drift.at(axis));
    }
    block.view = frame.view;
    const render_scene::SceneShadows& kShadows = frame.shadows;
    for (std::size_t at = 0; at < kShadows.count; ++at) {
        block.cascadeFar[at] = kShadows.cascades[at].far;
        block.cascadeTexel[at] = kShadows.cascades[at].texel;
        block.cascades[at] = kShadows.cascades[at].viewProjection;
    }
    block.shadow = {static_cast<float>(kShadows.count),
                    kShadows.distance,
                    static_cast<float>(std::max<std::uint32_t>(kShadows.side, 1)),
                    static_cast<float>(kShadows.filter)};
    const render_scene::SceneClusters& kClusters = frame.clusters;
    const bool kClustered =
        (!frame.lights3d.empty() || !frame.decals.empty() || !frame.probes.empty()) && kClusters.near > 0 &&
        kClusters.far > kClusters.near &&
        kClusters.ranges.size() == std::size_t{kClusters.tilesX} * kClusters.tilesY * kClusters.slices * 4;
    block.clusterGrid = {static_cast<float>(kClusters.tilesX),
                         static_cast<float>(kClusters.tilesY),
                         static_cast<float>(kClusters.slices),
                         kClustered ? static_cast<float>(frame.lights3d.size()) : 0};
    block.clusterDepth = {kClusters.near,
                          kClustered ? static_cast<float>(kClusters.slices) / std::log(kClusters.far / kClusters.near)
                                     : 0,
                          0,
                          0};
    for (std::size_t at = 0; at < std::min(frame.mirrorsAsked.size(), block.mirrorsAsked.size()); ++at) {
        const render_scene::MirrorAsked& kOne = frame.mirrorsAsked[at];
        block.mirrorsAsked.at(at) = {kOne.normal[0], kOne.normal[1], kOne.normal[2], kOne.offset};
        block.mirrorsWaves.at(at) = kOne.waves;
    }
    return block;
}

UnderClouds underClouds(const render_scene::SceneLights& lights, const FrameBlock& block) noexcept {
    UnderClouds made;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        // What a face turned up has of the picture, and the most that one turned along
        // any axis has: the terms as `irradianceOf` in `scene.slang` sums them.
        float up = 1;
        float most = 1;
        if (block.environment[3] > 0.5F) {
            const auto kTerm = [&](std::size_t term, float by) {
                return block.irradiance[term][channel] * by;
            };
            const float kEven = kTerm(0, 0.282095F);
            const float kLying = kTerm(6, 0.315392F);
            const float kAcross = kTerm(8, 0.546274F);
            up = std::max(kEven + kTerm(1, 0.488603F) - kLying - kAcross, 0.0F);
            most = std::max({kEven + std::abs(kTerm(1, 0.488603F)) - kLying - kAcross,
                             kEven + std::abs(kTerm(2, 0.488603F)) + (2 * kLying),
                             kEven + std::abs(kTerm(3, 0.488603F)) - kLying + kAcross,
                             1e-6F});
        }
        // Where the picture is lightest overhead all of it goes with the picture. The
        // less it has there beside its lightest way, as over a town by night, the less
        // may, or that way would be made many times too light.
        const float kLike = std::min(up / most, 1.0F);
        made.sky[channel] = (lights.sky[channel] * lights.skyThrough) + (lights.clouds[channel] * kLike / most);
        made.above[channel] = lights.clouds[channel] * (1 - (kLike * kLike));
    }
    return made;
}

render::AirBlock
airBlockOf(const render_scene::SceneFrame& frame, const FrameBlock& block, const Horizon& horizon) noexcept {
    const render_scene::SceneAir& kAir = frame.air;
    render::AirBlock made;
    if (!kAir.enabled) {
        return made;
    }
    // Every way alike is one over the whole sphere's 4π; with no picture,
    // half sky and half ground.
    constexpr float kEveryWay = 0.25F / std::numbers::pi_v<float>;
    const bool kPictured = block.environment[3] > 0.5F;
    const std::array<float, 3> kSkies = underClouds(frame.lights, block).sky;
    for (std::size_t channel = 0; channel < 3; ++channel) {
        // The air's color is the sky's as it looks, not the share of it
        // the surfaces take.
        const float kSky = kSkies[channel];
        const float kAround = kPictured ? kSky * horizon.around[channel] : 0.5F * (kSky + frame.lights.ground[channel]);
        const float kSun = kPictured ? frame.lights.sky[channel] * frame.lights.sunThrough * horizon.sun[channel]
                                     : block.sun[channel] * kEveryWay;
        made.around[channel] = kAir.albedo[channel] * kAround;
        made.sun[channel] = kAir.albedo[channel] * kSun;
        made.toSun[channel] = block.toSun[channel];
    }
    made.around[3] = 1;
    made.sun[3] = kAir.glow;
    made.toSun[3] = kAir.start;
    made.layers = {kAir.extinction[0], kAir.extinction[1], kAir.thinning[0], kAir.thinning[1]};
    made.eye = {kAir.above, 0, 0, 0};
    return made;
}

SkyBlock skyOf(const render_scene::SceneFrame& frame, const FrameBlock& block, const Matrix4& toDirection) noexcept {
    const render_scene::SceneLights& kLights = frame.lights;
    const auto kLit = [](const std::array<float, 3>& light) {
        return light[0] > 0 || light[1] > 0 || light[2] > 0;
    };
    const bool kShows = kLit(kLights.disc) || kLit(kLights.halo);
    const float kShown = kLights.skyShown;
    std::array<float, 3> ground{};
    for (std::size_t channel = 0; channel < 3; ++channel) {
        // A clear sky's picture holds the ground beside the light that clouds leave of it,
        // where the sky itself is drawn as light as without them, behind them.
        const float kUnder =
            kLights.clear.has_value() ? kLights.skyThrough + (kLights.clouds[channel] / kLights.sky[channel]) : 1.0F;
        ground[channel] = block.environment[3] > 0.5F ? kUnder : kLights.ground[channel] * kShown;
    }
    return SkyBlock{.light = {kLights.sky[0] * kShown, kLights.sky[1] * kShown, kLights.sky[2] * kShown, 0},
                    .environment = block.environment,
                    .ground = {ground[0], ground[1], ground[2], kLights.graded ? 1.0F : 0.0F},
                    .toDirection = toDirection,
                    .unjittered = block.unjittered,
                    .previous = block.previous,
                    .toSun = {kLights.toSun[0], kLights.toSun[1], kLights.toSun[2], kLights.sunWidth * 0.5F},
                    .disc = {kLights.disc[0], kLights.disc[1], kLights.disc[2], kShows ? 1.0F : 0.0F},
                    .halo = {kLights.halo[0],
                             kLights.halo[1],
                             kLights.halo[2],
                             kLights.haloSpread > 0 ? 1.0F / kLights.haloSpread : 0.0F},
                    .stars = {frame.stars.luminance,
                              static_cast<float>(std::max<std::uint32_t>(frame.stars.side, 1)),
                              frame.stars.twinkle,
                              static_cast<float>(std::fmod(frame.time[0], 1024.0))},
                    .clouds = cloudsOf(frame, block)};
}

namespace {

/// Where in its noise a cloud begins that takes `share` of the sky: the
/// noise lies about a half as chance does, `spread` its deviation, and is a
/// whole cloud `edge` further on, nought for one that thickens by and by; one,
/// which it never reaches, for none.
/// Measured over 400,000 places, the share is right to three hundredths.
float beginsAt(float share, float spread, float edge) noexcept {
    if (share <= 0) {
        return 1;
    }
    const float kShare = std::clamp(share, 0.001F, 0.99999F);
    // The normal distribution's quantile, by the logistic's.
    return 0.5F - (spread * 0.6F * std::log(kShare / (1 - kShare))) - (edge / 2);
}

/// Where `x` and `z` lie on the sizes of a noise, each turned and half of the
/// one before, as `heaped` in `clouds.slang` goes through them.
void layOn(std::span<CloudCell> sizes, double x, double z) noexcept {
    constexpr double kCells = 4294967296.0;
    const auto kCellOf = [](double floor) {
        const double kLeft = std::fmod(floor, kCells);
        return static_cast<std::uint32_t>(kLeft < 0 ? kLeft + kCells : kLeft);
    };
    for (CloudCell& size : sizes) {
        const double kFloorX = std::floor(x);
        const double kFloorZ = std::floor(z);
        size = {.cell = {kCellOf(kFloorX), kCellOf(kFloorZ)},
                .within = {static_cast<float>(x - kFloorX), static_cast<float>(z - kFloorZ)}};
        const double kNextX = (x * 1.6) + (z * 1.2);
        z = (z * 1.6) - (x * 1.2);
        x = kNextX;
    }
}

} // namespace

CloudBlock cloudsOf(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept {
    const render_scene::SceneClouds& kClouds = frame.clouds;
    CloudBlock made;
    if (!kClouds.enabled) {
        return made;
    }
    // The spread of the heaps' noise and their edge, by `clouds.slang`. The streaks'
    // noise is 0.0651 wide; how thick they grow by its power (`kStreaksGrow`) is a
    // spread of its own, and with both the mean thickness is the share asked.
    made.cover = {beginsAt(kClouds.cover, 0.0928F, 0.16F), beginsAt(kClouds.streaks, 0.0857F, 0), kClouds.above, 1};
    made.along = {kClouds.along[0], kClouds.along[1], kClouds.streaksAbove, 0};
    // The noises `clouds.slang` names by their first size there: the heaps'
    // and what bends them, then the streaks' three, along and across them.
    const std::span<CloudCell> kCells{made.cells};
    const auto [kX, kZ] = kClouds.place;
    const double kAlong = (kX * kClouds.along[0]) + (kZ * kClouds.along[1]);
    const double kAcross = (kZ * kClouds.along[0]) - (kX * kClouds.along[1]);
    layOn(kCells.subspan(0, 6), kX, kZ);
    layOn(kCells.subspan(6, 2), kX * 0.7, kZ * 0.7);
    layOn(kCells.subspan(8, 3), kAlong * 0.09, kAcross * 0.2);
    layOn(kCells.subspan(11, 4), kAlong * 0.09, kAcross * 0.25);
    layOn(kCells.subspan(15, 7), kAlong * 0.3, kAcross * 1.2);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        // The sun's light on each layer spread evenly, and the sky's from all
        // around, all of it whatever share lights the ground: with a picture its
        // mean, the first of its irradiance's terms.
        constexpr float kFirstTerm = 0.282095F;
        const bool kPictured = block.environment[3] > 0.5F;
        made.sun[channel] = kClouds.albedo[channel] * kClouds.heapsSun[channel] / std::numbers::pi_v<float>;
        made.high[channel] = kClouds.albedo[channel] * kClouds.streaksSun[channel] / std::numbers::pi_v<float>;
        made.around[channel] = kClouds.albedo[channel] * frame.lights.sky[channel] *
                               (kPictured ? block.irradiance[0][channel] * kFirstTerm : 1.0F);
    }
    made.sun[3] = kClouds.cover;
    made.around[3] = kClouds.heapsAround;
    made.along[3] = kClouds.heapsSides[0];
    made.high[3] = kClouds.heapsSides[1];
    return made;
}

render::AirBlock skyAirOf(render::AirBlock air, bool pictured) noexcept {
    if (pictured) {
        air.layers[0] = 0;
    }
    return air;
}

std::vector<LightBlock> lightsOf(const render_scene::SceneFrame& frame) {
    std::vector<LightBlock> made;
    for (const render_scene::SceneLight& light : frame.lights3d) {
        const std::array<float, 4>& kTurn = light.turn;
        made.push_back(
            {.placeRange = {light.position[0], light.position[1], light.position[2], light.range},
             .intensity = {light.intensity[0], light.intensity[1], light.intensity[2], light.spot ? 1.0F : 0.0F},
             .direction = light.spot
                              ? std::array<float, 4>{light.direction[0], light.direction[1], light.direction[2], 0}
                              : kTurn,
             .cone = {light.cosInner, light.cosOuter, static_cast<float>(light.room), light.crosses ? 1.0F : 0.0F},
             .shadow = {static_cast<float>(light.shadowSlot),
                        static_cast<float>(light.shadowSlots),
                        light.radius,
                        light.shine}});
    }
    if (made.empty()) {
        made.emplace_back();
    }
    return made;
}

bool hasClosedRooms(const render_scene::SceneFrame& frame) noexcept {
    return std::ranges::any_of(frame.probes, [](const render_scene::SceneProbe& probe) {
        return probe.room != 0;
    });
}

std::vector<SlotBlock> slotsOf(const render_scene::SceneFrame& frame) {
    std::vector<SlotBlock> made;
    const render_scene::SceneLightShadows& kShadows = frame.lightShadows;
    const auto kAtlas = static_cast<float>(std::max<std::uint32_t>(kShadows.side, 1));
    for (const render_scene::ShadowSlot& slot : kShadows.slots) {
        const auto kSide = static_cast<float>(std::max<std::uint32_t>(slot.side, 1));
        made.push_back({.rect = {static_cast<float>(slot.x) / kAtlas,
                                 static_cast<float>(slot.y) / kAtlas,
                                 kSide / kAtlas,
                                 slot.near},
                        .right = {slot.right[0], slot.right[1], slot.right[2], slot.tangent},
                        .up = {slot.up[0], slot.up[1], slot.up[2], 0},
                        .forward = {slot.forward[0], slot.forward[1], slot.forward[2], 0},
                        .position = {slot.position[0], slot.position[1], slot.position[2], 2 * slot.tangent / kSide}});
    }
    if (made.empty()) {
        made.emplace_back();
    }
    return made;
}

std::uint64_t paintBytesOf(const mesh::Extent& mesh) noexcept {
    return mesh.painted == 0 ? 0 : (1 + (std::uint64_t{mesh.painted} * 2 * mesh.vertices)) * sizeof(std::uint32_t);
}

std::vector<std::uint32_t> paintOf(const mesh::Mesh& made) {
    std::vector<std::uint32_t> words;
    words.reserve(paintBytesOf(mesh::extentOf(made)) / sizeof(std::uint32_t));
    words.push_back((made.colors.empty() ? 0U : 2U) | (made.values[0].empty() ? 0U : 4U) |
                    (made.values[1].empty() ? 0U : 8U));
    // Each of a color's bytes as sixteen bits of linear light.
    std::array<std::uint32_t, 256> linear{};
    for (std::uint32_t byte = 0; byte < linear.size(); ++byte) {
        linear.at(byte) = static_cast<std::uint32_t>((base::linearOf(byte, 0) * 65535.0F) + 0.5F);
    }
    for (std::size_t at = 0; at < made.positions.size(); ++at) {
        if (!made.colors.empty()) {
            // Red in the lowest byte; the alpha is as it was given.
            const std::uint32_t kColor = made.colors[at];
            words.push_back(linear.at(kColor & 0xFFU) | (linear.at((kColor >> 8U) & 0xFFU) << 16U));
            words.push_back(linear.at((kColor >> 16U) & 0xFFU) | (((kColor >> 24U) * 0x101U) << 16U));
        }
        for (const std::vector<mesh::Values>& kSet : made.values) {
            if (!kSet.empty()) {
                const mesh::Values& kGiven = kSet[at];
                words.push_back(std::uint32_t{kGiven[0]} | (std::uint32_t{kGiven[1]} << 16U));
                words.push_back(std::uint32_t{kGiven[2]} | (std::uint32_t{kGiven[3]} << 16U));
            }
        }
    }
    return words;
}

} // namespace rawframe::render_scene_gpu
