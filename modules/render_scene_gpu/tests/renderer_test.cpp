// The scene's GPU half on lavapipe: a frame the queue stage built
// drawn into a target and read back. A box ahead is drawn where the view
// puts it, over the sky; a nearer model hides a farther one whatever their
// order (the depth prepass, reversed-Z); the sun lights what faces it; a
// draw whose mesh is not given is left out; a mesh is uploaded once, its
// draws of one mesh one instanced call; the sun casts shadows; a point
// light lights what is near it, a spot only what its cone reaches, and
// both cast shadows through their squares of one atlas; a metered camera
// finds the exposure the scene's light asks for; a camera's grade
// brightens, warms, and greys the picture as asked; its tonemapper keeps
// middle grey where AgX puts it, and AgX stays within its distance of
// Blender's; and,
// antialiased over time, an edge's texels blend what the jittered frames
// saw of it, and a moving box leaves no ghost where it was. Skips where no
// adapter answers, unless RAWFRAME_REQUIRE_GPU is set. Frames are made by
// `render`'s framer, as the frame participant makes them.

#include "fixture.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <map>
#include <maul-rhi/device.h>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/resources.h>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using render_scene::SceneDraw;
using render_scene::SceneFrame;
using namespace rawframe::scene_fixture;

namespace {

constexpr std::uint64_t kMissing = 9;

} // namespace

RAWFRAME_TEST(TheSceneDrawsItsModelsInDepth) {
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
    render_scene_gpu::SceneRenderer& renderer = **made;
    std::uint64_t asked = 0;
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t id) {
        ++asked;
        return render_scene::engineMesh(id);
    };

    // A red box a meter across five meters ahead, and a green one six
    // across behind it, drawn after it: the red one hides the green one's
    // middle, and the sky is behind both.
    SceneFrame frame = looking();
    frame.draws = {box(5, 0.5F, {1, 0, 0, 1}), box(8, 3, {0, 1, 0, 1}), box(5, 1, {1, 1, 1, 1}, kMissing)};
    const auto kPixels = drawn(**framer, renderer, frame, kMeshes);
    RAWFRAME_EXPECT(kPixels.has_value() && kPixels->size() == std::size_t{kSide} * kSide * 4);
    if (!kPixels.has_value() || kPixels->size() != std::size_t{kSide} * kSide * 4) {
        return;
    }
    const auto [kRed, kRedGreen, kRedBlue] = at(*kPixels, kSide / 2, kSide / 2);
    const auto [kGreenRed, kGreen, kGreenBlue] = at(*kPixels, kSide / 2, kSide / 2 + 12);
    const auto [kSkyRed, kSkyGreen, kSkyBlue] = at(*kPixels, 0, 0);
    std::printf("middle %d %d %d, below %d %d %d, corner %d %d %d\n",
                kRed,
                kRedGreen,
                kRedBlue,
                kGreenRed,
                kGreen,
                kGreenBlue,
                kSkyRed,
                kSkyGreen,
                kSkyBlue);
    RAWFRAME_EXPECT(kRed > kRedGreen + 40 && kRed > kRedBlue + 40);
    RAWFRAME_EXPECT(kGreen > kGreenRed + 40 && kGreen > kGreenBlue + 40);
    // The clear sky behind them, blue, and not black.
    RAWFRAME_EXPECT(kSkyRed > 20 && kSkyBlue > kSkyGreen && kSkyGreen > kSkyRed);
    // The two boxes are one instanced draw; the missing mesh's model is left
    // out.
    const render_scene_gpu::RendererStatistics& kCounts = renderer.statistics();
    RAWFRAME_EXPECT(kCounts.frames == 1 && kCounts.models == 2 && kCounts.drawCalls == 1 &&
                    kCounts.modelsLeftOut == 1 && kCounts.meshesUploaded == 1);

    // Without the sun, the red box's face toward the eye is lit by the sky
    // alone: darker. Its mesh is not asked for or uploaded again.
    const std::uint64_t kAsked = asked;
    SceneFrame unlit = frame;
    unlit.lights.sun = {0, 0, 0};
    unlit.lights.ground = {0, 0, 0};
    unlit.draws.resize(1);
    const auto kDark = drawn(**framer, renderer, unlit, kMeshes);
    RAWFRAME_EXPECT(kDark.has_value());
    if (kDark.has_value()) {
        const auto [kDarkRed, kDarkGreen, kDarkBlue] = at(*kDark, kSide / 2, kSide / 2);
        RAWFRAME_EXPECT(kDarkRed + 10 < kRed && kDarkRed > kDarkGreen);
    }
    RAWFRAME_EXPECT(renderer.statistics().meshesUploaded == 1 && asked == kAsked);
}

RAWFRAME_TEST(AFrameOutOfCommandSpaceIsRefusedWithMaulRhisOwnOutcome) {
    // Frames of one 4 KiB chunk of commands: the scene's passes take more,
    // and the frame is refused with the capacity error Maul RHI answered,
    // which says what ran out, never a state error the renderer chose, and
    // with the limit the device named.
    const auto kDevice = opened({.adapters = render::Adapters::Any, .frameCommandBytes = 4096});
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
    SceneFrame frame = looking();
    frame.draws = {box(5, 0.5F, {1, 0, 0, 1}), box(8, 3, {0, 1, 0, 1})};
    const std::array<render::FrameRecorder*, 1> kRecorders = {made->get()};
    std::optional<result::Error> refused;
    for (int attempt = 0; attempt < 1000 && !refused.has_value(); ++attempt) {
        (**made).prepare(&frame, kMeshes);
        RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value());
        if (auto kMade = (*framer)->make(kRecorders, {.width = kSide, .height = kSide}); !kMade.has_value()) {
            refused = std::move(kMade).error();
        }
    }
    RAWFRAME_EXPECT(refused.has_value());
    if (refused.has_value()) {
        std::string outcome;
        std::string limit;
        for (const auto& kField : refused->context()) {
            if (kField.key == "outcome") {
                outcome = kField.value;
            } else if (kField.key == "limit") {
                limit = kField.value;
            }
        }
        std::printf("refused: %s, outcome %s, limit %s\n",
                    std::string{refused->description()}.c_str(),
                    outcome.c_str(),
                    limit.c_str());
        RAWFRAME_EXPECT(outcome == "mrhi_errorCapacity" && limit == "frameCommandBytes");
    }
}

RAWFRAME_TEST(AnEmptySceneIsTheSky) {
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
    // Undithered, the sky is one color; dithered, each channel
    // takes the two eight-bit steps about it somewhere, and never another.
    render_scene::SceneFrame plain = looking();
    plain.dither = false;
    const auto kPlain = drawn(**framer, **made, plain, {});
    const auto kDithered = drawn(**framer, **made, looking(), {});
    RAWFRAME_EXPECT(kPlain.has_value() && kDithered.has_value());
    if (!kPlain.has_value() || !kDithered.has_value()) {
        return;
    }
    const std::array<int, 3> kSky = at(*kPlain, 0, 0);
    RAWFRAME_EXPECT(kSky == at(*kPlain, kSide - 1, kSide - 1) && kSky[0] > 20);
    std::array<int, 3> lowest = kSky;
    std::array<int, 3> highest = kSky;
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                lowest[channel] = std::min(lowest[channel], at(*kDithered, x, y)[channel]);
                highest[channel] = std::max(highest[channel], at(*kDithered, x, y)[channel]);
            }
        }
    }
    std::printf("the sky %d %d %d; dithered from %d %d %d to %d %d %d\n",
                kSky[0],
                kSky[1],
                kSky[2],
                lowest[0],
                lowest[1],
                lowest[2],
                highest[0],
                highest[1],
                highest[2]);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        RAWFRAME_EXPECT(highest[channel] - lowest[channel] == 1 && lowest[channel] >= kSky[channel] - 1 &&
                        highest[channel] <= kSky[channel] + 1);
    }
    // A picture past the limit is refused.
    const std::array<render::FrameRecorder*, 1> kRecorders = {made->get()};
    RAWFRAME_EXPECT(!(*framer)->make(kRecorders, {.width = 1U << 20U, .height = 1}).has_value());
}

RAWFRAME_TEST(TheSunCastsShadows) {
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
    // A white floor two meters below the eye, and a box above it eight
    // meters ahead; the default sun, travelling along (-0.3, -1, -0.4),
    // lays the box's shadow on the floor behind it and to its left.
    SceneFrame frame = looking();
    RAWFRAME_EXPECT(frame.shadows.count == 4);
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    frame.draws = {floor, box(8, 0.5F, {1, 1, 1, 1})};
    // Both cast into every cascade.
    frame.shadows.casters = frame.draws;
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = 2;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    const auto kPixels = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    // Where the floor is in the box's shadow, and where it is not: the
    // floor's top at 1.9 below the eye, 8.76 ahead, 0.57 left or 1.5 right.
    const auto kShaded = at(*kPixels, 30, 39);
    const auto kLit = at(*kPixels, 37, 39);
    std::printf("shaded %d %d %d, lit %d %d %d\n", kShaded[0], kShaded[1], kShaded[2], kLit[0], kLit[1], kLit[2]);
    RAWFRAME_EXPECT(kShaded[0] + 30 < kLit[0]);
    // Without cascades, the same floor is lit everywhere.
    frame.shadows.count = 0;
    const auto kUnshaded = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kUnshaded.has_value() && std::abs(at(*kUnshaded, 30, 39)[0] - kLit[0]) < 6);
}

RAWFRAME_TEST(PointAndSpotLightsLightWhatTheyReach) {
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
    // The floor of the shadows' test in the dark, and a lamp of ten
    // candela a meter above it, eight ahead, the view exposed for a dim
    // room; one cluster holds it, as the queue stage's tests prove the
    // clusters themselves.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {0, 0, 0};
    frame.exposure = 0;
    frame.shadows.count = 0;
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    frame.draws = {floor};
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    const auto kDark = drawn(**framer, **made, frame, kMeshes);
    frame.lights3d = {{.position = {0, -1, -8}, .range = 10, .intensity = {10, 10, 10}}};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 1, 0, 0}, .indices = {0}};
    const auto kLamp = drawn(**framer, **made, frame, kMeshes);
    // A spot there shining down lights the floor below it; shining up, not.
    frame.lights3d[0].spot = true;
    frame.lights3d[0].direction = {0, -1, 0};
    frame.lights3d[0].cosInner = std::cos(0.3F);
    frame.lights3d[0].cosOuter = std::cos(0.6F);
    const auto kDown = drawn(**framer, **made, frame, kMeshes);
    frame.lights3d[0].direction = {0, 1, 0};
    const auto kUp = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kDark.has_value() && kLamp.has_value() && kDown.has_value() && kUp.has_value());
    if (!kDark.has_value() || !kLamp.has_value() || !kDown.has_value() || !kUp.has_value()) {
        return;
    }
    // The floor below the lamp, 1.9 below the eye and 8 ahead, and its
    // far corner, beyond the lamp's reach.
    const auto kBelow = at(*kLamp, 32, 39);
    std::printf("dark %d, lamp %d far %d, spot down %d up %d\n",
                at(*kDark, 32, 39)[0],
                kBelow[0],
                at(*kLamp, 2, 34)[0],
                at(*kDown, 32, 39)[0],
                at(*kUp, 32, 39)[0]);
    RAWFRAME_EXPECT(at(*kDark, 32, 39)[0] < 10 && kBelow[0] > 100 && at(*kLamp, 2, 34)[0] < kBelow[0] / 2);
    RAWFRAME_EXPECT(at(*kDown, 32, 39)[0] > 100 && at(*kUp, 32, 39)[0] < 10);
    // By the light of a dull sky sixty candles, none of which gives the floor a
    // hundredth of what it has, light it as one lamp of them all does.
    frame.lights.sky = {0.2F, 0.2F, 0.2F};
    frame.lights3d.clear();
    const auto kUnlit = drawn(**framer, **made, frame, kMeshes);
    frame.lights3d = {{.position = {0, -1, -8}, .range = 10, .intensity = {0.18F, 0.18F, 0.18F}}};
    const auto kOne = drawn(**framer, **made, frame, kMeshes);
    frame.lights3d.assign(60, {.position = {0, -1, -8}, .range = 10, .intensity = {0.003F, 0.003F, 0.003F}});
    frame.clusters.ranges = {0, 60, 0, 0};
    frame.clusters.indices.resize(60);
    std::iota(frame.clusters.indices.begin(), frame.clusters.indices.end(), 0U);
    const auto kCandles = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kUnlit.has_value() && kOne.has_value() && kCandles.has_value());
    if (kUnlit.has_value() && kOne.has_value() && kCandles.has_value()) {
        std::printf("a dull sky %d, one lamp more %d, sixty candles %d\n",
                    at(*kUnlit, 32, 39)[0],
                    at(*kOne, 32, 39)[0],
                    at(*kCandles, 32, 39)[0]);
        RAWFRAME_EXPECT(at(*kOne, 32, 39)[0] > at(*kUnlit, 32, 39)[0] + 10 &&
                        std::abs(at(*kOne, 32, 39)[0] - at(*kCandles, 32, 39)[0]) <= 1);
    }
    // Polished and seen flat, it mirrors a faint lamp two meters wide as a disc
    // eight pixels wide, as bright at its sides as in its middle.
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    frame.materials[1][7] = 0.1F;
    frame.draws[0].material = 1;
    frame.draws[0].model[13] = -0.6F;
    frame.lights3d = {{.position = {0, 0, -8}, .range = 100, .intensity = {0.35F, 0.35F, 0.35F}, .radius = 1}};
    frame.clusters.ranges = {0, 1, 0, 0};
    const auto kDisc = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kDisc.has_value());
    if (kDisc.has_value()) {
        const int kBeside = at(*kDisc, 46, 36)[0];
        const int kMiddle = at(*kDisc, 32, 36)[0] - kBeside;
        const int kEdge = at(*kDisc, 34, 36)[0] - kBeside;
        std::printf(
            "a faint lamp's image on a floor of %d: its middle %d more, its side %d\n", kBeside, kMiddle, kEdge);
        RAWFRAME_EXPECT(kMiddle > 10 && kEdge > kMiddle * 3 / 4);
    }
}

RAWFRAME_TEST(LampsSharingAClusterEachLightWithTheirOwnColor) {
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
    // The dark floor, a red lamp three meters left and a blue one three
    // right, a meter above it and eight ahead, both in the one cluster:
    // Direct3D 12 once lit each lamp's place with the next one's color.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {0, 0, 0};
    frame.exposure = 0;
    frame.shadows.count = 0;
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    frame.draws = {floor};
    frame.lights3d = {{.position = {-3, -1, -8}, .range = 2.5F, .intensity = {3, 0, 0}},
                      {.position = {3, -1, -8}, .range = 2.5F, .intensity = {0, 0, 3}}};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 2, 0, 0}, .indices = {0, 1}};
    const auto kLamps = drawn(**framer, **made, frame, [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    });
    RAWFRAME_EXPECT(kLamps.has_value());
    if (!kLamps.has_value()) {
        return;
    }
    // The floor below each lamp, three eighths of the half view aside.
    const auto kLeft = at(*kLamps, 20, 39);
    const auto kRight = at(*kLamps, 44, 39);
    std::printf("left %d %d %d, right %d %d %d\n", kLeft[0], kLeft[1], kLeft[2], kRight[0], kRight[1], kRight[2]);
    RAWFRAME_EXPECT(kLeft[0] > 60 && kLeft[0] > 2 * kLeft[2] && kRight[2] > 60 && kRight[2] > 2 * kRight[0]);

    // Either alone reaches the whole floor now. With a closed room about the left
    // one, each keeps to its side of the room's; one that crosses lights both.
    frame.probes = {{.position = {-3, -1, -8}, .half = {3, 1, 6}, .room = 1}};
    frame.clusters.ranges = {0, 1, 0, 1};
    frame.clusters.indices = {0, render_scene::kClosedProbe};
    const auto kSides = [&](float x, std::uint32_t room, bool crosses) {
        frame.lights3d = {{.position = {x, -1, -8}, .range = 30, .intensity = {40, 40, 40}, .room = room}};
        frame.lights3d[0].crosses = crosses;
        const auto kPixels = drawn(**framer, **made, frame, [](std::uint64_t id) {
            return render_scene::engineMesh(id);
        });
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? std::array{at(*kPixels, 20, 39)[0], at(*kPixels, 44, 39)[0]}
                                   : std::array<int, 2>{};
    };
    const auto kWithin = kSides(-3, 1, false);
    const auto kBeside = kSides(3, 0, false);
    const auto kWithinCrosses = kSides(-3, 1, true);
    const auto kBesideCrosses = kSides(3, 0, true);
    std::printf(
        "the room's own lamp %d in it, %d beside it, crossing %d; the other %d in it, %d beside it, crossing %d\n",
        kWithin[0],
        kWithin[1],
        kWithinCrosses[1],
        kBeside[0],
        kBeside[1],
        kBesideCrosses[0]);
    RAWFRAME_EXPECT(kWithin[0] > 60 && kWithin[1] == 0 && kWithinCrosses[1] > 40);
    RAWFRAME_EXPECT(kBeside[1] > 60 && kBeside[0] == 0 && kBesideCrosses[0] > 40);
    // What stands in the room is in it though it faces out of it close by: the floor
    // ten centimeters beneath the top of one is lit by that one's own lamp.
    frame.probes[0].position[1] = -2.85F;
    const auto kFacingOut = kSides(-3, 1, false);
    // Another closed room above it, which it faces and which counts first, changes nothing.
    frame.probes = {{.position = {-3, -0.85F, -8}, .half = {3, 1, 6}, .room = 2}, frame.probes[0]};
    frame.clusters.ranges = {0, 1, 0, 2};
    frame.clusters.indices = {0, render_scene::kClosedProbe, render_scene::kClosedProbe | 1U};
    const auto kFacingAnother = kSides(-3, 1, false);
    std::printf("facing out of its room: %d, into another: %d\n", kFacingOut[0], kFacingAnother[0]);
    RAWFRAME_EXPECT(kFacingOut[0] > 60 && kFacingAnother[0] == kFacingOut[0]);
}

RAWFRAME_TEST(TemporalAntiAliasingBlendsEdgesWithoutGhosts) {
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
    // A box whose near face's left edge falls a quarter texel right of
    // texel 27's center, on the middle row, still: its motion nought.
    SceneFrame frame = looking(true);
    RAWFRAME_EXPECT(frame.temporal.enabled && !frame.temporal.history);
    frame.shadows.count = 0;
    // Pixels compared exactly: undithered.
    frame.dither = false;
    SceneDraw still = box(8, 0.9379F, {1, 1, 1, 1});
    still.previous = still.model;
    frame.draws = {still};
    SceneFrame alone = frame;
    alone.temporal.enabled = false;
    const auto kAlone = drawn(**framer, **made, alone, kMeshes);
    RAWFRAME_EXPECT(kAlone.has_value());
    if (!kAlone.has_value()) {
        return;
    }
    const int kSky = at(*kAlone, 20, 32)[0];
    const int kBox = at(*kAlone, 32, 32)[0];
    RAWFRAME_EXPECT(at(*kAlone, 27, 32)[0] == kSky && at(*kAlone, 28, 32)[0] == kBox);
    // Twenty-four jittered frames, each reusing the picture before: the
    // edge's texel shows the box's share of it.
    std::optional<std::vector<std::byte>> blended;
    for (std::uint64_t index = 0; index < 24; ++index) {
        frame.temporal.jitter = render_scene::temporalJitter(index);
        frame.temporal.history = index > 0;
        blended = drawn(**framer, **made, frame, kMeshes);
    }
    RAWFRAME_EXPECT(blended.has_value());
    if (!blended.has_value()) {
        return;
    }
    const int kEdge = at(*blended, 27, 32)[0];
    std::printf("sky %d, box %d, the edge alone %d, blended %d, inside %d\n",
                kSky,
                kBox,
                at(*kAlone, 27, 32)[0],
                kEdge,
                at(*blended, 32, 32)[0]);
    RAWFRAME_EXPECT(kEdge > kSky + 10 && kEdge < kBox - 10 && std::abs(at(*blended, 32, 32)[0] - kBox) < 4 &&
                    std::abs(at(*blended, 20, 32)[0] - kSky) < 4);
    RAWFRAME_EXPECT((*made)->statistics().framesResolved >= 24 && (*made)->statistics().historyReused >= 23);
    // The box moves two meters right in one frame: where it was is the sky
    // again at once, and where it is, the box.
    SceneDraw moved = still;
    moved.model[12] = 2;
    frame.draws = {moved};
    frame.temporal.jitter = render_scene::temporalJitter(24);
    const auto kMoved = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kMoved.has_value());
    if (!kMoved.has_value()) {
        return;
    }
    std::printf("where it was %d, where it is %d\n", at(*kMoved, 30, 32)[0], at(*kMoved, 42, 32)[0]);
    RAWFRAME_EXPECT(std::abs(at(*kMoved, 30, 32)[0] - kSky) < 6 && std::abs(at(*kMoved, 42, 32)[0] - kBox) < 6);
    // The eye turns about on the spot: what it sees was behind it, so nothing
    // of the picture before is in this one.
    SceneFrame about = frame;
    for (const std::size_t kColumn : {0U, 2U}) {
        for (std::size_t row = 0; row < 4; ++row) {
            about.temporal.previousViewProjection[(kColumn * 4) + row] *= -1;
        }
    }
    const auto kAbout = drawn(**framer, **made, about, kMeshes);
    about.temporal.history = false;
    const auto kFresh = drawn(**framer, **made, about, kMeshes);
    RAWFRAME_EXPECT(kAbout.has_value() && kAbout == kFresh);
    // A dark wire half a texel thick, aslant before the sky, moving sideways
    // by `step` meters a frame, a quarter meter a texel: how much it darkens
    // the sky where it is seen least, of the columns it crosses.
    const auto kWire = [&](float step) {
        constexpr float kTurn = 0.4F;
        SceneDraw wire = box(8, 1, {0, 0, 0, 1});
        wire.model = {std::cos(kTurn) * 30,
                      std::sin(kTurn) * 30,
                      0,
                      0,
                      std::sin(kTurn) * -0.07F,
                      std::cos(kTurn) * 0.07F,
                      0,
                      0,
                      0,
                      0,
                      0.07F,
                      0,
                      0,
                      0,
                      -8,
                      1};
        std::optional<std::vector<std::byte>> seen;
        for (int index = 0; index < 32; ++index) {
            wire.model[12] = step * static_cast<float>(index - 31);
            wire.previous = wire.model;
            wire.previous[12] -= step;
            frame.draws = {wire};
            frame.temporal.jitter = render_scene::temporalJitter(static_cast<std::uint64_t>(index));
            frame.temporal.history = index > 0;
            seen = drawn(**framer, **made, frame, kMeshes);
        }
        int least = 255;
        for (std::uint32_t x = 8; x < kSide - 8 && seen.has_value(); ++x) {
            int darkest = 255;
            for (std::uint32_t y = 0; y < kSide; ++y) {
                darkest = std::min(darkest, at(*seen, x, y)[1]);
            }
            least = std::min(least, at(*seen, x, x < kSide / 2 ? 0 : kSide - 1)[1] - darkest);
        }
        return least;
    };
    const int kStanding = kWire(0);
    const int kMoving = kWire(0.33F);
    std::printf("a wire at rest darkens by %d, one that moves by %d\n", kStanding, kMoving);
    RAWFRAME_EXPECT(kStanding > 10 && kMoving * 2 > kStanding);
    const auto kLightsOf = [](const std::optional<std::vector<std::byte>>& pixels) {
        std::vector<float> lights;
        for (std::uint32_t texel = 0; texel < kSide * kSide && pixels.has_value(); ++texel) {
            lights.push_back(lightAt(*pixels, texel % kSide, texel / kSide)[1]);
        }
        lights.resize(std::size_t{kSide} * kSide);
        return lights;
    };
    // How far 24 pictures of `scene` that follow one another are from the mean
    // of many shifted ones, over how far one alone is.
    const render_scene::Matrix kStraight = frame.projection;
    const auto kOffBy = [&](const char* name, const auto& scene) {
        std::optional<std::vector<std::byte>> followed;
        for (int index = 0; index < 24; ++index) {
            frame.draws = scene(index);
            frame.temporal.jitter = render_scene::temporalJitter(static_cast<std::uint64_t>(index));
            frame.temporal.history = index > 0;
            followed = drawn(**framer, **made, frame, kMeshes);
        }
        SceneFrame fixed = frame;
        fixed.temporal.enabled = false;
        const std::vector<float> kOne = kLightsOf(drawn(**framer, **made, fixed, kMeshes));
        std::vector<float> mean(kOne.size(), 0.0F);
        for (std::uint64_t index = 0; index < 16; ++index) {
            const std::array<float, 2> kOff = render_scene::temporalJitter(index);
            fixed.projection = kStraight;
            fixed.projection[8] -= 2 * kOff[0] / static_cast<float>(kSide);
            fixed.projection[9] += 2 * kOff[1] / static_cast<float>(kSide);
            const std::vector<float> kShifted = kLightsOf(drawn(**framer, **made, fixed, kMeshes));
            for (std::size_t texel = 0; texel < mean.size(); ++texel) {
                mean[texel] += kShifted[texel] / 16;
            }
        }
        const auto kFrom = [&mean](const std::vector<float>& lights) {
            double sum = 0;
            for (std::size_t texel = 0; texel < mean.size(); ++texel) {
                const auto kApart = static_cast<double>(lights[texel] - mean[texel]);
                sum += kApart * kApart;
            }
            return std::sqrt(sum / static_cast<double>(mean.size()));
        };
        const double kFollowed = kFrom(kLightsOf(followed));
        const double kSingle = kFrom(kOne);
        std::printf("%s: off by %.4f, one picture alone by %.4f\n", name, kFollowed, kSingle);
        RAWFRAME_EXPECT(kSingle > 0.005);
        return kFollowed / kSingle;
    };
    // Wires before the sky that creep by a twelfth of a texel, as a far fence
    // does for anybody who walks: an edge, however slow.
    const auto kFence = [](int index) {
        std::vector<SceneDraw> wires;
        for (int at = 0; at < 9; ++at) {
            SceneDraw wire = box(8, 1, {0, 0, 0, 1});
            wire.model[0] = 0.07F;
            wire.model[4] = 4;
            wire.model[5] = 10;
            wire.model[10] = 0.004F;
            wire.model[12] = (static_cast<float>(at - 4) * 1.7F) + (0.02F * static_cast<float>(index - 23));
            wire.previous = wire.model;
            wire.previous[12] -= 0.02F;
            wires.push_back(wire);
        }
        return wires;
    };
    RAWFRAME_EXPECT(kOffBy("a fence that creeps", kFence) < 0.7);
    // Speckled ground beside a car: each row of texels goes a third of a texel
    // farther than the one above. It is one surface, so the past still helps.
    const auto kGround = [](int index) {
        std::vector<SceneDraw> pieces;
        for (int row = 0; row < 9; ++row) {
            const float kBelow = 6 + (3.0F * static_cast<float>(row));
            // Its edges, a texel and a half above and below.
            const float kNear = 48 / (kBelow + 1.5F);
            const float kFar = 48 / (kBelow - 1.5F);
            const float kAway = (kNear + kFar) / 2;
            for (int at = 0; at < 20; ++at) {
                const float kLight = (at * 7 + row * 5) % 11 < 5 ? 0.1F : 0.9F;
                SceneDraw piece = box(8, 1, {kLight, kLight, kLight, 1});
                const float kStarts = (static_cast<float>(at) * 0.15F * kAway) + (0.5F * static_cast<float>(index));
                const float kRound = 3 * kAway;
                piece.model[0] = 0.075F * kAway;
                piece.model[5] = 0.001F;
                piece.model[10] = (kFar - kNear) / 2;
                piece.model[12] = kStarts - (std::floor(kStarts / kRound) * kRound) - (kRound / 2);
                piece.model[13] = -1.5F;
                piece.model[14] = -kAway;
                piece.previous = piece.model;
                piece.previous[12] -= 0.5F;
                pieces.push_back(piece);
            }
        }
        return pieces;
    };
    RAWFRAME_EXPECT(kOffBy("ground beside a car", kGround) < 0.82);
}

RAWFRAME_TEST(AMeteredExposureFindsTheScenesLight) {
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
    // A dim sky of 50 candela per square meter and nothing else, after one as
    // bright as a sunny day's EV100 of 15, metered at ten EV a second, a tenth of
    // a second a frame.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {4096, 4096, 4096};
    frame.shadows.count = 0;
    frame.metering = {
        .enabled = true,
        .settings =
            {.minimum = 0, .maximum = 20, .brighten = 10, .darken = 10, .compensation = 0, .low = 0.1F, .high = 0.9F},
        .elapsed = 0.1F};
    static_cast<void>(drawn(**framer, **made, frame, kMeshes));
    frame.lights.sky = {50, 50, 50};
    std::vector<int> shades;
    for (int drawnFrames = 0; drawnFrames < 14; ++drawnFrames) {
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        shades.push_back(at(*kPixels, 32, 32)[0]);
    }
    // The sky's luminance is 2^5.64: an EV100 of 5.64 + log2(100 / 12.5),
    // reached a stop a frame and then held; the picture as a camera set to
    // it by hand shows it.
    SceneFrame fixed = frame;
    fixed.metering = {};
    fixed.exposure = std::log2(50.0F) + 3;
    auto plain = render_scene_gpu::SceneRenderer::create(*kDevice);
    const auto kFixed = drawn(**framer, **plain, fixed, kMeshes);
    RAWFRAME_EXPECT(kFixed.has_value());
    if (!kFixed.has_value()) {
        return;
    }
    std::printf("metered shades:");
    for (const int kShade : shades) {
        std::printf(" %d", kShade);
    }
    std::printf("; by hand %d\n", at(*kFixed, 32, 32)[0]);
    RAWFRAME_EXPECT(shades.front() < 10 && shades[3] > shades[1] && shades[5] > shades[3]);
    RAWFRAME_EXPECT(std::abs(shades.back() - at(*kFixed, 32, 32)[0]) < 4 && shades.back() == shades[shades.size() - 2]);
    RAWFRAME_EXPECT((*made)->statistics().framesMetered >= 14);
    // Starting, or after a cut, the exposure goes at once to what it
    // measures.
    auto snapping = render_scene_gpu::SceneRenderer::create(*kDevice);
    frame.metering.snap = true;
    const auto kAtOnce = drawn(**framer, **snapping, frame, kMeshes);
    frame.metering.snap = false;
    const auto kThen = drawn(**framer, **snapping, frame, kMeshes);
    RAWFRAME_EXPECT(kAtOnce.has_value() && kThen.has_value());
    if (kAtOnce.has_value() && kThen.has_value()) {
        std::printf("at once %d, then %d\n", at(*kAtOnce, 32, 32)[0], at(*kThen, 32, 32)[0]);
        // The first frame already, though it is drawn before it is metered:
        // nobody sees a dark picture at a cut.
        RAWFRAME_EXPECT(std::abs(at(*kAtOnce, 32, 32)[0] - shades.back()) < 3 &&
                        std::abs(at(*kThen, 32, 32)[0] - shades.back()) < 3);
    }
    // A game's first frame lacks what has not come yet, here the dark wall that
    // fills the view: the one it is first there in stands at its light, not on
    // its way from the sky's.
    auto coming = render_scene_gpu::SceneRenderer::create(*kDevice);
    frame.draws = {box(6, 4, {0.05F, 0.05F, 0.05F, 1})};
    frame.metering.snap = true;
    static_cast<void>(drawn(**framer, **coming, frame, [](std::uint64_t) {
        return nullptr;
    }));
    frame.metering.snap = false;
    const auto kCame = drawn(**framer, **coming, frame, kMeshes);
    std::optional<std::vector<std::byte>> settled;
    for (int each = 0; each < 12; ++each) {
        settled = drawn(**framer, **coming, frame, kMeshes);
    }
    RAWFRAME_EXPECT(kCame.has_value() && settled.has_value());
    if (kCame.has_value() && settled.has_value()) {
        std::printf("a wall that came: %d at first, then %d\n", at(*kCame, 32, 32)[0], at(*settled, 32, 32)[0]);
        RAWFRAME_EXPECT(std::abs(at(*kCame, 32, 32)[0] - at(*settled, 32, 32)[0]) < 3);
    }
    // A cut from day into a room whose lamps are lit a frame later: the eye goes
    // at once by the first picture that has light, so the one after it is right.
    frame.draws.clear();
    frame.lights.sky = {4096, 4096, 4096};
    for (int each = 0; each < 12; ++each) {
        static_cast<void>(drawn(**framer, **coming, frame, kMeshes));
    }
    frame.lights.sky = {0, 0, 0};
    frame.metering.snap = true;
    static_cast<void>(drawn(**framer, **coming, frame, kMeshes));
    frame.lights.sky = {50, 50, 50};
    frame.metering.snap = false;
    static_cast<void>(drawn(**framer, **coming, frame, kMeshes));
    const auto kLitUp = drawn(**framer, **coming, frame, kMeshes);
    RAWFRAME_EXPECT(kLitUp.has_value());
    if (kLitUp.has_value()) {
        std::printf("lamps lit after a cut: %d\n", at(*kLitUp, 32, 32)[0]);
        RAWFRAME_EXPECT(std::abs(at(*kLitUp, 32, 32)[0] - shades.back()) < 3);
    }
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
    RAWFRAME_EXPECT(std::abs(kAces - kAgx) <= 2);
    RAWFRAME_EXPECT(kBrightLinear == 255 && kBrightAgx < 250 && kBrightAgx > kAgx);
}

RAWFRAME_TEST(FxaaSoftensSlantedEdgesAlone) {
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
    // A black box turned a twelfth of a turn about the view's axis, before
    // a middle grey sky: its edges are stairs of whole texels.
    SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {50, 50, 50};
    frame.shadows.count = 0;
    frame.exposure = std::log2(50.0F / (1.2F * 0.18F));
    SceneDraw turned = box(8, 2, {0, 0, 0, 1});
    const float kCos = std::cos(std::numbers::pi_v<float> / 6);
    const float kSin = std::sin(std::numbers::pi_v<float> / 6);
    turned.model[0] = 2 * kCos;
    turned.model[1] = 2 * kSin;
    turned.model[4] = -2 * kSin;
    turned.model[5] = 2 * kCos;
    frame.draws = {turned};
    const auto kHard = drawn(**framer, **made, frame, kMeshes);
    frame.fxaa = true;
    const auto kSoft =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesSmoothed);
    RAWFRAME_EXPECT(kHard.has_value() && kSoft.has_value());
    if (!kHard.has_value() || !kSoft.has_value()) {
        return;
    }
    // Texels neither sky nor box: the stairs' blend.
    const int kSky = at(*kHard, 2, 2)[0];
    const int kBox = at(*kHard, 32, 32)[0];
    const auto kBetween = [kSky, kBox](const std::vector<std::byte>& pixels) {
        int count = 0;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                const int kRed = at(pixels, x, y)[0];
                count += kRed > kBox + 12 && kRed < kSky - 12 ? 1 : 0;
            }
        }
        return count;
    };
    std::printf("sky %d, box %d; between, hard %d, with FXAA %d\n", kSky, kBox, kBetween(*kHard), kBetween(*kSoft));
    RAWFRAME_EXPECT(kSky > kBox + 100 && kBetween(*kHard) < 8 && kBetween(*kSoft) > 30);
    // Away from the edges, nothing changes.
    RAWFRAME_EXPECT(at(*kSoft, 2, 2) == at(*kHard, 2, 2) && at(*kSoft, 32, 32) == at(*kHard, 32, 32));
    RAWFRAME_EXPECT((*made)->statistics().framesSmoothed >= 1);
}

RAWFRAME_TEST(AcesMeetsItsFit) {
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
    frame.tonemapper = render_scene::Tonemapper::Aces;
    struct Vector {
        std::array<float, 3> light;
        std::array<int, 3> shown;
    };
    for (const Vector& kVector : {Vector{.light = {0.62F, 0.33F, 0.09F}, .shown = {205, 166, 92}},
                                  Vector{.light = {0.035F, 0.04F, 0.02F}, .shown = {33, 37, 20}},
                                  Vector{.light = {8, 6, 3}, .shown = {253, 252, 247}}}) {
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
        std::printf("aces %d %d %d\n", kSeen[0], kSeen[1], kSeen[2]);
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

RAWFRAME_TEST(TheLitModelReflectsTheSunAndTheSky) {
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
    // A black ball four meters ahead under the default sun and sky: with
    // no diffuse light at all, what shows is reflected. Where its
    // normal halves the way to the sun and to the eye, the sun's highlight;
    // at its rim, seen at a grazing angle, the sky more than head on.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.draws = {box(4, 1.5F, {0, 0, 0, 1}, render_scene::kSphere)};
    const auto kPixels = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    const int kHighlight = at(*kPixels, 35, 22)[0];
    const int kBelow = at(*kPixels, 32, 40)[0];
    // The sky alone, three stops brighter.
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.exposure -= 3;
    const auto kSkyOnly = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kSkyOnly.has_value());
    if (!kSkyOnly.has_value()) {
        return;
    }
    const int kHeadOn = at(*kSkyOnly, 32, 30)[0];
    const int kRim = at(*kSkyOnly, 20, 30)[0];
    std::printf("highlight %d, below %d; sky alone head on %d, rim %d\n", kHighlight, kBelow, kHeadOn, kRim);
    RAWFRAME_EXPECT(kHighlight > kBelow + 60 && kHeadOn > 0 && kRim > 2 * kHeadOn);
}

RAWFRAME_TEST(TheGroundLightsWhatFacesDown) {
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
    // A white ball under the default sun and sky: its underside is
    // lit by what the ground gives back, and its top is not.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.draws = {box(4, 1.5F, {1, 1, 1, 1}, render_scene::kSphere)};
    const auto kWith = drawn(**framer, **made, frame, kMeshes);
    frame.lights.ground = {0, 0, 0};
    const auto kWithout = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kWith.has_value() && kWithout.has_value());
    if (!kWith.has_value() || !kWithout.has_value()) {
        return;
    }
    std::printf("underside %d without the ground %d; top %d and %d\n",
                at(*kWith, 32, 43)[0],
                at(*kWithout, 32, 43)[0],
                at(*kWith, 32, 21)[0],
                at(*kWithout, 32, 21)[0]);
    RAWFRAME_EXPECT(at(*kWith, 32, 43)[0] > at(*kWithout, 32, 43)[0] + 20 &&
                    std::abs(at(*kWith, 32, 21)[0] - at(*kWithout, 32, 21)[0]) <= 3);
}

RAWFRAME_TEST(ACutFindsThereWhatTheWorldsModelsDraw) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    SceneFrame before = looking();
    before.shadows.count = 0;
    before.dither = false;
    before.draws = {box(4, 1, {1, 1, 1, 1})};
    SceneFrame after = before;
    after.draws = {box(4, 1, {1, 1, 1, 1}, render_scene::kSphere)};
    // The frames a cut to the sphere goes without it, where a frame uploads a
    // part of it, after sixty of the box: with `ahead` bytes a frame for what
    // is out of view: there is room for one. The cylinder, which the World
    // alone shows, has it, until a view to come shows the sphere, small.
    const auto kWithout = [&](std::uint64_t ahead) -> std::uint64_t {
        auto made = render_scene_gpu::SceneRenderer::create(
            *kDevice,
            {.maximumMeshes = 1,
             .uploadBytesPerFrame = (before.clusters.ranges.size() * sizeof(std::uint32_t)) + 24256,
             .uploadBytesAhead = ahead,
             .meshesAhead = 1});
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return 0;
        }
        before.named = {{.mesh = render_scene::kBox, .why = render_scene::NamedFor::View, .size = 1},
                        {.mesh = render_scene::kCylinder, .size = 1}};
        for (int frame = 0; frame < 30; ++frame) {
            RAWFRAME_EXPECT(drawn(**framer, **made, before, kMeshes).has_value());
        }
        before.named.push_back({.mesh = render_scene::kSphere, .why = render_scene::NamedFor::Coming, .size = 0.1F});
        for (int frame = 0; frame < 60; ++frame) {
            RAWFRAME_EXPECT(drawn(**framer, **made, before, kMeshes).has_value());
        }
        RAWFRAME_EXPECT((**made).settled());
        const std::uint64_t kLeftOut = (**made).statistics().modelsLeftOut;
        for (int frame = 0; frame < 60; ++frame) {
            RAWFRAME_EXPECT(drawn(**framer, **made, after, kMeshes).has_value());
        }
        RAWFRAME_EXPECT((**made).settled());
        return (**made).statistics().modelsLeftOut - kLeftOut;
    };
    const std::uint64_t kAhead = kWithout(render_scene_gpu::RendererLimits{}.uploadBytesAhead);
    const std::uint64_t kNone = kWithout(0);
    std::printf("frames without what a cut shows: %llu loaded ahead, %llu not\n",
                static_cast<unsigned long long>(kAhead),
                static_cast<unsigned long long>(kNone));
    RAWFRAME_EXPECT(kAhead == 0 && kNone > 1);
}

/// A recorder of many small writes, as an interface that joins the frames
/// after the scene has.
class Late final : public render::FrameRecorder {
public:
    explicit Late(render::Device& device) : native_(device.native()) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = 256;
        def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
        RAWFRAME_EXPECT(mrhiCreateBuffer(native_, &def, &buffer_) == mrhi_success);
    }
    Late(const Late&) = delete;
    Late& operator=(const Late&) = delete;
    ~Late() override {
        static_cast<void>(mrhiDestroyBuffer(native_, buffer_));
    }

    void plan(render::UploadBudget& uploads, std::uint32_t /*height*/) override {
        uploads.needs(kWrites * render::bufferUploadBytes(4));
    }
    result::Status declare(render::Frame& /*frame*/) override {
        RAWFRAME_EXPECT(mrhiImportBuffer(native_, buffer_, &resource_) == mrhi_success);
        const mrhiAccess kAccess{.resource = resource_,
                                 .kind = mrhi_accessCopyDestination,
                                 .range = {.mipCount = MRHI_REMAINING, .layerCount = MRHI_REMAINING}};
        mrhiPassDef def = mrhiDefaultPassDef();
        def.accesses = &kAccess;
        def.accessCount = 1;
        def.neverCull = true;
        RAWFRAME_EXPECT(mrhiAddPass(native_, &def, &pass_) == mrhi_success);
        return {};
    }
    result::Status record(render::Frame& /*frame*/) override {
        const std::uint32_t kWord = 0;
        bool whole = mrhiPass_Begin(native_, pass_) == mrhi_success;
        for (std::uint64_t each = 0; each < kWrites; ++each) {
            whole = whole && mrhiPass_WriteBuffer(native_, pass_, resource_, 0, &kWord, 4) == mrhi_success;
        }
        whole = mrhiPass_End(native_, pass_) == mrhi_success && whole;
        written += whole ? 1 : 0;
        return {};
    }
    void ended(bool /*submitted*/) noexcept override {
    }

    std::uint64_t written = 0;

private:
    static constexpr std::uint64_t kWrites = 9000;
    mrhiDevice* native_ = nullptr;
    mrhiBufferId buffer_{};
    mrhiResourceId resource_{};
    mrhiPassId pass_{};
};

RAWFRAME_TEST(WhatIsLoadedAheadCostsNoFrameItsRoom) {
    // A view of nearly as many models as it draws, each with a texture, and
    // an interface that joined after it: with 4,000 models named out of view the
    // frames have the commands they need and little beside, and every one of
    // them is made whole.
    constexpr std::size_t kModels = 900;
    constexpr std::uint64_t kFrames = 12;
    const auto kBoxMesh = render_scene::engineMesh(render_scene::kBox);
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t) {
        return kBoxMesh;
    };
    std::map<std::uint64_t, std::shared_ptr<const texture::Texture>> images;
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        std::shared_ptr<const texture::Texture>& image = images[id];
        if (image == nullptr) {
            texture::Texture made{.format = texture::Format::Rgba8Srgb};
            made.levels.push_back({.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{0x80})});
            image = std::make_shared<const texture::Texture>(std::move(made));
        }
        return image;
    };
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.materials.resize(kModels + 1, render_scene::noMaterial());
    frame.textures.resize(kModels + 1);
    for (std::size_t at = 1; at <= kModels; ++at) {
        frame.draws.push_back(box(4, 1, {1, 1, 1, 1}, 0x1000 + at));
        frame.draws.back().material = static_cast<std::uint32_t>(at);
        frame.textures[at].base.id = 0x1000 + at;
        frame.named.push_back({.mesh = 0x1000 + at,
                               .material = static_cast<std::uint32_t>(at),
                               .why = render_scene::NamedFor::View,
                               .size = 1});
    }
    for (std::uint64_t each = 0; each < 4000; ++each) {
        frame.named.push_back({.mesh = 0x10000 + each, .size = 0.1F});
    }
    // The commands of its richest frame, on a device with room for `commands`.
    const auto kDrawn = [&](std::uint32_t commands, std::uint64_t ahead) -> std::uint32_t {
        const auto kDevice = opened({.adapters = render::Adapters::Any, .frameCommandBytes = commands});
        if (kDevice == nullptr) {
            return 0;
        }
        auto framer = render::Framer::create(*kDevice);
        auto view = render_scene_gpu::SceneRenderer::create(*kDevice, {.uploadBytesAhead = ahead});
        RAWFRAME_EXPECT(framer.has_value() && view.has_value());
        if (!framer.has_value() || !view.has_value()) {
            return 0;
        }
        Late late{*kDevice};
        render::RecorderOrder order;
        order.join(**view, 0);
        order.joinLast((**view).ahead());
        order.join(late, 3);
        for (int each = 0; each < 400 && (**view).statistics().frames < kFrames; ++each) {
            (**view).prepare(&frame, kMeshes, kTextures);
            RAWFRAME_EXPECT(framer->get()->finish(kFrameWait).has_value());
            const auto kMade = framer->get()->make(order.recorders(), {.width = kSide, .height = kSide});
            RAWFRAME_EXPECT(kMade.has_value());
            if (!kMade.has_value()) {
                return 0;
            }
        }
        RAWFRAME_EXPECT(framer->get()->finish(kFrameWait).has_value());
        const render_scene_gpu::RendererStatistics kDid = (**view).statistics();
        const render::FrameUsage kMost = framer->get()->statistics().mostUsed;
        std::printf("room for %u command bytes: %u used, %d loaded ahead, %d of %d frames had no room for more\n",
                    commands,
                    kMost.commandBytes,
                    static_cast<int>(kDid.uploadsAhead),
                    static_cast<int>(kDid.framesNoRoomAhead),
                    static_cast<int>(kDid.frames));
        RAWFRAME_EXPECT(late.written >= kFrames && kDid.modelsLeftOut == 0 && kDid.drawCalls == kFrames * kModels);
        RAWFRAME_EXPECT((ahead > 0) == (kDid.uploadsAhead > 0));
        return kMost.commandBytes;
    };
    constexpr std::uint32_t kPlenty = std::uint32_t{4} << 20U;
    const std::uint32_t kAlone = kDrawn(kPlenty, 0);
    if (kAlone > 0) {
        static_cast<void>(kDrawn(kAlone + (std::uint32_t{96} << 10U), std::uint64_t{8} << 20U));
    }
}

RAWFRAME_TEST(TheMeshLongestNotDrawnGoesForAnothersRoom) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // Room for two. Every mesh is the engine's box, by another identity.
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice, {.maximumMeshes = 2, .meshesAhead = 0});
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    render_scene_gpu::SceneRenderer& renderer = **made;
    const auto kBoxMesh = render_scene::engineMesh(render_scene::kBox);
    // The box with so many vertices more.
    const auto kLarger = [&kBoxMesh](std::size_t vertices) {
        auto larger = std::make_shared<mesh::Mesh>(*kBoxMesh);
        larger->positions.resize(vertices, larger->positions.back());
        larger->shading.resize(vertices, larger->shading.back());
        return std::shared_ptr<const mesh::Mesh>{std::move(larger)};
    };
    constexpr std::uint64_t kHalf = 100;
    constexpr std::uint64_t kWhole = 102;
    const auto kHalfMesh = kLarger(16000);
    const auto kWholeMesh = kLarger(32000);
    // One larger than any of the buffers meshes share.
    constexpr std::uint64_t kLargest = 103;
    const auto kLargestMesh = kLarger(2500000);
    // Those let go of are read again only where it is said.
    std::set<std::uint64_t> gone;
    std::set<std::uint64_t> asked;
    const render_scene_gpu::MeshSource kMeshes = {[&](std::uint64_t id) {
                                                      asked.insert(id);
                                                      return gone.contains(id) ? nullptr
                                                             : id == kLargest  ? kLargestMesh
                                                             : id == kWhole    ? kWholeMesh
                                                             : id >= kHalf     ? kHalfMesh
                                                                               : kBoxMesh;
                                                  },
                                                  [&](std::uint64_t id) {
                                                      return std::optional{mesh::extentOf(id == kLargest ? *kLargestMesh
                                                                                          : id == kWhole ? *kWholeMesh
                                                                                          : id >= kHalf  ? *kHalfMesh
                                                                                                         : *kBoxMesh)};
                                                  }};
    const std::array kExpected = {mesh::extentOf(*kWholeMesh), mesh::extentOf(*kLargestMesh)};
    renderer.expect(kExpected);
    const auto kDraws = [&](std::initializer_list<std::uint64_t> meshes) {
        SceneFrame frame = looking();
        for (const std::uint64_t kMesh : meshes) {
            frame.draws.push_back(box(4, 1, {1, 1, 1, 1}, kMesh));
            frame.named.push_back({.mesh = kMesh, .why = render_scene::NamedFor::View, .size = 1});
        }
        const std::uint64_t kLeftOut = renderer.statistics().modelsLeftOut;
        RAWFRAME_EXPECT(drawn(**framer, renderer, frame, kMeshes).has_value());
        return renderer.statistics().modelsLeftOut - kLeftOut;
    };
    // The third takes the room of the first, not of the second, drawn since.
    RAWFRAME_EXPECT(kDraws({1, 2}) == 0 && kDraws({2}) == 0 && renderer.statistics().meshesUploaded == 2);
    RAWFRAME_EXPECT(kDraws({3}) == 0 && kDraws({2, 3}) == 0);
    RAWFRAME_EXPECT(renderer.statistics().meshesUploaded == 3 && renderer.statistics().meshesLetGo == 1);
    RAWFRAME_EXPECT(!renderer.meshesPast().has_value());
    // More than there is room for in one frame: those past it are left out,
    // and it is said once.
    RAWFRAME_EXPECT(kDraws({4, 5, 6, 7}) == 2);
    const auto kPast = renderer.meshesPast();
    RAWFRAME_EXPECT(kPast.has_value() && kPast->mesh == 6 && kPast->count == 2 && kPast->drawn == 2);
    // Those there stay for as long as they are drawn: nothing is uploaded
    // for one that finds no room.
    const std::uint64_t kUploaded = renderer.statistics().meshesUploaded;
    for (int frame = 0; frame < 5; ++frame) {
        RAWFRAME_EXPECT(kDraws({4, 5, 6, 7}) == 2 && kDraws({3, 4, 5}) == 1);
    }
    RAWFRAME_EXPECT(renderer.statistics().meshesUploaded == kUploaded && !renderer.meshesPast().has_value());
    // A view that turns to one it lacks and one it holds keeps the latter,
    // the one longer not drawn.
    RAWFRAME_EXPECT(kDraws({5}) == 0 && kDraws({3, 4}) == 0);
    RAWFRAME_EXPECT(renderer.statistics().meshesUploaded == kUploaded + 1);
    // All of them lie in what was made for the largest, which finds its room in
    // that of two let go beside each other, however often.
    for (int round = 0; round < 3; ++round) {
        RAWFRAME_EXPECT(kDraws({kHalf, kHalf + 1}) == 0 && kDraws({1, 2}) == 0 && kDraws({kWhole, 1}) == 0);
    }
    // And the largest in the one made for it, uploaded over some frames.
    for (int frame = 0; frame < 100 && (frame == 0 || !renderer.settled()); ++frame) {
        static_cast<void>(kDraws({kLargest}));
    }
    RAWFRAME_EXPECT(renderer.settled());
    RAWFRAME_EXPECT(renderer.statistics().meshBlocksLate == 0);
    // What is whole on the device is drawn without its source. Once another took
    // its room it waits for that, and the frame is not settled until then.
    const std::vector<std::uint64_t> kSent = renderer.takeSent();
    RAWFRAME_EXPECT(std::ranges::contains(kSent, kLargest) && renderer.takeSent().empty());
    gone = {1, kLargest};
    RAWFRAME_EXPECT(kDraws({kLargest}) == 0 && renderer.settled());
    RAWFRAME_EXPECT(kDraws({2, 3}) == 0 && kDraws({1}) == 1 && !renderer.settled());
    gone = {};
    RAWFRAME_EXPECT(kDraws({1}) == 0 && renderer.settled());
    // One that is only near is asked for where it has a place, and no more of
    // them than there are places: whoever gives them may have to read them.
    const auto kNear = [&](render_scene_gpu::SceneRenderer& by, std::initializer_list<std::uint64_t> meshes) {
        SceneFrame frame = looking();
        for (const std::uint64_t kMesh : meshes) {
            frame.draws.push_back(box(4, 1, {1, 1, 1, 1}, kMesh));
            frame.named.push_back({.mesh = kMesh, .why = render_scene::NamedFor::View, .size = 1});
        }
        for (std::uint64_t mesh = 10; mesh < 20; ++mesh) {
            gone.insert(mesh);
            frame.named.push_back({.mesh = mesh, .why = render_scene::NamedFor::World, .size = 1});
        }
        asked.clear();
        RAWFRAME_EXPECT(drawn(**framer, by, frame, kMeshes).has_value());
        return std::ranges::count_if(asked, [](std::uint64_t mesh) {
            return mesh >= 10;
        });
    };
    RAWFRAME_EXPECT(kNear(renderer, {1, 2}) == 0 && renderer.settled());
    const auto kFresh = render_scene_gpu::SceneRenderer::create(*kDevice, {.maximumMeshes = 2, .meshesAhead = 0});
    RAWFRAME_EXPECT(kFresh.has_value());
    if (kFresh.has_value()) {
        RAWFRAME_EXPECT(kNear(**kFresh, {1}) <= 1 && kNear(**kFresh, {1}) == 1);
    }
}
