// A material's own program lights its model on the device on
// lavapipe: the scene's containers linked with a material written by hand
// (tests/materials/checker.slang), built by tools/gen_shaders.py as the
// cook builds a game's. Skips where no adapter answers, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "fixture.h"
#include "generated/checker_container.h"
#include "generated/checker_shadow_container.h"
#include "generated/facing_graph_scene_container.h"
#include "generated/facing_graph_shadow_container.h"
#include "generated/faded_graph_scene_container.h"
#include "generated/faded_graph_shadow_container.h"
#include "generated/faded_scene_container.h"
#include "generated/faded_shadow_container.h"
#include "generated/heights_graph_scene_container.h"
#include "generated/heights_graph_shadow_container.h"
#include "generated/rising_graph_scene_container.h"
#include "generated/rising_graph_shadow_container.h"
#include "generated/spaced_graph_scene_container.h"
#include "generated/spaced_graph_shadow_container.h"
#include "generated/tinted_graph_scene_container.h"
#include "generated/tinted_graph_shadow_container.h"
#include "generated/valued_graph_scene_container.h"
#include "generated/valued_graph_shadow_container.h"
#include "generated/windy_graph_scene_container.h"
#include "generated/windy_graph_shadow_container.h"
#include "programs.h"
#include "rawframe/base/color.h"
#include "rawframe/base/half.h"
#include "rawframe/material/material.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene/wind.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace rawframe;
using render_scene::SceneDraw;
using render_scene::SceneFrame;
using namespace rawframe::scene_fixture;

namespace {

std::shared_ptr<const material::ProgramMaterial> checker() {
    return programOf(kCheckerContainer, kCheckerShadowContainer, material::Shading::Unlit);
}

} // namespace

RAWFRAME_TEST(AMaterialsOwnProgramLightsItsModel) {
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
    // A white box four meters ahead in the dark, exposed so fifty nits are
    // middle grey, its material second in the frame's.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {0, 0, 0};
    frame.exposure = std::log2(50.0F / (1.2F * 0.18F));
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[15] = 1;
    frame.materials = {render_scene::noMaterial(), states};
    // The pixels of the box's face strongly red, and strongly green.
    const auto kCounted = [](const std::vector<std::byte>& pixels) {
        std::array<int, 2> counted{};
        for (std::uint32_t y = 16; y < 48; ++y) {
            for (std::uint32_t x = 16; x < 48; ++x) {
                const std::array<int, 3> kAt = at(pixels, x, y);
                counted[0] += kAt[0] > kAt[1] + 60 && kAt[0] > kAt[2] + 60 ? 1 : 0;
                counted[1] += kAt[1] > kAt[0] + 60 && kAt[1] > kAt[2] + 60 ? 1 : 0;
            }
        }
        return counted;
    };
    // Without its program, the blob's white; with it, the checkerboard,
    // once its pipelines are made.
    frame.programs = {nullptr, nullptr};
    const auto kPlain = drawn(**framer, **made, frame, kMeshes);
    frame.programs = {nullptr, checker()};
    const auto kOwn =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kPlain.has_value() && kOwn.has_value());
    if (!kPlain.has_value() || !kOwn.has_value()) {
        return;
    }
    const std::array<int, 2> kWhite = kCounted(*kPlain);
    const std::array<int, 2> kChecked = kCounted(*kOwn);
    const render_scene_gpu::RendererStatistics kStatistics = (*made)->statistics();
    std::printf(
        "plain red %d green %d, program red %d green %d, center %d %d %d; program models drawn %llu, waiting %llu; "
        "programs refused %llu%s%s\n",
        kWhite[0],
        kWhite[1],
        kChecked[0],
        kChecked[1],
        at(*kOwn, 32, 32)[0],
        at(*kOwn, 32, 32)[1],
        at(*kOwn, 32, 32)[2],
        static_cast<unsigned long long>(kStatistics.programModelsDrawn),
        static_cast<unsigned long long>(kStatistics.programModelsWaiting),
        static_cast<unsigned long long>(kStatistics.programsRefused),
        kStatistics.programRefusal.empty() ? "" : ", the first by ",
        kStatistics.programRefusal.c_str());
    RAWFRAME_EXPECT(kStatistics.programsRefused == 0 && kWhite[0] == 0 && kWhite[1] == 0 && kChecked[0] > 100 &&
                    kChecked[1] > 100 && kStatistics.programModelsDrawn > 0);
    // The material's program changed, as a recooked graph's does while a
    // game plays: once the new one draws, the old one's pipelines
    // are let go, not held as long as the renderer.
    frame.programs = {nullptr, checker()};
    const auto kChanged =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    static_cast<void>(drawn(**framer, **made, frame, kMeshes));
    std::printf("programs held after the change %llu\n",
                static_cast<unsigned long long>((*made)->statistics().programsHeld));
    RAWFRAME_EXPECT(kChanged.has_value() && (*made)->statistics().programsHeld == 1);
}

RAWFRAME_TEST(AMaskedProgramMaterialIsCutWhereItsProgramSays) {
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
    // The checkerboard masked at a half: its program clears the red
    // cells, so the prepass cuts them away and the dark behind shows
    // there; its blob, its states alone, would cut nothing.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {0, 0, 0};
    frame.exposure = std::log2(50.0F / (1.2F * 0.18F));
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[14] = 0.5F;
    states[15] = 1;
    frame.materials = {render_scene::noMaterial(), states};
    frame.programs = {nullptr, checker()};
    const auto kCut =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kCut.has_value());
    if (!kCut.has_value()) {
        return;
    }
    std::array<int, 3> counted{};
    for (std::uint32_t y = 16; y < 48; ++y) {
        for (std::uint32_t x = 16; x < 48; ++x) {
            const std::array<int, 3> kAt = at(*kCut, x, y);
            counted[0] += kAt[0] > kAt[1] + 60 && kAt[0] > kAt[2] + 60 ? 1 : 0;
            counted[1] += kAt[1] > kAt[0] + 60 && kAt[1] > kAt[2] + 60 ? 1 : 0;
            counted[2] += kAt[0] + kAt[1] + kAt[2] < 30 ? 1 : 0;
        }
    }
    std::printf("masked: red %d, green %d, dark %d\n", counted[0], counted[1], counted[2]);
    // No face is culled, so through the front's holes the back's green
    // cells show too, and the dark where both are cut.
    RAWFRAME_EXPECT(counted[0] == 0 && counted[1] > 400 && counted[2] > 100);
}

RAWFRAME_TEST(AMaskedProgramMaterialCastsOnlyWhatItsProgramLeaves) {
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
    // The sun's shadows' scene (renderer_test.cpp): a white floor two meters
    // below the eye and a box above it eight meters ahead, its shadow on the
    // floor behind it and to its left. The box is the checkerboard masked
    // at a half: its states alone cut nothing, so it casts all its shadow;
    // its program clears its red cells, so light passes through it.
    SceneFrame frame = looking();
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    SceneDraw cube = box(8, 0.5F, {1, 1, 1, 1});
    cube.material = 1;
    frame.draws = {floor, cube};
    frame.shadows.casters = frame.draws;
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = 2;
    }
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[14] = 0.5F;
    states[15] = 1;
    frame.materials = {render_scene::noMaterial(), states};
    // The floor's red in the shadow, summed over a window of it.
    const auto kShade = [](const std::vector<std::byte>& pixels) {
        int sum = 0;
        for (std::uint32_t y = 38; y < 41; ++y) {
            for (std::uint32_t x = 28; x < 32; ++x) {
                sum += at(pixels, x, y)[0];
            }
        }
        return sum;
    };
    frame.programs = {nullptr, nullptr};
    const auto kWhole = drawn(**framer, **made, frame, kMeshes);
    frame.programs = {nullptr, checker()};
    const auto kCut =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    frame.shadows.count = 0;
    const auto kUnshaded = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kWhole.has_value() && kCut.has_value() && kUnshaded.has_value());
    if (!kWhole.has_value() || !kCut.has_value() || !kUnshaded.has_value()) {
        return;
    }
    const int kWholeShade = kShade(*kWhole);
    const int kCutShade = kShade(*kCut);
    const int kNoShade = kShade(*kUnshaded);
    std::printf("the shadow's window: whole caster %d, cut by its program %d, no shadow %d\n",
                kWholeShade,
                kCutShade,
                kNoShade);
    RAWFRAME_EXPECT(kWholeShade + 200 < kCutShade && kCutShade + 200 < kNoShade);
}

RAWFRAME_TEST(AGraphMaterialDrawsAsItsHandwrittenTwinDoes) {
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
    // The proof: faded.material as rawframe.material writes it
    // (faded_graph.slang, checked word for word by material's tests) and
    // the same written by hand (faded.slang), each built by gen_shaders.py
    // as the cook builds a game's, draw a box lit by the default sun, its
    // texture four texels of four colors and alphas, pixel for pixel alike.
    texture::Texture four{.format = texture::Format::Rgba8Srgb};
    four.levels.push_back({.width = 2,
                           .height = 2,
                           .bytes = {std::byte{230},
                                     std::byte{40},
                                     std::byte{40},
                                     std::byte{255},
                                     std::byte{40},
                                     std::byte{200},
                                     std::byte{60},
                                     std::byte{96},
                                     std::byte{50},
                                     std::byte{70},
                                     std::byte{220},
                                     std::byte{180},
                                     std::byte{240},
                                     std::byte{240},
                                     std::byte{200},
                                     std::byte{24}}});
    const auto kFour = std::make_shared<const texture::Texture>(std::move(four));
    const render_scene_gpu::TextureSource kTextures = [&kFour](std::uint64_t id) {
        return id == 0xa44ecb4a39ac5cc8ULL ? kFour : nullptr;
    };
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    frame.textures = {{}, {.base = {.id = 0xa44ecb4a39ac5cc8ULL}}};
    frame.programs = {nullptr, programOf(kFadedGraphScene, kFadedGraphShadow, material::Shading::Lit)};
    const auto kGraph = drawnWith(
        **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn, kTextures);
    frame.programs = {nullptr, programOf(kFadedScene, kFadedShadow, material::Shading::Lit)};
    const auto kHand = drawnWith(
        **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn, kTextures);
    frame.programs = {nullptr, nullptr};
    const auto kBlob = drawn(**framer, **made, frame, kMeshes, kTextures);
    RAWFRAME_EXPECT(kGraph.has_value() && kHand.has_value() && kBlob.has_value());
    if (!kGraph.has_value() || !kHand.has_value() || !kBlob.has_value()) {
        return;
    }
    // Not a picture both would draw anyway: the blob's white material draws
    // another, and the box's face shows more than one texel's shade.
    std::size_t differing = 0;
    std::size_t fromBlob = 0;
    std::array<int, 3> least{255, 255, 255};
    std::array<int, 3> most{};
    for (std::uint32_t y = 16; y < 48; ++y) {
        for (std::uint32_t x = 16; x < 48; ++x) {
            const std::array<int, 3> kGraphAt = at(*kGraph, x, y);
            differing += kGraphAt != at(*kHand, x, y) ? 1 : 0;
            fromBlob += kGraphAt != at(*kBlob, x, y) ? 1 : 0;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                least.at(channel) = std::min(least.at(channel), kGraphAt.at(channel));
                most.at(channel) = std::max(most.at(channel), kGraphAt.at(channel));
            }
        }
    }
    std::printf("graph against hand: %zu pixels differ; against the blob %zu; red %d to %d, green %d to %d\n",
                differing,
                fromBlob,
                least[0],
                most[0],
                least[1],
                most[1]);
    RAWFRAME_EXPECT(*kGraph == *kHand && fromBlob > 500 && most[0] - least[0] > 40 && most[1] - least[1] > 40);
}

RAWFRAME_TEST(AMovingMaterialRisesWithThePresentedWorldsTimeAndItsShadowWithIt) {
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
    // The sun's shadows' scene again, its box red and drawn by
    // rising.material as rawframe.material writes it (rising_graph.slang),
    // lifted a meter a second of the presented World's time: in the
    // picture, through the depth prepass, and into the shadow map.
    SceneFrame frame = looking();
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    SceneDraw cube = box(8, 0.5F, {1, 0, 0, 1});
    cube.material = 1;
    frame.draws = {floor, cube};
    frame.shadows.casters = frame.draws;
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = 2;
    }
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    auto rising = programOf(kRisingGraphScene, kRisingGraphShadow, material::Shading::Lit);
    material::ProgramMaterial moving = *rising;
    moving.moves = true;
    frame.programs = {nullptr, std::make_shared<const material::ProgramMaterial>(std::move(moving))};
    // The red box's rows, averaged; and the floor's red in the shadow, over
    // a window of it.
    const auto kRow = [](const std::vector<std::byte>& pixels) {
        double rows = 0;
        int count = 0;
        for (std::uint32_t y = 0; y < 64; ++y) {
            for (std::uint32_t x = 0; x < 64; ++x) {
                const std::array<int, 3> kAt = at(pixels, x, y);
                if (kAt[0] > kAt[1] + 60 && kAt[0] > kAt[2] + 60) {
                    rows += y;
                    ++count;
                }
            }
        }
        return count > 0 ? rows / count : -1.0;
    };
    const auto kShade = [](const std::vector<std::byte>& pixels) {
        int sum = 0;
        for (std::uint32_t y = 38; y < 41; ++y) {
            for (std::uint32_t x = 28; x < 32; ++x) {
                sum += at(pixels, x, y)[0];
            }
        }
        return sum;
    };
    frame.time = {0, 0};
    const auto kNow =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    frame.time = {1, 1};
    const auto kLater = drawn(**framer, **made, frame, kMeshes);
    // Far above, its shadow is gone from the floor below.
    frame.time = {40, 40};
    const auto kAbove = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kNow.has_value() && kLater.has_value() && kAbove.has_value());
    if (!kNow.has_value() || !kLater.has_value() || !kAbove.has_value()) {
        return;
    }
    const render_scene_gpu::RendererStatistics kStatistics = (*made)->statistics();
    std::printf("rising: the box's row %.1f, a second later %.1f; the shadow's window %d, far above %d; program "
                "models drawn %llu, waiting %llu, refused %llu%s%s\n",
                kRow(*kNow),
                kRow(*kLater),
                kShade(*kNow),
                kShade(*kAbove),
                static_cast<unsigned long long>(kStatistics.programModelsDrawn),
                static_cast<unsigned long long>(kStatistics.programModelsWaiting),
                static_cast<unsigned long long>(kStatistics.programsRefused),
                kStatistics.programRefusal.empty() ? "" : ": ",
                kStatistics.programRefusal.c_str());
    RAWFRAME_EXPECT(kRow(*kNow) > 0 && kRow(*kLater) > 0 && kRow(*kLater) + 3 < kRow(*kNow));
    RAWFRAME_EXPECT(kRow(*kAbove) < 0 && kShade(*kNow) + 200 < kShade(*kAbove));
    RAWFRAME_EXPECT(kStatistics.programsRefused == 0);
}

RAWFRAME_TEST(AMaterialReadsTexturesInBothStages) {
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
    // The rising box's scene, its box drawn by heights.material: its red,
    // green, and blue the products of two textures each, one read by the
    // texel at a slot of the scene's and one past its texture's corner; its lift the sum of a texel's
    // alpha, wrapped to the second of a half-float texture's two, and of a
    // coarser level's.
    SceneFrame frame = looking();
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    SceneDraw cube = box(8, 0.5F, {1, 1, 1, 1});
    cube.material = 1;
    frame.draws = {floor, cube};
    frame.shadows.casters = frame.draws;
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = 2;
    }
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    // Each texture by its identity, `black` in place of one's, the box
    // lifted `lift` meters by the half-float texture, as a half's bits, and
    // `coarse` by the coarser level.
    struct Shown {
        std::uint64_t black = 0;
        std::uint16_t lift = 0;
        bool coarse = false;
    };
    std::uint64_t pictures = 0;
    const auto kDrawn = [&](const Shown& shown) {
        // Under names of its own, so that none is what the picture before held.
        const std::uint64_t kOf = ++pictures << 8U;
        frame.textures = {{},
                          {.base = {.id = kOf | 0xa1},
                           .packed = {.id = kOf | 0xa2},
                           .emission = {.id = kOf | 0xa3},
                           .normal = {.id = kOf | 0xa4},
                           .own = {{{.id = kOf | 0xa5}, {.id = kOf | 0xa6}, {.id = kOf | 0xb1}, {.id = kOf | 0xb2}}}}};
        material::ProgramMaterial program = *programOf(kHeightsGraphScene, kHeightsGraphShadow, material::Shading::Lit);
        program.moves = true;
        using material::TextureRead;
        using material::TextureStage;
        program.textures = {{.texture = {.id = kOf | 0xa1}},
                            {.texture = {.id = kOf | 0xa2}},
                            {.texture = {.id = kOf | 0xa3}, .read = TextureRead::Texel},
                            {.texture = {.id = kOf | 0xa4}},
                            {.texture = {.id = kOf | 0xa5}},
                            {.texture = {.id = kOf | 0xa6}, .read = TextureRead::Texel},
                            {.texture = {.id = kOf | 0xb1}, .stage = TextureStage::Vertex, .read = TextureRead::Texel},
                            {.texture = {.id = kOf | 0xb2}, .stage = TextureStage::Vertex}};
        frame.programs = {nullptr, std::make_shared<const material::ProgramMaterial>(std::move(program))};
        std::map<std::uint64_t, std::shared_ptr<const texture::Texture>> held;
        const auto kHold = [&held, kOf](std::uint64_t id, texture::Texture texture) {
            held[kOf | id] = std::make_shared<const texture::Texture>(std::move(texture));
        };
        const auto kPlain = [](std::array<int, 4> texel) {
            texture::Texture plain{.format = texture::Format::Rgba8};
            plain.levels.push_back({.width = 1, .height = 1, .bytes = {}});
            for (const int kChannel : texel) {
                plain.levels[0].bytes.push_back(static_cast<std::byte>(kChannel));
            }
            return plain;
        };
        const std::array<std::pair<std::uint64_t, std::array<int, 4>>, 6> kColors = {{{0xa1, {255, 0, 0, 255}},
                                                                                      {0xa2, {255, 255, 255, 255}},
                                                                                      {0xa3, {0, 255, 0, 255}},
                                                                                      {0xa4, {255, 255, 255, 255}},
                                                                                      {0xa5, {0, 0, 255, 255}},
                                                                                      {0xa6, {255, 255, 255, 255}}}};
        for (const auto& [kId, kColor] : kColors) {
            kHold(kId, kPlain(kId == shown.black ? std::array<int, 4>{0, 0, 0, 255} : kColor));
        }
        texture::Texture heights{.format = texture::Format::Rgba16Float};
        heights.levels.push_back({.width = 2, .height = 1, .bytes = std::vector<std::byte>(16)});
        heights.levels[0].bytes[14] = static_cast<std::byte>(shown.lift & 0xffU);
        heights.levels[0].bytes[15] = static_cast<std::byte>(shown.lift >> 8U);
        kHold(0xb1, std::move(heights));
        texture::Texture levels{.format = texture::Format::Rgba8};
        levels.levels.push_back({.width = 2, .height = 2, .bytes = std::vector<std::byte>(16)});
        levels.levels.push_back({.width = 1,
                                 .height = 1,
                                 .bytes = std::vector<std::byte>(4, shown.coarse ? std::byte{255} : std::byte{0})});
        kHold(0xb2, std::move(levels));
        const render_scene_gpu::TextureSource kTextures = [&held](std::uint64_t id) {
            const auto kFound = held.find(id);
            return kFound == held.end() ? nullptr : kFound->second;
        };
        auto pixels = drawnWith(
            **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn, kTextures);
        RAWFRAME_EXPECT(pixels.has_value() && (*made)->statistics().programsRefused == 0);
        if ((*made)->statistics().programsRefused != 0) {
            std::printf("refused: %s\n", (*made)->statistics().programRefusal.c_str());
        }
        return pixels.has_value() ? *std::move(pixels) : std::vector<std::byte>(64 * 64 * 4);
    };
    // The box's front, four pixels a side about the picture's middle.
    const auto kFront = [](const std::vector<std::byte>& pixels) {
        std::array<int, 3> sums{};
        for (std::uint32_t y = 31; y < 33; ++y) {
            for (std::uint32_t x = 31; x < 33; ++x) {
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    sums.at(channel) += at(pixels, x, y).at(channel);
                }
            }
        }
        return sums;
    };
    // Without its color a channel keeps the white of the surface's
    // reflection, about half of what is shown.
    const std::vector<std::byte> kWhole = kDrawn({});
    const std::array<int, 3> kWhite = kFront(kWhole);
    for (std::uint64_t id = 0xa1; id <= 0xa6; ++id) {
        const std::array<int, 3> kWithout = kFront(kDrawn({.black = id}));
        const auto kChannel = static_cast<std::size_t>((id - 0xa1) / 2);
        std::printf("texture %llx black: %d %d %d of %d %d %d\n",
                    static_cast<unsigned long long>(id),
                    kWithout[0],
                    kWithout[1],
                    kWithout[2],
                    kWhite[0],
                    kWhite[1],
                    kWhite[2]);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(channel == kChannel ? kWithout.at(channel) + 200 < kWhite.at(channel)
                                                : std::abs(kWithout.at(channel) - kWhite.at(channel)) < 24);
        }
    }
    // The top row the box covers: the first, from above, that lifting it
    // forty meters away changes. A meter by either texture is the same
    // picture.
    const std::vector<std::byte> kGone = kDrawn({.lift = 0x5100});
    const auto kTop = [&kGone](const std::vector<std::byte>& pixels) {
        for (std::uint32_t y = 0; y < 64; ++y) {
            if (at(pixels, 32, y) != at(kGone, 32, y)) {
                return static_cast<int>(y);
            }
        }
        return 64;
    };
    const std::vector<std::byte> kByTexel = kDrawn({.lift = 0x3c00});
    const std::vector<std::byte> kByLevel = kDrawn({.coarse = true});
    const auto kShade = [](const std::vector<std::byte>& pixels) {
        int sum = 0;
        for (std::uint32_t y = 38; y < 41; ++y) {
            for (std::uint32_t x = 28; x < 32; ++x) {
                sum += at(pixels, x, y)[0];
            }
        }
        return sum;
    };
    std::printf("the box's top row %d, a meter up %d by a texel and %d by a level; its shadow's window %d, gone %d\n",
                kTop(kWhole),
                kTop(kByTexel),
                kTop(kByLevel),
                kShade(kWhole),
                kShade(kGone));
    RAWFRAME_EXPECT(kTop(kByTexel) + 3 < kTop(kWhole) && kByTexel == kByLevel);
    RAWFRAME_EXPECT(kShade(kWhole) + 200 < kShade(kGone));
}

RAWFRAME_TEST(AMaterialKnowsTheFaceItIsDrawnOn) {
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
    // facing.material as rawframe.material writes it (facing_graph.slang),
    // unlit: green where the face drawn is the front, red where it
    // is the back. A box ahead shows its fronts; a box round the eye, its
    // backs alone, which a double-sided material has.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[render_scene::kFlagsAt] = static_cast<float>(render_scene::kUnlitFlag | render_scene::kDoubleSidedFlag);
    frame.materials = {render_scene::noMaterial(), states};
    frame.programs = {nullptr, programOf(kFacingGraphScene, kFacingGraphShadow, material::Shading::Unlit)};
    const auto kCenter = [&](SceneDraw draw) -> std::array<int, 3> {
        draw.material = 1;
        frame.draws = {draw};
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{};
    };
    const std::array<int, 3> kAhead = kCenter(box(4, 1.5F, {1, 1, 1, 1}));
    const std::array<int, 3> kAround = kCenter(box(0, 3, {1, 1, 1, 1}));
    std::printf(
        "ahead %d %d %d, around %d %d %d\n", kAhead[0], kAhead[1], kAhead[2], kAround[0], kAround[1], kAround[2]);
    // Tone mapped, so neither is pure: each well past its other channels.
    RAWFRAME_EXPECT(kAhead[1] > kAhead[0] + 50 && kAhead[1] > kAhead[2] + 50);
    RAWFRAME_EXPECT(kAround[0] > kAround[1] + 50 && kAround[0] > kAround[2] + 50);
}

RAWFRAME_TEST(AFaceIsSeenFromBehindOnlyWhereItsMaterialIsDoubleSided) {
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
    constexpr std::uint64_t kToward = 1;
    constexpr std::uint64_t kAway = 2;
    const std::array<std::shared_ptr<const mesh::Mesh>, 2> kHeld = {leaf(1), leaf(-1)};
    const render_scene_gpu::MeshSource kMeshes = [&kHeld](std::uint64_t id) {
        return kHeld.at(id - 1);
    };
    // Drawn by the engine's own pipelines and by a program's, each with the
    // prepass's depth alone, with its surfaces, and at four samples a pixel.
    for (const bool kOwn : {false, true}) {
        for (const int kPass : {0, 1, 2}) {
            const auto kSeen = [&](std::uint64_t mesh, float across, bool doubled) {
                SceneFrame frame = looking();
                frame.shadows.count = 0;
                frame.dither = false;
                frame.occlusion = {.enabled = kPass == 1, .radius = 1, .intensity = 1};
                frame.samples = kPass == 2 ? 4 : 1;
                render_scene::MaterialBlob states = render_scene::noMaterial();
                states[render_scene::kFlagsAt] =
                    static_cast<float>(render_scene::kUnlitFlag | (doubled ? render_scene::kDoubleSidedFlag : 0));
                frame.materials = {render_scene::noMaterial(), states};
                frame.programs = {nullptr,
                                  kOwn ? programOf(kFacingGraphScene, kFacingGraphShadow, material::Shading::Unlit)
                                       : nullptr};
                SceneDraw one = box(4, 1, {1, 1, 1, 1}, mesh);
                one.model[0] = across;
                one.material = 1;
                frame.draws = {one};
                return drawnWhole(**framer, **made, frame, kMeshes)
                    .value_or(std::vector<std::byte>(std::size_t{kSide} * kSide * 4));
            };
            const std::vector<std::byte> kFront = kSeen(kToward, 1, false);
            const std::vector<std::byte> kBack = kSeen(kAway, 1, false);
            // The leaf hides the sky, or it is all there is.
            RAWFRAME_EXPECT(at(kFront, 32, 32) != at(kBack, 32, 32));
            RAWFRAME_EXPECT(at(kBack, 32, 32) == at(kBack, 32, 4));
            RAWFRAME_EXPECT(at(kSeen(kAway, 1, true), 32, 32) != at(kBack, 32, 32));
            // A mirrored model shows the faces it would unmirrored.
            RAWFRAME_EXPECT(kSeen(kToward, -1, false) == kFront);
            RAWFRAME_EXPECT(kSeen(kAway, -1, false) == kBack);
        }
    }
}

RAWFRAME_TEST(AMirroredModelsFrontCastsTheShadowItsDrawnFrontShould) {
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
    // A leaf lying over a floor, its front up to the eye and the sun, masked
    // at a half by a program whose fronts alone are opaque: drawn and
    // casting, mirrored or not, the same picture.
    const std::array<std::shared_ptr<const mesh::Mesh>, 2> kHeld = {render_scene::engineMesh(render_scene::kBox),
                                                                    leaf(1)};
    const render_scene_gpu::MeshSource kMeshes = [&kHeld](std::uint64_t id) {
        return id == render_scene::kBox ? kHeld[0] : kHeld[1];
    };
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[14] = 0.5F;
    states[15] = 1;
    const auto kSeen = [&](float across, bool casts) {
        SceneFrame frame = looking();
        SceneDraw floor = box(8, 1, {1, 1, 1, 1});
        floor.model[0] = 10;
        floor.model[5] = 0.1F;
        floor.model[10] = 10;
        floor.model[13] = -2;
        SceneDraw one = box(5, 1, {1, 1, 1, 1}, 0x1eaf);
        one.material = 1;
        // Its up along the view, its front up.
        one.model = {across, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, -0.8F, -5, 1};
        frame.draws = {floor, one};
        frame.shadows.casters = frame.draws;
        for (std::size_t at = 0; at < frame.shadows.count; ++at) {
            frame.shadows.cascades[at].firstCaster = 0;
            frame.shadows.cascades[at].casterCount = casts ? 2 : 1;
        }
        frame.materials = {render_scene::noMaterial(), states};
        frame.programs = {nullptr, programOf(kFacingGraphScene, kFacingGraphShadow, material::Shading::Unlit)};
        return drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    };
    const auto kPlain = kSeen(1, true);
    const auto kMirrored = kSeen(-1, true);
    const auto kNone = kSeen(1, false);
    RAWFRAME_EXPECT(kPlain.has_value() && kMirrored.has_value() && kNone.has_value());
    if (!kPlain.has_value() || !kMirrored.has_value() || !kNone.has_value()) {
        return;
    }
    const auto kDarker = [&](const std::vector<std::byte>& pixels) {
        int darker = 0;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                darker += at(pixels, x, y)[0] + 20 < at(*kNone, x, y)[0] ? 1 : 0;
            }
        }
        return darker;
    };
    std::printf("in shadow: %d pixels, mirrored %d; the leaf's green %d and %d\n",
                kDarker(*kPlain),
                kDarker(*kMirrored),
                at(*kPlain, 32, 37)[1],
                at(*kMirrored, 32, 37)[1]);
    RAWFRAME_EXPECT(kDarker(*kPlain) > 10 && at(*kPlain, 32, 37)[1] > at(*kPlain, 32, 37)[0] + 50);
    RAWFRAME_EXPECT(*kMirrored == *kPlain);
}

RAWFRAME_TEST(AMaterialReadsItsParametersFromItsBlob) {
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
    // tinted.material as rawframe.material writes it (tinted_graph.slang),
    // unlit, its color its tint parameter's: the vector after its
    // blob's nine, green as its default says, then red as an instance
    // would say. The material is the second of three, so the stride
    // between blobs is read too.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    frame.programs = {nullptr, programOf(kTintedGraphScene, kTintedGraphShadow, material::Shading::Unlit), nullptr};
    const auto kCenter = [&](std::array<float, 3> tint) -> std::array<int, 3> {
        render_scene::MaterialBlob states = render_scene::noMaterial();
        states[15] = 1;
        std::ranges::copy(tint, states.begin() + material::kBlobFloats);
        render_scene::MaterialBlob other = render_scene::noMaterial();
        std::ranges::copy(std::array<float, 3>{0, 0, 1}, other.begin() + material::kBlobFloats);
        frame.materials = {render_scene::noMaterial(), states, other};
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{};
    };
    const std::array<int, 3> kGreen = kCenter({0, 1, 0});
    const std::array<int, 3> kRed = kCenter({1, 0, 0});
    std::printf("default %d %d %d, overridden %d %d %d\n", kGreen[0], kGreen[1], kGreen[2], kRed[0], kRed[1], kRed[2]);
    // Tone mapped, so neither is pure: each well past its other channels.
    RAWFRAME_EXPECT(kGreen[1] > kGreen[0] + 50 && kGreen[1] > kGreen[2] + 50);
    RAWFRAME_EXPECT(kRed[0] > kRed[1] + 50 && kRed[0] > kRed[2] + 50);
}

RAWFRAME_TEST(AMaterialBendsToTheWindTheProcessorKnows) {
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
    // windy.material as rawframe.material writes it (windy_graph.slang),
    // unlit: its color says the wind where each pixel stands. The same box is
    // drawn in the color `windAt` gives for that place, by the tinted
    // material: the device's wind and the processor's are one, across gusts,
    // over the wrap and at places below nought.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[15] = 1;
    material::ProgramMaterial windy = *programOf(kWindyGraphScene, kWindyGraphShadow, material::Shading::Unlit);
    windy.moves = true;
    frame.programs = {nullptr,
                      std::make_shared<const material::ProgramMaterial>(std::move(windy)),
                      programOf(kTintedGraphScene, kTintedGraphShadow, material::Shading::Unlit)};
    const auto kPicture = [&](std::uint32_t with, std::array<float, 3> tint) {
        render_scene::MaterialBlob tinted = states;
        std::ranges::copy(tint, tinted.begin() + material::kBlobFloats);
        frame.materials = {render_scene::noMaterial(), states, tinted};
        SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
        shown.material = with;
        frame.draws = {shown};
        return drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn)
            .value_or(std::vector<std::byte>(std::size_t{4} * kSide * kSide));
    };
    int lowest = 255;
    int highest = 0;
    float movedMost = 0;
    for (int at = 0; at < 60; ++at) {
        // The first with a size that divides exactly. The rest with one that
        // does not, across the strip where the pattern repeats, whose cell is
        // the one a device's division may miss.
        const bool kRepeats = at >= 24 && at < 48;
        const render_scene::SceneWind kWind =
            kRepeats ? render_scene::SceneWind{.velocity = {5, -4},
                                               .gust = 0.8F,
                                               .gustSize = render_scene::kWindWrap / 137,
                                               .drift = {4070, 4070}}
                     : render_scene::SceneWind{.velocity = {5, -4},
                                               .gust = 0.8F,
                                               .gustSize = 16,
                                               .drift = {4090.0F - (static_cast<float>(at) * 3), 7.5F}};
        frame.eye = kRepeats ? std::array<double, 3>{-26.5 + ((at - 24) * 1.4), 1, -24.0 + ((at - 24) * 1.35)}
                             : std::array<double, 3>{-60.0 + (at * 7.3), 1, 25.0 - (at * 11.9)};
        frame.wind = {kWind, kWind};
        // The middle pixel's place on the box's face, two and a half meters
        // ahead; and in the last twelve pictures what a coach and a fan do to
        // the air there, over the wind.
        const std::array<double, 3> kPlace = {frame.eye[0] + (2.5 / 64), frame.eye[1] - (2.5 / 64), frame.eye[2] - 2.5};
        std::array<float, 2> there = render_scene::windAt(kWind, kPlace[0], kPlace[2]);
        frame.moved = {};
        if (at >= 48) {
            const double kAside = 0.4 + ((at - 48) * 0.4);
            const std::array<render_scene::AirPiece, 2> kPieces = {
                render_scene::AirPiece{.from = {kPlace[0] - kAside, 1, kPlace[2] + 14},
                                       .to = {kPlace[0] - kAside, 1, kPlace[2] - 3},
                                       .radius = 0.5F,
                                       .reach = {6, 4},
                                       .age = {0.8F, 0.1F},
                                       .life = 3,
                                       .flow = {0, 0, -6},
                                       .ends = 2,
                                       .rough = 0.6F},
                render_scene::AirPiece{.from = {kPlace[0] + 1, 0, kPlace[2]},
                                       .to = {kPlace[0] + 1, 0.5, kPlace[2]},
                                       .radius = 0.2F,
                                       .reach = {5, 5},
                                       .life = 2,
                                       .outward = -2,
                                       .around = 3}};
            std::size_t leftOut = 0;
            frame.moved[0] = render_scene::packedAir(kPieces, frame.eye, leftOut);
            const std::array<float, 3> kMoved = render_scene::airAt(frame.moved[0], kPlace);
            movedMost = std::max(movedMost, std::hypot(kMoved[0], kMoved[2]));
            there = {there[0] + kMoved[0], there[1] + kMoved[2]};
        }
        const std::array<int, 3> kBent = scene_fixture::at(kPicture(1, {}), 32, 32);
        const std::array<int, 3> kKnown =
            scene_fixture::at(kPicture(2, {0.5F + (0.05F * there[0]), 0.5F + (0.05F * there[1]), 0}), 32, 32);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            RAWFRAME_EXPECT(std::abs(kBent.at(channel) - kKnown.at(channel)) <= 1);
        }
        if (std::abs(kBent[0] - kKnown[0]) > 1 || std::abs(kBent[1] - kKnown[1]) > 1) {
            std::printf(
                "place %d: the device %d %d, the processor %d %d\n", at, kBent[0], kBent[1], kKnown[0], kKnown[1]);
        }
        lowest = std::min(lowest, kBent[0]);
        highest = std::max(highest, kBent[0]);
    }
    std::printf("the wind's red from %d to %d\n", lowest, highest);
    // The gusts differ from place to place, by some 20 levels over these: a wind
    // that is the same everywhere would agree with the processor's and prove
    // nothing. Half of that tells the two apart, wherever the gusts lie.
    RAWFRAME_EXPECT(highest > lowest + 10 && movedMost > 1);
    // Its vertices rise with it: half a meter in a steady wind of five meters
    // a second.
    const auto kTop = [](const std::vector<std::byte>& pixels) {
        for (std::uint32_t y = 0; y < kSide; ++y) {
            if (scene_fixture::at(pixels, 32, y)[1] > scene_fixture::at(pixels, 32, y)[2] + 60) {
                return static_cast<int>(y);
            }
        }
        return static_cast<int>(kSide);
    };
    frame.wind = {};
    frame.moved = {};
    const int kStill = kTop(kPicture(1, {}));
    frame.wind[0].velocity = {5, 0};
    const int kRisen = kTop(kPicture(1, {}));
    std::printf("the box's top row %d, in the wind %d\n", kStill, kRisen);
    RAWFRAME_EXPECT(kStill < 32 && kRisen + 4 <= kStill && kRisen + 9 >= kStill);
    // And as far in a source's air as in a wind as fast, for its vertices
    // read the same rows as its pixels.
    frame.wind = {};
    const std::array<render_scene::AirPiece, 1> kFan = {
        render_scene::AirPiece{.from = {frame.eye[0], frame.eye[1], frame.eye[2] - 20},
                               .to = {frame.eye[0], frame.eye[1], frame.eye[2] + 20},
                               .radius = 10,
                               .reach = {6, 6},
                               .life = 2,
                               .flow = {5, 0, 0}}};
    std::size_t leftOut = 0;
    frame.moved[0] = render_scene::packedAir(kFan, frame.eye, leftOut);
    frame.moved[1] = frame.moved[0];
    const int kFanned = kTop(kPicture(1, {}));
    std::printf("in a source's air %d\n", kFanned);
    RAWFRAME_EXPECT(kFanned == kRisen);
}

RAWFRAME_TEST(AMaterialReadsItsModelsAndItsEyesSpaces) {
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
    // spaced.material as rawframe.material writes it (spaced_graph.slang),
    // unlit: red by how far its point lies along its model's z, one
    // on the engine box's face toward the eye, green by how squarely its
    // normal faces the eye in the eye's axes. Two boxes, near and small,
    // far and large, show the same yellow at the middle of the view, though
    // the World's place of that face differs.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[15] = 1;
    frame.materials = {render_scene::noMaterial(), states};
    frame.programs = {nullptr, programOf(kSpacedGraphScene, kSpacedGraphShadow, material::Shading::Unlit)};
    const auto kCenter = [&](SceneDraw draw) -> std::array<int, 3> {
        draw.material = 1;
        frame.draws = {draw};
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{};
    };
    const std::array<int, 3> kNear = kCenter(box(4, 1.5F, {1, 1, 1, 1}));
    const std::array<int, 3> kFar = kCenter(box(9, 3, {1, 1, 1, 1}));
    std::printf("near %d %d %d, far %d %d %d\n", kNear[0], kNear[1], kNear[2], kFar[0], kFar[1], kFar[2]);
    for (const std::array<int, 3>& kSeen : {kNear, kFar}) {
        RAWFRAME_EXPECT(std::abs(kSeen[0] - kSeen[1]) < 20 && kSeen[0] > kSeen[2] + 80);
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        RAWFRAME_EXPECT(std::abs(kNear.at(channel) - kFar.at(channel)) <= 6);
    }
}

RAWFRAME_TEST(AMeshIsPaintedAndGivesItsMaterialItsValues) {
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
    // The engine's box with a dark paint at every vertex, and with the paint
    // and both sets of values: a color, and half a meter up.
    constexpr std::uint32_t kPaint = 0x102080FF;
    constexpr std::array<float, 3> kValue = {0.5F, 0.25F, 0.75F};
    auto painted = std::make_shared<mesh::Mesh>(*render_scene::engineMesh(render_scene::kBox));
    painted->colors.assign(painted->positions.size(), 0xFF802010U);
    auto valued = std::make_shared<mesh::Mesh>(*painted);
    valued->values[0].assign(valued->positions.size(),
                             {base::halfOf(kValue[0]), base::halfOf(kValue[1]), base::halfOf(kValue[2]), 0});
    valued->values[1].assign(valued->positions.size(), {0, base::halfOf(0.5F), 0, 0});
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t id) -> std::shared_ptr<const mesh::Mesh> {
        return id == 0xa1 ? painted : id == 0xa2 ? valued : render_scene::engineMesh(id);
    };
    // Lit, over a floor its shadow falls on: a painted box is a plain one of
    // that color, and leaves the plain one drawn after it as it is.
    SceneFrame frame = looking();
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    render_scene::MaterialBlob states = render_scene::noMaterial();
    states[15] = 1;
    material::ProgramMaterial moved = *programOf(kValuedGraphScene, kValuedGraphShadow, material::Shading::Unlit);
    moved.moves = true;
    frame.materials = {render_scene::noMaterial(), states, states};
    std::ranges::copy(kValue, frame.materials[2].begin() + material::kBlobFloats);
    frame.programs = {nullptr,
                      std::make_shared<const material::ProgramMaterial>(std::move(moved)),
                      programOf(kTintedGraphScene, kTintedGraphShadow, material::Shading::Unlit)};
    const auto kPicture = [&](std::uint64_t mesh, std::array<float, 4> color, std::uint32_t with, float up) {
        SceneDraw shown = box(8, 0.5F, color, mesh);
        shown.model[12] = -1.5F;
        shown.model[13] = up;
        shown.material = with;
        SceneDraw plain = box(8, 0.5F, {1, 1, 1, 1});
        plain.model[12] = 1.5F;
        frame.draws = {shown, plain, floor};
        for (SceneDraw& draw : frame.draws) {
            draw.previous = draw.model;
        }
        frame.shadows.casters = frame.draws;
        for (std::size_t at = 0; at < frame.shadows.count; ++at) {
            frame.shadows.cascades[at].firstCaster = 0;
            frame.shadows.cascades[at].casterCount = 3;
        }
        return (with == 0
                    ? drawn(**framer, **made, frame, kMeshes)
                    : drawnWith(
                          **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn))
            .value_or(std::vector<std::byte>{});
    };
    const auto kFurthest = [](const std::vector<std::byte>& left, const std::vector<std::byte>& right) {
        int most = left.empty() || left.size() != right.size() ? 255 : 0;
        for (std::size_t at = 0; most < 255 && at < left.size(); ++at) {
            most = std::max(most, std::abs(std::to_integer<int>(left[at]) - std::to_integer<int>(right[at])));
        }
        return most;
    };
    const std::vector<std::byte> kPlain = kPicture(render_scene::kBox, base::colorAndAlphaOf(kPaint), 0, 0);
    const int kPaintOff = kFurthest(kPicture(0xa1, {1, 1, 1, 1}, 0, 0), kPlain);
    // The paint tints a program's color as it does the engine's own; the
    // second set moves the box and its shadow, the first is its color.
    const std::vector<std::byte> kTinted = kPicture(render_scene::kBox, base::colorAndAlphaOf(kPaint), 2, 0.5F);
    const int kValueOff = kFurthest(kPicture(0xa2, {1, 1, 1, 1}, 1, 0), kTinted);
    // A mesh without values gives noughts.
    const std::array<int, 3> kNone = at(kPicture(render_scene::kBox, {1, 1, 1, 1}, 1, 0), 26, 32);
    std::printf("the paint %d off, the values %d, a plain mesh's %d %d %d; the pictures %d apart\n",
                kPaintOff,
                kValueOff,
                kNone[0],
                kNone[1],
                kNone[2],
                kFurthest(kPlain, kTinted));
    RAWFRAME_EXPECT(kPaintOff <= 1 && kValueOff <= 1 && kFurthest(kPlain, kTinted) > 40);
    RAWFRAME_EXPECT(kNone[0] + kNone[1] + kNone[2] < 12);
}

#if RAWFRAME_THREADS

RAWFRAME_TEST(ABackIsNeverBlackWhileItsPipelinesAreMade) {
    // What a game names before it shows is drawn right at once: a leaf seen from
    // behind by its own program. Then it comes under a decal: until its lit pass
    // has a pipeline for that, what lies behind it shows, and not depth without
    // color.
    constexpr execution::OwnerId kOwner{1};
    std::atomic<bool> released = false; // outlives the workers that read it
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 2}};
    RAWFRAME_EXPECT(workers.admitOwner(kOwner, {.maximumPendingTasks = 64}).has_value());
    const auto kDevice = opened({.adapters = render::Adapters::Any, .builders = &workers, .builder = kOwner});
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    const auto kLeaf = leaf(-1);
    const render_scene_gpu::MeshSource kMeshes = [&kLeaf](std::uint64_t) {
        return kLeaf;
    };
    texture::Texture flat{.format = texture::Format::Rgba8Srgb};
    flat.levels.push_back({.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{255})});
    const auto kFlat = std::make_shared<const texture::Texture>(std::move(flat));
    const render_scene_gpu::TextureSource kTextures = [&kFlat](std::uint64_t) {
        return kFlat;
    };
    const auto kMiddle = [&](const SceneFrame& frame) {
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{};
    };
    const auto kWhole = [&](const SceneFrame& frame) {
        // Till the driver has made all, what no frame shows yet too.
        const auto kDone = [&] {
            return (**made).statistics().frames > 0 && (**made).settled() && kDevice->pipelinesOpen() == 0;
        };
        for (int wait = 0; wait < 60'000 && !kDone(); ++wait) {
            kMiddle(frame);
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        return kMiddle(frame);
    };
    render_scene::MaterialBlob both = render_scene::noMaterial();
    both[render_scene::kFlagsAt] = static_cast<float>(render_scene::kUnlitFlag | render_scene::kDoubleSidedFlag);
    // The engine's own pipelines first, those under decals among them.
    SceneFrame decaled = looking();
    decaled.shadows.count = 0;
    decaled.draws = {box(4, 1.5F, {1, 1, 1, 1}, 0x1eaf)};
    decaled.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 0, 1, 0}, .indices = {0}};
    render_scene::SceneDecal decal{.color = {0, 1, 0, 1}, .texture = 0xde};
    // Beside the leaf's middle.
    decal.toBox = {4, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1, 0, 4, 0, 4, 1};
    decaled.decals = {decal};
    const std::array<int, 3> kSky = kWhole(decaled);
    // Then the leaf's from both sides, without a decal and before it is seen.
    SceneFrame plain = decaled;
    plain.decals.clear();
    plain.materials = {render_scene::noMaterial(), both};
    plain.programs = {nullptr, programOf(kFacingGraphScene, kFacingGraphShadow, material::Shading::Unlit)};
    kMiddle(plain);
    kWhole(plain);
    plain.draws[0].material = 1;
    for (int worker = 0; worker < 2; ++worker) {
        RAWFRAME_EXPECT(workers
                            .submit(kOwner,
                                    execution::Priority::Normal,
                                    [&released]() noexcept {
                                        released.wait(false);
                                    })
                            .has_value());
    }
    const std::array<int, 3> kLeafs = kMiddle(plain);
    SceneFrame under = plain;
    under.decals = {decal};
    const std::array<int, 3> kMeanwhile = kMiddle(under);
    const bool kWaited = !(**made).settled();
    released = true;
    released.notify_all();
    const std::array<int, 3> kThen = kWhole(under);
    std::printf("the sky %d %d %d, the leaf %d %d %d; under the decal %d %d %d, then %d %d %d\n",
                kSky[0],
                kSky[1],
                kSky[2],
                kLeafs[0],
                kLeafs[1],
                kLeafs[2],
                kMeanwhile[0],
                kMeanwhile[1],
                kMeanwhile[2],
                kThen[0],
                kThen[1],
                kThen[2]);
    RAWFRAME_EXPECT(kWaited && kMeanwhile == kSky);
    RAWFRAME_EXPECT(kLeafs != kSky && kThen == kLeafs);
}

RAWFRAME_TEST(FramesGoOnHoweverManyPipelinesWait) {
    // Of a hundred materials each asks for its program's pipelines, three and
    // more, as many in a frame as it has time for, and none is compiled: the
    // frames go on without them. A device of its library's own defaults owes 256
    // answers at the most and takes no frame after that.
    constexpr std::uint64_t kAsking = 100;
    constexpr execution::OwnerId kOwner{1};
    std::atomic<bool> released = false; // outlives the workers that read it
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 2}};
    RAWFRAME_EXPECT(workers.admitOwner(kOwner, {.maximumPendingTasks = 4}).has_value());
    const auto kDevice = opened({.adapters = render::Adapters::Any, .builders = &workers, .builder = kOwner});
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    SceneFrame frame = looking();
    frame.draws = {box(4, 1.5F, {1, 1, 1, 1})};
    // The scene's own pipelines first, however long this machine compiles them:
    // something is left until a picture is drawn that lacks nothing.
    RAWFRAME_EXPECT((**made).lacking().things > 0);
    for (int wait = 0; wait < 6'000 && (**made).lacking().things > 0; ++wait) {
        RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value());
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    RAWFRAME_EXPECT((**made).statistics().frames > 0 && (**made).lacking().things == 0);
    const auto kHold = [&] {
        released = false;
        for (int worker = 0; worker < 2; ++worker) {
            RAWFRAME_EXPECT(workers
                                .submit(kOwner,
                                        execution::Priority::Normal,
                                        [&released]() noexcept {
                                            released.wait(false);
                                        })
                                .has_value());
        }
    };
    const auto kRelease = [&] {
        released = true;
        released.notify_all();
    };
    const auto kAsk = [&frame](std::uint64_t count) {
        render_scene::MaterialBlob cut = render_scene::noMaterial();
        cut[render_scene::kCutoffAt] = 0.25F;
        for (std::uint64_t each = 0; each < count; ++each) {
            frame.programs.push_back(checker());
            frame.materials.push_back(cut);
            frame.draws.push_back(box(4, 0.1F, {1, 1, 1, 1}));
            frame.draws.back().material = static_cast<std::uint32_t>(frame.programs.size() - 1);
        }
    };
    const render_scene_gpu::RendererStatistics& kCounts = (**made).statistics();
    frame.programs = {nullptr};
    frame.materials = {render_scene::noMaterial()};
    // Materials that go while theirs are still compiled leave nothing behind:
    // what nobody names is answered too, and let go.
    kHold();
    kAsk(4);
    const auto kAllAsk = [&](std::uint64_t count) {
        bool goesOn = true;
        for (int index = 0; goesOn && index < 1000 && kCounts.programsHeld < count; ++index) {
            goesOn = drawn(**framer, **made, frame, kMeshes).has_value();
        }
        return goesOn && kCounts.programsHeld == count;
    };
    RAWFRAME_EXPECT(kAllAsk(4));
    frame.programs = {nullptr};
    frame.materials = {render_scene::noMaterial()};
    frame.draws.resize(1);
    RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value() && kCounts.programsHeld == 4);
    kRelease();
    for (int wait = 0; wait < 6'000 && kCounts.programsHeld > 0; ++wait) {
        RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value());
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    RAWFRAME_EXPECT(kCounts.programsHeld == 0);
    kHold();
    kAsk(kAsking);
    bool goesOn = kAllAsk(kAsking);
    const std::uint64_t kBefore = kCounts.frames;
    const std::uint64_t kWaited = kCounts.programModelsWaiting;
    for (int index = 0; goesOn && index < 2; ++index) {
        goesOn = drawn(**framer, **made, frame, kMeshes).has_value();
    }
    RAWFRAME_EXPECT(goesOn && kCounts.programsHeld == kAsking && kCounts.programsRefused == 0 &&
                    kCounts.frames == kBefore + 2 && kCounts.programModelsDrawn == 0 &&
                    kCounts.programModelsWaiting == kWaited + (2 * kAsking));
    // It lacks them, but not once it draws none of them: what is made for later
    // holds no picture up.
    RAWFRAME_EXPECT((**made).lacking().things > 0);
    frame.draws.resize(1);
    RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value() && (**made).lacking().things == 0);
    // More than one frame has time to ask for, and only the last of them casts
    // a shadow into the picture, from out of view.
    for (int each = 0; each < 100; ++each) {
        frame.programs.push_back(checker());
        frame.materials.push_back(render_scene::noMaterial());
    }
    frame.shadows.casters = {frame.draws.front()};
    frame.shadows.casters.back().material = static_cast<std::uint32_t>(frame.programs.size() - 1);
    RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value() && (**made).lacking().things > 0);
    frame.shadows.casters.clear();
    RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value() && (**made).lacking().things == 0);
    // Before anything is drawn nobody can tell what the first picture needs.
    frame.draws.clear();
    RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value() && (**made).lacking().things > 0);
    // Nobody waits for what goes with its renderer.
    made->reset();
    kRelease();
}

#endif
