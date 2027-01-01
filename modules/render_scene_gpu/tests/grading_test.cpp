// The grading table on lavapipe: an unlit red face's color, looked
// up in a table that swaps red and green, shows green; the plain grade
// without a table keeps it red; and a table named but not a volume is
// passed over. A camera's grade brightens, warms, and greys the picture as
// asked; its tonemapper keeps middle grey where AgX puts it, AgX stays
// within its distance of Blender's, and the default keeps a bright light's color.

#include "fixture.h"
#include "rawframe/base/half.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// A table of side two whose entry for each corner swaps red and green, or keeps them.
std::shared_ptr<const texture::Texture> tableOf(bool swaps) {
    texture::Texture made{.format = texture::Format::Rgba16Float, .depth = 2};
    texture::Level level{.width = 2, .height = 2};
    for (std::uint32_t blue = 0; blue < 2; ++blue) {
        for (std::uint32_t green = 0; green < 2; ++green) {
            for (std::uint32_t red = 0; red < 2; ++red) {
                for (const std::uint32_t kChannel : {swaps ? green : red, swaps ? red : green, blue, 1U}) {
                    const std::uint16_t kHalf = base::halfOf(static_cast<float>(kChannel));
                    level.bytes.push_back(static_cast<std::byte>(kHalf & 0xFFU));
                    level.bytes.push_back(static_cast<std::byte>(kHalf >> 8U));
                }
            }
        }
    }
    made.levels.push_back(std::move(level));
    return std::make_shared<const texture::Texture>(std::move(made));
}

} // namespace

RAWFRAME_TEST(AGradingTableLooksUpTheGradedColor) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    auto table = tableOf(true);
    texture::Texture flat{.format = texture::Format::Rgba8};
    flat.levels.push_back({.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{0xFF})});
    const auto kFlat = std::make_shared<const texture::Texture>(std::move(flat));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        if (id == 0x7a) {
            return table;
        }
        return id == 0x7b ? kFlat : nullptr;
    };
    // An unlit red face filling the view, graded plainly.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.dither = false;
    render_scene::SceneDraw shown = box(4, 3, {1, 0, 0, 1});
    shown.material = 1;
    frame.draws = {shown};
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1;
    frame.materials = {render_scene::noMaterial(), unlit};
    frame.grading = render_scene::gradingOf(render_scene::Grading{});
    const auto kCenter = [&](const SceneFrame& asked) {
        const auto kPixels = drawn(**framer, **made, asked, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array<int, 3>{};
    };
    const auto kPlain = kCenter(frame);
    frame.grading.table = 0x7a;
    const auto kSwapped = kCenter(frame);
    // A table that stays is worked in once, and another under its name is seen at once.
    const std::uint64_t kWorkedOut = (*made)->statistics().colorsWorkedOut;
    RAWFRAME_EXPECT(kCenter(frame) == kSwapped && (*made)->statistics().colorsWorkedOut == kWorkedOut);
    table = tableOf(false);
    RAWFRAME_EXPECT(kCenter(frame) == kPlain && (*made)->statistics().colorsWorkedOut == kWorkedOut + 1);
    frame.grading.table = 0x7b;
    const auto kNotAVolume = kCenter(frame);
    std::printf("plain %d %d %d, swapped %d %d %d, not a volume %d %d %d\n",
                kPlain[0],
                kPlain[1],
                kPlain[2],
                kSwapped[0],
                kSwapped[1],
                kSwapped[2],
                kNotAVolume[0],
                kNotAVolume[1],
                kNotAVolume[2]);
    RAWFRAME_EXPECT(kPlain[0] > kPlain[1] + 60 && kSwapped[1] > kSwapped[0] + 60 &&
                    kNotAVolume[0] > kNotAVolume[1] + 60);
}

RAWFRAME_TEST(ACamerasGradeShapesThePicture) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A white sky exposed to middle grey, then a straw-coloured one.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {50, 50, 50};
    frame.shadows.count = 0;
    frame.exposure = std::log2(50.0F) + 3;
    const auto kSky = [&](const std::optional<render_scene::Grading>& grade) {
        frame.grading = render_scene::gradingOf(grade);
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{};
    };
    const std::array<int, 3> kPlain = kSky(std::nullopt);
    const std::array<int, 3> kNeutral = kSky(render_scene::Grading{});
    const std::array<int, 3> kBrighter = kSky(render_scene::Grading{.slopeR = 2, .slopeG = 2, .slopeB = 2});
    const std::array<int, 3> kWarmer = kSky(render_scene::Grading{.temperature = 1});
    frame.lights.sky = {60, 50, 20};
    const std::array<int, 3> kStraw = kSky(std::nullopt);
    const std::array<int, 3> kGrey = kSky(render_scene::Grading{.saturation = 0});
    std::printf("plain %d, neutral %d, brighter %d, warmer %d %d, straw %d %d %d, grey %d %d %d\n",
                kPlain[0],
                kNeutral[0],
                kBrighter[0],
                kWarmer[0],
                kWarmer[2],
                kStraw[0],
                kStraw[1],
                kStraw[2],
                kGrey[0],
                kGrey[1],
                kGrey[2]);
    RAWFRAME_EXPECT(std::abs(kNeutral[0] - kPlain[0]) <= 1 && kBrighter[0] > kPlain[0] + 20);
    RAWFRAME_EXPECT(kWarmer[0] > kWarmer[2] + 20 && kStraw[0] > kStraw[2] + 40);
    RAWFRAME_EXPECT(std::abs(kGrey[0] - kGrey[2]) <= 2 && std::abs(kGrey[0] - kGrey[1]) <= 2);
}

RAWFRAME_TEST(EveryTonemapperKeepsMiddleGrey) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A sky of 50 candela per square meter exposed to 0.18, middle grey;
    // then one ten times brighter.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {50, 50, 50};
    frame.shadows.count = 0;
    frame.exposure = std::log2(50.0F / (1.2F * 0.18F));
    const auto kSky = [&](render_scene::Tonemapper tonemapper) {
        frame.tonemapper = tonemapper;
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    const int kAgx = kSky(render_scene::Tonemapper::Agx);
    const int kNatural = kSky(render_scene::Tonemapper::Natural);
    const int kNeutral = kSky(render_scene::Tonemapper::PbrNeutral);
    const int kLinear = kSky(render_scene::Tonemapper::Linear);
    const int kAces = kSky(render_scene::Tonemapper::Aces);
    frame.lights.sky = {500, 500, 500};
    const int kBrightAgx = kSky(render_scene::Tonemapper::Agx);
    const int kBrightLinear = kSky(render_scene::Tonemapper::Linear);
    std::printf("middle grey: agx %d, neutral %d, linear %d, aces %d; ten times: agx %d, linear %d\n",
                kAgx,
                kNeutral,
                kLinear,
                kAces,
                kBrightAgx,
                kBrightLinear);
    // 0.1865 linear is 120 in sRGB.
    RAWFRAME_EXPECT(std::abs(kAgx - 120) <= 2 && std::abs(kNeutral - kAgx) <= 2 && std::abs(kLinear - kAgx) <= 2);
    RAWFRAME_EXPECT(std::abs(kAces - kAgx) <= 2 && std::abs(kNatural - kAgx) <= 1);
    RAWFRAME_EXPECT(kBrightLinear == 255 && kBrightAgx < 250 && kBrightAgx > kAgx);
}

RAWFRAME_TEST(AcesAndTheDefaultMeetWhatIsWorkedOut) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // Light and what Hill's fit makes of it in sRGB, computed apart: a
    // sunlit field, shaded leaves, and light far past white.
    SceneFrame frame = looking();
    frame.dither = false;
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.shadows.count = 0;
    using render_scene::Tonemapper;
    struct Vector {
        Tonemapper tonemapper;
        std::array<float, 3> light;
        std::array<int, 3> shown;
        /// What its grade takes from every channel.
        float taken = 0;
    };
    // The default's, worked out apart as well: a low sun as light as white paper, which
    // stays orange (AgX alone gives 229 191 139), a clear sky, a blue lamp, a red one far
    // past white, grey, which has no color to give back, and a shadow, darker than AgX's
    // 42 28 13; and a dark grey of which a grade leaves next to nothing, which is black all
    // but a little: with the grade in the volume of colors it came out as 13.
    for (const Vector& kVector :
         {Vector{.tonemapper = Tonemapper::Aces, .light = {0.62F, 0.33F, 0.09F}, .shown = {205, 166, 92}},
          Vector{.tonemapper = Tonemapper::Aces, .light = {0.035F, 0.04F, 0.02F}, .shown = {33, 37, 20}},
          Vector{.tonemapper = Tonemapper::Aces, .light = {8, 6, 3}, .shown = {253, 252, 247}},
          Vector{.tonemapper = Tonemapper::Natural, .light = {2.1F, 0.85F, 0.09F}, .shown = {251, 197, 124}},
          Vector{.tonemapper = Tonemapper::Natural, .light = {0.75F, 1, 1.5F}, .shown = {193, 209, 233}},
          Vector{.tonemapper = Tonemapper::Natural, .light = {0.02F, 0.05F, 1.2F}, .shown = {48, 110, 255}},
          Vector{.tonemapper = Tonemapper::Natural, .light = {8, 0.08F, 0.04F}, .shown = {255, 204, 184}},
          Vector{.tonemapper = Tonemapper::Natural, .light = {4, 4, 4}, .shown = {242, 242, 242}},
          Vector{.tonemapper = Tonemapper::Natural, .light = {0.03F, 0.02F, 0.01F}, .shown = {29, 21, 11}},
          Vector{
              .tonemapper = Tonemapper::Natural, .light = {0.11F, 0.11F, 0.11F}, .shown = {6, 6, 6}, .taken = 0.1F}}) {
        frame.tonemapper = kVector.tonemapper;
        frame.grading = render_scene::gradingOf(
            render_scene::Grading{.offsetR = -kVector.taken, .offsetG = -kVector.taken, .offsetB = -kVector.taken});
        for (std::size_t channel = 0; channel < 3; ++channel) {
            frame.lights.sky[channel] = kVector.light[channel] * 1.2F * 32768;
        }
        const auto kPixels = drawn(**framer, **made, frame, [](std::uint64_t id) {
            return render_scene::engineMesh(id);
        });
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const std::array<int, 3> kSeen = at(*kPixels, 32, 32);
        std::printf("%d: %d %d %d\n", static_cast<int>(kVector.tonemapper), kSeen[0], kSeen[1], kSeen[2]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kSeen[channel] - kVector.shown[channel]) <= 1);
        }
    }
}

RAWFRAME_TEST(PbrNeutralMeetsItsConformanceVectors) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A sky exposed so the operator is fed its light unchanged: the
    // exposure's factor undoes the normalization's 1.25836.
    //
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.shadows.count = 0;
    frame.tonemapper = render_scene::Tonemapper::PbrNeutral;
    frame.exposure = std::log2(1.25836F / 1.2F);
    // Khronos PBR Neutral's vectors, in sRGB: within its guarantee range
    // (every channel from 0.08, none past 0.76 once 0.04 is taken off)
    // each channel is its input less 0.04; below 0.08 the offset
    // shrinks; past 0.76 the peak is compressed and desaturated.
    struct Vector {
        std::array<float, 3> light;
        std::array<int, 3> shown;
    };
    constexpr std::array<Vector, 8> kVectors = {{{{0.5F, 0.3F, 0.2F}, {181, 139, 111}},
                                                 {{0.1F, 0.7F, 0.35F}, {69, 212, 151}},
                                                 {{0.75F, 0.75F, 0.75F}, {219, 219, 219}},
                                                 {{0.02F, 0.02F, 0.02F}, {8, 8, 8}},
                                                 {{0.3F, 0.05F, 0.6F}, {141, 34, 198}},
                                                 {{1, 1, 1}, {240, 240, 240}},
                                                 {{2, 1, 0.5F}, {250, 193, 154}},
                                                 {{10, 10, 10}, {254, 254, 254}}}};
    for (const Vector& kVector : kVectors) {
        frame.lights.sky = kVector.light;
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const std::array<int, 3> kShown = at(*kPixels, 32, 32);
        std::printf("neutral %.2f %.2f %.2f: %d %d %d, expected %d %d %d\n",
                    kVector.light[0],
                    kVector.light[1],
                    kVector.light[2],
                    kShown[0],
                    kShown[1],
                    kShown[2],
                    kVector.shown[0],
                    kVector.shown[1],
                    kVector.shown[2]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kShown[channel] - kVector.shown[channel]) <= 1);
        }
    }
}

RAWFRAME_TEST(AgxStaysWithinItsDistanceOfBlender) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A sky exposed so AgX is fed its light unchanged.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.shadows.count = 0;
    frame.tonemapper = render_scene::Tonemapper::Agx;
    frame.exposure = std::log2(1.0F / 1.2F);
    // Blender's AgX view on its sRGB display, measured from its
    // colour-management configuration through OpenColorIO: each
    // input in linear Rec.709, the 8-bit sRGB Blender shows, and how far
    // this formulation is allowed from it, its own distance and
    // two for the device's rounding. Greys and natural colours are close;
    // saturated ones are as far as the Rec.2020 formulation is from
    // Blender's E-Gamut one.
    struct Vector {
        std::array<float, 3> light;
        std::array<int, 3> blender;
        int distance;
    };
    constexpr std::array<Vector, 10> kVectors = {{{{0.0225F, 0.0225F, 0.0225F}, {35, 35, 35}, 4},
                                                  {{0.18F, 0.18F, 0.18F}, {118, 118, 118}, 4},
                                                  {{1.44F, 1.44F, 1.44F}, {208, 208, 208}, 5},
                                                  {{11.5F, 11.5F, 11.5F}, {250, 250, 250}, 3},
                                                  {{0.5F, 0.3F, 0.2F}, {171, 144, 126}, 4},
                                                  {{0.1F, 0.2F, 0.5F}, {94, 129, 173}, 7},
                                                  {{0.08F, 0.25F, 0.05F}, {82, 131, 58}, 14},
                                                  {{1, 0, 0}, {219, 57, 33}, 33},
                                                  {{0.6F, 0.6F, 0}, {180, 173, 65}, 22},
                                                  {{4, 2, 0.5F}, {237, 214, 190}, 9}}};
    for (const Vector& kVector : kVectors) {
        frame.lights.sky = kVector.light;
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        const std::array<int, 3> kShown = at(*kPixels, 32, 32);
        std::printf("agx %.4f %.4f %.4f: %d %d %d, blender %d %d %d\n",
                    kVector.light[0],
                    kVector.light[1],
                    kVector.light[2],
                    kShown[0],
                    kShown[1],
                    kShown[2],
                    kVector.blender[0],
                    kVector.blender[1],
                    kVector.blender[2]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kShown[channel] - kVector.blender[channel]) <= kVector.distance);
        }
    }
}
