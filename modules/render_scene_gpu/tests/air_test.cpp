// The air on lavapipe: a black wall at the air's visibility keeps a
// fiftieth of its contrast; far off it is just the color of the sky behind
// it; the air glows toward the sun; a mist lies under its height, not over
// it, seen from above and from under it alike; the air before the sun is
// white at a dark exposure; and a frame with no air is drawn as it was.

#include "fixture.h"
#include "rawframe/base/half.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <utility>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// Grey light all around, no sun, black surfaces, and a picture that is the
/// light's own share, so a pixel is read back as light.
SceneFrame greyAir() {
    SceneFrame made = looking();
    made.tonemapper = render_scene::Tonemapper::Linear;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = {8000, 8000, 8000};
    made.lights.ground = {8000, 8000, 8000};
    render_scene::MaterialBlob black = render_scene::noMaterial();
    black[0] = black[1] = black[2] = 0;
    // No reflection either: an unlit black.
    black[15] = 1;
    made.materials = {black};
    return made;
}

const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
    return render_scene::engineMesh(id);
};

/// A wall `z` meters ahead filling the lower half of the view.
render_scene::SceneDraw wall(float z) {
    render_scene::SceneDraw draw = box(z, z, {0, 0, 0, 1});
    draw.model[10] = 0.01F;
    draw.model[13] = -z;
    return draw;
}

/// The light an sRGB byte stands for, of one.
float lightOf(int byte) {
    const float kShare = static_cast<float>(byte) / 255;
    return kShare <= 0.04045F ? kShare / 12.92F : std::pow((kShare + 0.055F) / 1.055F, 2.4F);
}

struct Drawing {
    std::unique_ptr<render::Device> device = opened();
    std::unique_ptr<render_scene_gpu::SceneRenderer> renderer;
    std::unique_ptr<render::Framer> framer;

    Drawing() {
        if (device == nullptr) {
            return;
        }
        auto made = render_scene_gpu::SceneRenderer::create(*device);
        auto framing = render::Framer::create(*device);
        RAWFRAME_EXPECT(made.has_value() && framing.has_value());
        if (made.has_value() && framing.has_value()) {
            renderer = std::move(*made);
            framer = std::move(*framing);
        }
    }

    /// The pixel at (`x`, `y`) of `frame` drawn with all it asks for.
    std::array<int, 3> pixel(const SceneFrame& frame,
                             std::uint32_t x,
                             std::uint32_t y,
                             const render_scene_gpu::TextureSource& textures = {}) {
        const auto kPixels = drawnWhole(*framer, *renderer, frame, kMeshes, textures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, x, y) : std::array<int, 3>{};
    }
};

} // namespace

RAWFRAME_TEST(WhatIsFarFadesIntoTheSkyBehindIt) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    SceneFrame frame = greyAir();
    frame.draws = {wall(100)};
    const float kBare = lightOf(drawing.pixel(frame, 32, 40)[1]);
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 1000}, 0);
    // The light a wall gains, over the sky's, is what the air took of it:
    // 100 m of a visibility of 1000 leave 50 to the power of minus a tenth.
    // The pixel looks a quarter below the middle.
    const float kSky = lightOf(drawing.pixel(frame, 32, 8)[1]);
    const float kNear = lightOf(drawing.pixel(frame, 32, 40)[1]) / kSky;
    const float kWay = std::sqrt(1 + std::pow(8.5F / 32, 2.0F) + std::pow(0.5F / 32, 2.0F));
    const float kAsked = 1 - std::pow(50.0F, -0.1F * kWay);
    std::printf("bare %.3f, near %.3f of the sky, asked %.3f\n", kBare, kNear, kAsked);
    RAWFRAME_EXPECT(kBare < 0.01F && std::abs(kNear - kAsked) < 0.02F);
    // At three times the visibility, no eye tells it from the sky.
    frame.draws = {wall(3000)};
    const std::array<int, 3> kFar = drawing.pixel(frame, 32, 40);
    const std::array<int, 3> kBehind = drawing.pixel(frame, 32, 8);
    std::printf("far %d, sky %d\n", kFar[1], kBehind[1]);
    RAWFRAME_EXPECT(std::abs(kFar[1] - kBehind[1]) <= 1);
}

RAWFRAME_TEST(TheAirGlowsTowardTheSun) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    SceneFrame frame = greyAir();
    frame.lights.sky = {200, 200, 200};
    frame.lights.ground = {200, 200, 200};
    frame.lights.sun = {40000, 20000, 5000};
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 500, .glow = 0.6F}, 0);
    frame.lights.toSun = {0, 0, -1};
    const std::array<int, 3> kToward = drawing.pixel(frame, 32, 32);
    frame.lights.toSun = {0, 0, 1};
    const std::array<int, 3> kAway = drawing.pixel(frame, 32, 32);
    std::printf("toward %d %d %d, away %d %d %d\n", kToward[0], kToward[1], kToward[2], kAway[0], kAway[1], kAway[2]);
    // Brighter toward it, in the sun's color.
    RAWFRAME_EXPECT(kToward[0] > kAway[0] + 60 && kToward[0] > kToward[1] + 20 && kToward[1] > kToward[2] + 20);
}

namespace {

/// The light of the sky's picture along (`x`, `z`), level: a warm light
/// about the sun at -Z over a blue one, `g` the phase between.
std::array<float, 3> skyLight(float x, float z, float g) {
    const float kBent = 1 + (g * g) - (2 * g * (-z / std::hypot(x, z)));
    const float kPhase = (1 - (g * g)) / (kBent * std::sqrt(kBent));
    return {0.1F + (0.06F * kPhase), 0.15F + (0.02F * kPhase), 0.3F};
}

/// A sky the same at every height, so its horizon is its picture's.
std::shared_ptr<const texture::Texture> pictured(float g) {
    constexpr std::uint32_t kWide = 32;
    texture::Texture made{.format = texture::Format::Rgba16Float, .faces = 6};
    texture::Level level{.width = kWide, .height = kWide};
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t at = 0; at < kWide * kWide; ++at) {
            const float kS = ((static_cast<float>(at % kWide) + 0.5F) / kWide * 2) - 1;
            const std::array<std::array<float, 2>, 6> kWays = {
                {{1, -kS}, {-1, kS}, {kS, 0.01F}, {kS, 0.01F}, {kS, 1}, {-kS, -1}}};
            const std::array<float, 3> kLight = skyLight(kWays[face][0], kWays[face][1], g);
            for (const float kEach : {kLight[0], kLight[1], kLight[2], 1.0F}) {
                const std::uint16_t kHalf = base::halfOf(kEach);
                level.bytes.push_back(static_cast<std::byte>(kHalf & 0xFFU));
                level.bytes.push_back(static_cast<std::byte>(kHalf >> 8U));
            }
        }
    }
    made.levels.push_back(std::move(level));
    return std::make_shared<const texture::Texture>(std::move(made));
}

} // namespace

RAWFRAME_TEST(UnderAPictureTheAirIsTheColorOfItsHorizon) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    const auto kPicture = pictured(0.6F);
    const auto kLowDown = cubeOf({{{1, 1, 1}, {1, 1, 1}, {0, 0, 0}, {0, 0, 0}, {1, 1, 1}, {1, 1, 1}}});
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0x51 ? kPicture : (id == 0x52 ? kLowDown : nullptr);
    };
    SceneFrame frame = greyAir();
    frame.lights.sky = {20000, 20000, 20000};
    // A sun far brighter than the picture: its light is in it already.
    frame.lights.sun = {90000, 90000, 90000};
    frame.lights.toSun = {0, 0, -1};
    frame.lights.environment = 0x51;
    const std::array<int, 3> kBare = drawing.pixel(frame, 32, 8, kTextures);
    // A wall far past what one sees hides in the sky just over it, toward
    // the sun and an eighth of a turn from it; and the haze leaves the
    // picture itself as it was.
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 1000, .glow = 0.6F}, 0);
    const std::array<int, 3> kSky = drawing.pixel(frame, 32, 8, kTextures);
    frame.draws = {wall(5000)};
    bool hidden = true;
    for (const std::uint32_t kX : {2U, 16U, 32U, 61U}) {
        const std::array<int, 3> kWall = drawing.pixel(frame, kX, 33, kTextures);
        const std::array<int, 3> kBeside = drawing.pixel(frame, kX, 30, kTextures);
        std::printf("at %u: the wall %d %d %d, the sky %d %d %d\n",
                    kX,
                    kWall[0],
                    kWall[1],
                    kWall[2],
                    kBeside[0],
                    kBeside[1],
                    kBeside[2]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            hidden = hidden && std::abs(kWall[channel] - kBeside[channel]) <= 6;
        }
    }
    RAWFRAME_EXPECT(hidden && kSky == kBare);
    // Nor does a roof over all the way take anything off it, toward a sun whose light the
    // haze has: none is laid before the picture whose shade could.
    const std::array<int, 3> kOpen = drawing.pixel(frame, 32, 30, kTextures);
    frame.shadows = looking().shadows;
    render_scene::SceneDraw roof = box(50, 60, {0, 0, 0, 1});
    roof.model[5] = 0.01F;
    roof.model[13] = 10;
    frame.shadows.casters = {roof};
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = 1;
    }
    const std::array<int, 3> kRoofed = drawing.pixel(frame, 32, 30, kTextures);
    std::printf("the picture low down %d %d %d, under a roof %d %d %d\n",
                kOpen[0],
                kOpen[1],
                kOpen[2],
                kRoofed[0],
                kRoofed[1],
                kRoofed[2]);
    RAWFRAME_EXPECT(kOpen == kRoofed);
    // The air in that shade has the mean of all the sky's light, not what falls on level
    // ground: of a sky lit to half its height and black overhead two thirds, where the
    // ground has 0.45. Beside one that is as light everywhere, over a black land.
    // The wall stands where the sun's shadows still reach in full.
    frame.draws = {wall(60)};
    frame.lights.ground = {0, 0, 0};
    frame.lights.toSun = looking().lights.toSun;
    const auto kLit = [&](std::uint64_t environment) {
        frame.lights.environment = environment;
        return lightOf(drawing.pixel(frame, 32, 33, kTextures)[2]);
    };
    const float kEven = kLit(0);
    const float kLow = kLit(0x52);
    std::printf("air in the shade of a sky lit low down %.3f of an even one's\n", kLow / kEven);
    RAWFRAME_EXPECT(std::abs((kLow / kEven) - 0.70F) < 0.03F);
}

RAWFRAME_TEST(AMistLiesUnderItsHeight) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    SceneFrame frame = greyAir();
    frame.draws = {wall(100)};
    const render_scene::Fog kMist{.mist = 200, .mistDepth = 5};
    // The eye in it, then far over it, looking level: the wall's face at the
    // eye's height hides in the first and is black in the second.
    frame.air = render_scene::airOf(kMist, 0);
    const std::array<int, 3> kIn = drawing.pixel(frame, 32, 33);
    frame.air = render_scene::airOf(kMist, 200);
    const std::array<int, 3> kOver = drawing.pixel(frame, 32, 33);
    std::printf("in %d, over %d\n", kIn[1], kOver[1]);
    RAWFRAME_EXPECT(kIn[1] > 100 && kOver[1] <= 2);
    // Down onto its height from ten kilometers up, only the way through its
    // last meters counts: its depth over the slant, whatever lies between.
    constexpr float kSlope = 28.5F / 32;
    const float kSlant = kSlope / std::sqrt(1 + (kSlope * kSlope));
    frame.draws = {wall(10000 / kSlope)};
    frame.air = render_scene::airOf(kMist, 10000);
    const float kSeen = lightOf(drawing.pixel(frame, 32, 60)[1]);
    frame.draws.clear();
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 1}, 0);
    const float kFull = lightOf(drawing.pixel(frame, 32, 60)[1]);
    const float kAsked = 1 - std::pow(50.0F, -5 / (200 * kSlant));
    std::printf("from high up %.3f, asked %.3f\n", kSeen / kFull, kAsked);
    RAWFRAME_EXPECT(std::abs((kSeen / kFull) - kAsked) < 0.03F);
}

RAWFRAME_TEST(ALayerIsRightFromAboveAndFromUnderItsHeight) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    SceneFrame frame = greyAir();
    // The light of all the air there is.
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 1}, 0);
    const float kFull = lightOf(drawing.pixel(frame, 32, 60)[1]);
    // From high over a mist, the sky under the level is lost in it, as the
    // way there goes down into it without end; over the level it is clear.
    // A black sky, and light from the ground alone, tell them apart.
    frame.lights.sky = {0, 0, 0};
    for (const double kHeight : {100.0, 6000.0}) {
        frame.air = render_scene::airOf(render_scene::Fog{.mist = 200, .mistDepth = 5}, kHeight);
        const float kUnder = lightOf(drawing.pixel(frame, 32, 40)[1]) / kFull;
        frame.air = render_scene::airOf(render_scene::Fog{.mist = 200, .mistDepth = 5}, kHeight);
        frame.lights.ground = {0, 0, 0};
        frame.lights.sky = {8000, 8000, 8000};
        const float kClear = lightOf(drawing.pixel(frame, 32, 24)[1]);
        frame.air = {};
        const float kBare = lightOf(drawing.pixel(frame, 32, 24)[1]);
        std::printf("from %.0f m, under the level %.3f; over it %.3f, bare %.3f\n", kHeight, kUnder, kClear, kBare);
        // Half the air's light is the ground's.
        RAWFRAME_EXPECT(std::abs(kUnder - 0.5F) < 0.03F && std::abs(kClear - kBare) < 0.01F);
        frame.lights.ground = {8000, 8000, 8000};
        frame.lights.sky = {0, 0, 0};
    }
    // From fifty meters under a mist's height, up through it to a wall far
    // over it: no thicker than two powers of e under ten meters below the
    // height, that part of the way counts in full, and what is above it once
    // its depth. By hand: 40 m at e squared, and 5 m at it for the rest.
    frame.lights.sky = {8000, 8000, 8000};
    render_scene::SceneDraw over = wall(200);
    over.model[13] = 200;
    frame.draws = {over};
    constexpr float kSlope = 24.5F / 32;
    const float kSlant = kSlope / std::sqrt(1 + (kSlope * kSlope));
    frame.air = render_scene::airOf(render_scene::Fog{.mist = 4000, .mistDepth = 5}, -50);
    const float kSeen = lightOf(drawing.pixel(frame, 32, 7)[1]) / kFull;
    const float kAsked = 1 - std::pow(50.0F, -45 * std::exp(2.0F) / (4000 * kSlant));
    std::printf("from under it %.3f, asked %.3f\n", kSeen, kAsked);
    RAWFRAME_EXPECT(std::abs(kSeen - kAsked) < 0.03F);
    // However far its height is, the picture is a picture: with none of the
    // air up here a white wall is white, and deep in it the wall is grey.
    over.color = {1, 1, 1, 1};
    frame.draws = {over};
    frame.materials[0][0] = frame.materials[0][1] = frame.materials[0][2] = 1;
    for (const float kHeight : {-3e38F, 3e38F}) {
        frame.air = render_scene::airOf(render_scene::Fog{.visibility = 100, .depth = 0.5F, .height = kHeight}, 0);
        const int kWall = drawing.pixel(frame, 32, 7)[1];
        std::printf("a height of %g: the wall %d\n", static_cast<double>(kHeight), kWall);
        RAWFRAME_EXPECT(kHeight < 0 ? kWall > 250 : kWall > 100 && kWall < 160);
    }
}

RAWFRAME_TEST(TheAirBeforeTheSunIsWhiteAtADarkExposure) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    // Straight at a sun of noon through air that sends nearly all of it on
    // ahead, exposed for a dark room: past what the target holds.
    SceneFrame frame = greyAir();
    frame.exposure = 0;
    frame.tonemapper = render_scene::Tonemapper::Aces;
    frame.lights.sun = {100000, 100000, 100000};
    frame.lights.toSun = {0, 0, -1};
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 500, .glow = 0.95F}, 0);
    const std::array<int, 3> kSky = drawing.pixel(frame, 32, 32);
    frame.draws = {wall(400)};
    const std::array<int, 3> kWall = drawing.pixel(frame, 32, 33);
    std::printf("toward the sun: the sky %d, a wall %d\n", kSky[1], kWall[1]);
    RAWFRAME_EXPECT(kSky[1] > 240 && kWall[1] > 240);
}

RAWFRAME_TEST(AirInTheShadeHasNoneOfTheSun) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    // A wall 100 meters off through air the sun lights more than the sky does, and a
    // roof ten meters up over all of the way, or over the nearer half of it. The sun is
    // behind the eye, four meters for each ten that it is up.
    const auto kSeen = [&](float sun, float roofed, float through = 1, int pictures = 1) {
        SceneFrame frame = greyAir();
        frame.shadows = looking().shadows;
        frame.lights.sun = {sun * through, sun * through / 2, 0};
        frame.lights.sunThrough = through;
        frame.air = render_scene::airOf(render_scene::Fog{.visibility = 500}, 0);
        render_scene::SceneDraw roof = box(roofed / 2, 60, {0, 0, 0, 1});
        roof.model[5] = 0.01F;
        roof.model[10] = roofed / 2;
        roof.model[13] = 10;
        roof.model[14] += 4;
        frame.draws = {wall(100)};
        if (roofed > 0) {
            frame.shadows.casters = {roof};
            for (std::size_t at = 0; at < frame.shadows.count; ++at) {
                frame.shadows.cascades[at].firstCaster = 0;
                frame.shadows.cascades[at].casterCount = 1;
            }
        }
        // Level, a row below the middle, on the wall; at the last of so many pictures of a
        // view that stands.
        frame.temporal.enabled = pictures > 1;
        std::array<int, 3> seen{};
        for (int index = 0; index < pictures; ++index) {
            frame.temporal.jitter = render_scene::temporalJitter(static_cast<std::uint64_t>(index));
            frame.temporal.history = index > 0;
            seen = drawing.pixel(frame, 32, 33);
        }
        return std::array<float, 2>{lightOf(seen[0]), lightOf(seen[2])};
    };
    const std::array<float, 2> kSkyAlone = kSeen(0, 100);
    const std::array<float, 2> kSun = kSeen(60000, 0);
    const std::array<float, 2> kShade = kSeen(60000, 100);
    const std::array<float, 2> kHalf = kSeen(60000, 50);
    // What the nearer half adds of all that the 100 meters do.
    const float kNear = (1 - std::pow(50.0F, -0.1F)) / (1 - std::pow(50.0F, -0.2F));
    const float kAsked = (kNear * kSkyAlone[0]) + ((1 - kNear) * kSun[0]);
    std::printf("the sky alone %.3f, in the sun %.3f, in the shade %.3f, half of it %.3f, asked %.3f\n",
                kSkyAlone[0],
                kSun[0],
                kShade[0],
                kHalf[0],
                kAsked);
    RAWFRAME_EXPECT(kSun[0] > 1.2F * kSkyAlone[0] && std::abs(kSun[1] - kSkyAlone[1]) < 0.01F);
    RAWFRAME_EXPECT(std::abs(kShade[0] - kSkyAlone[0]) < 0.01F && std::abs(kShade[1] - kSkyAlone[1]) < 0.01F);
    RAWFRAME_EXPECT(std::abs(kHalf[0] - kAsked) < 0.02F);
    // Under clouds that leave half of the sun the air in the shade lacks all of that half;
    // and a view that stands keeps its shade where it is.
    const std::array<float, 2> kClouded = kSeen(60000, 100, 0.5F);
    const std::array<float, 2> kStands = kSeen(60000, 50, 1, 48);
    std::printf("in the shade under clouds %.3f, half of it in a view that stands %.3f\n", kClouded[0], kStands[0]);
    RAWFRAME_EXPECT(std::abs(kClouded[0] - kSkyAlone[0]) < 0.01F && std::abs(kStands[0] - kHalf[0]) < 0.004F);
}

RAWFRAME_TEST(NoAirChangesNothing) {
    Drawing drawing;
    if (drawing.renderer == nullptr) {
        return;
    }
    SceneFrame frame = looking();
    frame.draws = {box(4, 1, {0.8F, 0.3F, 0.1F, 1})};
    const auto kBefore = drawn(*drawing.framer, *drawing.renderer, frame, kMeshes);
    frame.air = render_scene::airOf(render_scene::Fog{.depth = 100, .glow = 0.9F}, 0);
    const auto kAfter = drawn(*drawing.framer, *drawing.renderer, frame, kMeshes);
    RAWFRAME_EXPECT(kBefore.has_value() && kAfter.has_value() && *kBefore == *kAfter);
}
