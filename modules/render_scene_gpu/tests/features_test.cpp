// The feature groups drawn on lavapipe, each from a graph's
// material as rawframe.material writes it, built by tools/gen_shaders.py
// as the cook builds a game's: a coat over a rough base and
// the probes it reflects, an anisotropy's stretched highlight,
// glass showing what lies behind it, blurring it when rough,
// and letting the sun through, itself seen through the air, and a
// see-through caster's partial shadow. Skips where no adapter answers, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "fixture.h"
#include "generated/brushed_graph_scene_container.h"
#include "generated/brushed_graph_shadow_container.h"
#include "generated/coated_graph_scene_container.h"
#include "generated/coated_graph_shadow_container.h"
#include "generated/frosted_graph_scene_container.h"
#include "generated/frosted_graph_shadow_container.h"
#include "generated/glass_graph_scene_container.h"
#include "generated/glass_graph_shadow_container.h"
#include "generated/leaf_graph_scene_container.h"
#include "generated/leaf_graph_shadow_container.h"
#include "generated/water_graph_scene_container.h"
#include "generated/water_graph_shadow_container.h"
#include "programs.h"
#include "rawframe/base/half.h"
#include "rawframe/material/material.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <utility>
#include <vector>

using namespace rawframe;
using render_scene::SceneDraw;
using render_scene::SceneFrame;
using namespace rawframe::scene_fixture;

RAWFRAME_TEST(ACoatShinesOverARoughBase) {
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
    // A black ball under the default sun, rough (0.9), its highlight spread
    // thin; then coated.material as rawframe.material writes it
    // (coated_graph.slang), the same base under a smooth coat, which
    // gathers the sun's highlight where the plain one spreads it.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw ball = box(4, 1.5F, {0, 0, 0, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {ball};
    render_scene::MaterialBlob rough = render_scene::noMaterial();
    rough[7] = 0.9F;
    frame.materials = {render_scene::noMaterial(), rough};
    const auto kPlain = drawn(**framer, **made, frame, kMeshes);
    frame.programs = {nullptr, programOf(kCoatedGraphScene, kCoatedGraphShadow, material::Shading::Lit)};
    const auto kCoated =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kPlain.has_value() && kCoated.has_value());
    if (!kPlain.has_value() || !kCoated.has_value()) {
        return;
    }
    // The brightest red in each: the sun's highlight.
    const auto kBrightest = [](const std::vector<std::byte>& pixels) {
        int most = 0;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                most = std::max(most, at(pixels, x, y)[0]);
            }
        }
        return most;
    };
    const int kRough = kBrightest(*kPlain);
    const int kShining = kBrightest(*kCoated);
    std::printf("highlight rough %d, coated %d\n", kRough, kShining);
    RAWFRAME_EXPECT(kShining > kRough + 30);
    // Beside the coat's highlight nothing shines but the black base. It lies in
    // the coat, whose index is near its own, and gives back a fortieth of what
    // it does in air.
    frame.lights.sky = frame.lights.ground = {0, 0, 0};
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.exposure = 10;
    const auto kBeside = [&] {
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        std::array<int, 3> most{};
        for (std::uint32_t y = 0; kPixels.has_value() && y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                if (at(*kPixels, x, y)[0] > most[0]) {
                    most = {at(*kPixels, x, y)[0], static_cast<int>(x), static_cast<int>(y)};
                }
            }
        }
        // Six pixels toward the ball's middle: some 30 degrees on.
        constexpr int kMiddle = static_cast<int>(kSide) / 2;
        const auto kOn = [](int from) {
            return static_cast<std::uint32_t>(from + (6 * (from < kMiddle ? 1 : -1)));
        };
        return kPixels.has_value() ? lightAt(*kPixels, kOn(most[1]), kOn(most[2]))[0] : -1.0F;
    };
    const float kWithin = kBeside();
    frame.programs.clear();
    const float kInAir = kBeside();
    std::printf("a black base beside the highlight: in air %.4f, in a coat %.4f\n",
                static_cast<double>(kInAir),
                static_cast<double>(kWithin));
    RAWFRAME_EXPECT(kInAir > 0.05F && kWithin >= 0 && kWithin < 0.1F * kInAir);
}

RAWFRAME_TEST(AnAnisotropyStretchesTheHighlightAlongItsTurn) {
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
    // brushed.material as rawframe.material writes it (brushed_graph.slang)
    // on a black ball under the default sun, no sky or ground: its
    // roughness stretched
    // along the mesh's tangent turned by its turn parameter. The sun's
    // highlight, the pixels at least half as red as the brightest, is
    // drawn out one way unturned and the other way turned a quarter.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    SceneDraw ball = box(4, 1.5F, {0, 0, 0, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {ball};
    frame.programs = {nullptr, programOf(kBrushedGraphScene, kBrushedGraphShadow, material::Shading::Lit)};
    const auto kSpread = [&](float turn) -> std::array<int, 2> {
        render_scene::MaterialBlob states = render_scene::noMaterial();
        states[material::kBlobFloats] = turn;
        frame.materials = {render_scene::noMaterial(), states};
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        if (!kPixels.has_value()) {
            return {};
        }
        int most = 0;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                most = std::max(most, at(*kPixels, x, y)[0]);
            }
        }
        std::array<int, 4> bounds = {static_cast<int>(kSide), static_cast<int>(kSide), -1, -1};
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                if (at(*kPixels, x, y)[0] * 2 >= most && most > 0) {
                    bounds = {std::min(bounds[0], static_cast<int>(x)),
                              std::min(bounds[1], static_cast<int>(y)),
                              std::max(bounds[2], static_cast<int>(x)),
                              std::max(bounds[3], static_cast<int>(y))};
                }
            }
        }
        return {bounds[2] - bounds[0] + 1, bounds[3] - bounds[1] + 1};
    };
    const std::array<int, 2> kAlong = kSpread(0);
    const std::array<int, 2> kTurned = kSpread(1.5707964F);
    std::printf("highlight unturned %d by %d, turned %d by %d\n", kAlong[0], kAlong[1], kTurned[0], kTurned[1]);
    RAWFRAME_EXPECT((kAlong[0] > kAlong[1]) != (kTurned[0] > kTurned[1]));
    RAWFRAME_EXPECT(std::max(kAlong[0], kAlong[1]) >= 2 * std::min(kAlong[0], kAlong[1]));
}

RAWFRAME_TEST(AGlassShowsWhatLiesBehindIt) {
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
    // A red box six meters ahead and a ball between, drawn after it as the
    // translucent are: white and plain, it hides the box; of glass.material
    // as rawframe.material writes it (glass_graph.slang), it shows
    // the box through itself, a copy of what the opaque models made.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw back = box(6, 2, {1, 0, 0, 1});
    SceneDraw ball = box(3, 0.8F, {1, 1, 1, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {back, ball};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    seenThrough(frame);
    const auto kPlain = drawn(**framer, **made, frame, kMeshes);
    // Its program transmits, as the cook says of it.
    auto glass = std::make_shared<material::ProgramMaterial>(
        *programOf(kGlassGraphScene, kGlassGraphShadow, material::Shading::Lit));
    glass->transmits = true;
    frame.programs = {nullptr, glass};
    const auto kGlass =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kPlain.has_value() && kGlass.has_value());
    if (!kPlain.has_value() || !kGlass.has_value()) {
        return;
    }
    const std::array<int, 3> kHidden = at(*kPlain, 32, 32);
    const std::array<int, 3> kSeen = at(*kGlass, 32, 32);
    std::printf("through the ball: plain %d %d %d, glass %d %d %d\n",
                kHidden[0],
                kHidden[1],
                kHidden[2],
                kSeen[0],
                kSeen[1],
                kSeen[2]);
    RAWFRAME_EXPECT(std::abs(kHidden[0] - kHidden[1]) < 30);
    RAWFRAME_EXPECT(kSeen[0] > kSeen[1] + 60 && kSeen[0] > kSeen[2] + 60);
}

RAWFRAME_TEST(AWaterTakesMoreLightTheDeeperItIs) {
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
    // A water's surface three meters ahead, facing the eye, over a white bed
    // that shines by itself, half a meter behind it on the left and three
    // meters on the right; and a glass ball before the deep, which shows the
    // water, not the bed without it. water.material as rawframe.material
    // writes it (water_graph.slang) lets red through least.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw shallow = box(3 + 0.5F + 2, 2, {1, 1, 1, 1});
    shallow.model[12] = -2;
    SceneDraw deep = box(3 + 3 + 2, 2, {1, 1, 1, 1});
    deep.model[0] = 4;
    deep.model[5] = 4;
    deep.model[12] = 4;
    shallow.material = deep.material = 1;
    SceneDraw water = box(3 + 4, 4, {1, 1, 1, 1});
    water.material = 2;
    SceneDraw ball = box(2, 0.3F, {1, 1, 1, 1}, render_scene::kSphere);
    ball.model[12] = 0.5F;
    ball.material = 3;
    frame.draws = {shallow, deep, water, ball};
    render_scene::MaterialBlob shining = render_scene::noMaterial();
    shining[render_scene::kFlagsAt] = 1;
    frame.materials = {render_scene::noMaterial(), shining, render_scene::noMaterial(), render_scene::noMaterial()};
    seenThrough(frame, 2);
    // The water's color and how much of it is water.
    std::ranges::copy(std::array{0.2F, 0.7F, 0.9F, 0.0F, 1.0F}, frame.materials[2].begin() + material::kBlobFloats);
    const auto kProgram = [](std::span<const std::uint8_t> scene, std::span<const std::uint8_t> shadow, bool behind) {
        auto one = std::make_shared<material::ProgramMaterial>(*programOf(scene, shadow, material::Shading::Lit));
        one->transmits = true;
        one->reachesBehind = behind;
        return one;
    };
    frame.programs = {nullptr,
                      nullptr,
                      kProgram(kWaterGraphScene, kWaterGraphShadow, true),
                      kProgram(kGlassGraphScene, kGlassGraphShadow, false)};
    std::array<std::array<int, 3>, 2> before{};
    for (const std::uint32_t kSamples : {1U, 4U}) {
        frame.samples = kSamples;
        const auto kSeen =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kSeen.has_value());
        if (!kSeen.has_value()) {
            return;
        }
        const std::array<int, 3> kShallow = at(*kSeen, 20, 32);
        const std::array<int, 3> kDeep = at(*kSeen, 56, 32);
        const std::array<int, 3> kThrough = at(*kSeen, 40, 32);
        std::printf("%u samples: shallow %d %d %d, deep %d %d %d, deep through the ball %d %d %d\n",
                    kSamples,
                    kShallow[0],
                    kShallow[1],
                    kShallow[2],
                    kDeep[0],
                    kDeep[1],
                    kDeep[2],
                    kThrough[0],
                    kThrough[1],
                    kThrough[2]);
        // Blue goes through both, red through the shallow alone.
        RAWFRAME_EXPECT(kShallow[0] > kDeep[0] + 60 && kDeep[2] > kDeep[0] + 60);
        RAWFRAME_EXPECT(kThrough[2] > kThrough[0] + 60);
        // The same at many samples a pixel.
        for (std::size_t channel = 0; channel < 3 && kSamples > 1; ++channel) {
            RAWFRAME_EXPECT(std::abs(kShallow[channel] - before[0][channel]) < 4 &&
                            std::abs(kDeep[channel] - before[1][channel]) < 4);
        }
        before = {kShallow, kDeep};
    }
    // Seen through a mirror, whose first plane is tilted before the water, it is
    // as deep.
    frame.samples = 1;
    const std::array<float, 16> kProjection = frame.projection;
    const float kMost = std::sqrt(0.5F) * ((1 / kProjection[0]) + 1);
    frame.projection[2] = -std::sqrt(0.5F) / kMost;
    frame.projection[10] = -1 + (std::sqrt(0.5F) / kMost);
    frame.projection[14] = 1 / kMost;
    const auto kMirrored =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kMirrored.has_value());
    if (!kMirrored.has_value()) {
        return;
    }
    for (std::size_t channel = 0; channel < 3; ++channel) {
        RAWFRAME_EXPECT(std::abs(at(*kMirrored, 20, 32)[channel] - before[0][channel]) < 4 &&
                        std::abs(at(*kMirrored, 56, 32)[channel] - before[1][channel]) < 4);
    }
    frame.projection = kProjection;
    // One that lets no red through, over a bed as high as its surface: where it
    // is no depth at all, there is still a color.
    SceneDraw bank = box(3 + 1, 1, {1, 1, 1, 1});
    bank.material = 1;
    frame.draws = {bank, water};
    seenThrough(frame);
    frame.materials[2][material::kBlobFloats] = 0;
    const auto kRisen =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kRisen.has_value());
    int least = 255;
    for (std::uint32_t column = 24; column < 40 && kRisen.has_value(); ++column) {
        least = std::min(least, at(*kRisen, column, 32)[2]);
    }
    std::printf("no depth: %d at the least\n", least);
    RAWFRAME_EXPECT(least > 60);
    // And one that lets nothing through, foam, whose sun the depth beneath it
    // does not take.
    frame.draws = {water};
    frame.materials[2][material::kBlobFloats + 4] = 0;
    frame.lights.toSun = {0, 0, 1};
    frame.lights.sun = {20000, 20000, 20000};
    frame.lights.sky = frame.lights.ground = {0, 0, 0};
    std::array<int, 2> foam{};
    for (const bool kContact : {false, true}) {
        frame.contactShadows = {.enabled = kContact, .length = 1};
        const auto kSeen = drawnWith(**framer,
                                     **made,
                                     frame,
                                     kMeshes,
                                     kContact ? &render_scene_gpu::RendererStatistics::framesContactShadowed
                                              : &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kSeen.has_value());
        foam[kContact ? 1 : 0] = kSeen.has_value() ? at(*kSeen, 32, 32)[1] : 0;
    }
    std::printf("foam %d, with contact shadows %d\n", foam[0], foam[1]);
    RAWFRAME_EXPECT(foam[0] > 60 && std::abs(foam[0] - foam[1]) < 4);
}

RAWFRAME_TEST(TheBedUnderWaterIsNotDrawnOutTowardTheEdge) {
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
    // Clear water a meter under the eye and four meters deep, and across its dark
    // bed two strips that shine, a meter wide, from six and from eight meters ahead:
    // without the water the nearer one is 1.7 times as high in the picture. The bend
    // moves them up; were it let go sooner than the picture goes on toward its lower
    // edge, the farther one would be drawn out the higher, and as the eye sails on the
    // bed would run down the picture fast, then slow, then fast again.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sun = frame.lights.sky = frame.lights.ground = {0, 0, 0};
    const auto kLying = [](float top, float nearest, float farthest, std::uint32_t material) {
        SceneDraw lying = box((nearest + farthest) / 2, 40, {1, 1, 1, 1});
        lying.model[5] = 0.05F;
        lying.model[10] = (farthest - nearest) / 2;
        lying.model[13] = top - 0.05F;
        lying.material = material;
        return lying;
    };
    // Both go on behind the eye, as in a game. Were their edge in its very plane,
    // SwiftShader, which Android's emulator draws with, would draw the water black.
    frame.draws = {kLying(-5, -8, 80, 0), kLying(-4.99F, 6, 7, 1), kLying(-4.99F, 8, 9, 1), kLying(-1, -8, 80, 2)};
    render_scene::MaterialBlob shining = render_scene::noMaterial();
    shining[render_scene::kFlagsAt] = 1;
    frame.materials = {render_scene::noMaterial(), shining, render_scene::noMaterial()};
    seenThrough(frame);
    std::ranges::copy(std::array{1.0F, 1.0F, 1.0F, 0.0F, 1.0F}, frame.materials[2].begin() + material::kBlobFloats);
    auto water = std::make_shared<material::ProgramMaterial>(
        *programOf(kWaterGraphScene, kWaterGraphShadow, material::Shading::Lit));
    water->transmits = true;
    water->reachesBehind = true;
    frame.programs = {nullptr, nullptr, water};
    // In a finer picture than the others', to tell a row from the next.
    constexpr std::uint32_t kFine = 4 * kSide;
    RAWFRAME_EXPECT(
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn)
            .has_value());
    const auto kSeen = drawn(**framer, **made, frame, kMeshes, {}, kFine);
    RAWFRAME_EXPECT(kSeen.has_value());
    // The rows of each, from the lower edge up.
    std::array<int, 2> rows{};
    std::size_t strip = 0;
    for (std::size_t row = kFine; row-- > kFine / 2 && strip < rows.size() && kSeen.has_value();) {
        const bool kShines = std::to_integer<int>((*kSeen)[(((row * kFine) + (kFine / 2)) * 4) + 1]) > 100;
        strip += !kShines && rows[strip] > 0 ? 1 : 0;
        if (kShines) {
            ++rows[strip];
        }
    }
    std::printf("the strips under the water: %d and %d rows\n", rows[0], rows[1]);
    RAWFRAME_EXPECT(rows[1] >= 4 && rows[1] <= 14 && rows[0] * 2 >= rows[1] * 3);
    // A stone that shines and rises out of the water toward the eye. In the picture its
    // sunk end begins once. A way that goes into the water beyond it and ends on it, as
    // though the stone did not stand before the end, draws it again and again over that,
    // in a comb.
    constexpr std::array<float, 2> kSunk{1.8171F, -1.5745F};
    constexpr std::array<float, 2> kOut{1.0765F, -0.9592F};
    const std::array<float, 2> kAlong{(kSunk[0] - kOut[0]) / 2, (kSunk[1] - kOut[1]) / 2};
    const float kLong = std::hypot(kAlong[0], kAlong[1]);
    SceneDraw stone = box((kSunk[0] + kOut[0]) / 2, 40, {1, 1, 1, 1});
    stone.model[5] = 0.01F * kAlong[0] / kLong;
    stone.model[6] = 0.01F * kAlong[1] / kLong;
    stone.model[9] = -kAlong[1];
    stone.model[10] = kAlong[0];
    stone.model[13] = ((kSunk[1] + kOut[1]) / 2) - 0.01F;
    stone.material = 1;
    SceneDraw front = kLying(kOut[1] - 0.02F, kOut[0], kOut[0] + 0.02F, 0);
    front.model[5] = 3;
    front.model[13] = kOut[1] - 3.02F;
    frame.draws = {kLying(-4.9F, -8, 80, 0), stone, front, kLying(-1, -8, 80, 2)};
    const auto kStone = drawn(**framer, **made, frame, kMeshes, {}, kFine);
    RAWFRAME_EXPECT(kStone.has_value());
    int begins = 0;
    bool before = false;
    for (std::size_t row = kFine / 2; row < kFine && kStone.has_value(); ++row) {
        const bool kShines = std::to_integer<int>((*kStone)[(((row * kFine) + (kFine / 2)) * 4) + 1]) > 100;
        begins += kShines && !before ? 1 : 0;
        before = kShines;
    }
    std::printf("the stone begins %d times\n", begins);
    RAWFRAME_EXPECT(begins == 1);
}

RAWFRAME_TEST(AFrostedGlassBlursWhatLiesBehindIt) {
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
    // A red box and a blue one six meters ahead, meeting in the middle,
    // and a ball between: through clear glass (glass_graph.slang) the two
    // stand apart on either side of the middle; through frosted glass,
    // rough (frosted_graph.slang), the copy is read at a level its
    // roughness picks, and the two run into each other there.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw red = box(6, 2, {1, 0, 0, 1});
    red.model[12] = -2;
    SceneDraw blue = box(6, 2, {0, 0, 1, 1});
    blue.model[12] = 2;
    SceneDraw ball = box(3, 0.8F, {1, 1, 1, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {red, blue, ball};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    seenThrough(frame);
    const auto kThrough = [&](std::span<const std::uint8_t> scene, std::span<const std::uint8_t> shadow) {
        auto glass = std::make_shared<material::ProgramMaterial>(*programOf(scene, shadow, material::Shading::Lit));
        glass->transmits = true;
        frame.programs = {nullptr, glass};
        return drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    };
    const auto kClear = kThrough(kGlassGraphScene, kGlassGraphShadow);
    const auto kFrosted = kThrough(kFrostedGraphScene, kFrostedGraphShadow);
    RAWFRAME_EXPECT(kClear.has_value() && kFrosted.has_value());
    if (!kClear.has_value() || !kFrosted.has_value()) {
        return;
    }
    // How much redder than blue the left of the middle is than its right.
    const auto kApart = [](const std::vector<std::byte>& pixels) {
        const std::array<int, 3> kLeft = at(pixels, 28, 32);
        const std::array<int, 3> kRight = at(pixels, 36, 32);
        std::printf("left %d %d %d, right %d %d %d\n", kLeft[0], kLeft[1], kLeft[2], kRight[0], kRight[1], kRight[2]);
        return (kLeft[0] - kLeft[2]) - (kRight[0] - kRight[2]);
    };
    const int kClearApart = kApart(*kClear);
    const int kFrostedApart = kApart(*kFrosted);
    std::printf("through clear glass the sides are %d apart, through frosted %d\n", kClearApart, kFrostedApart);
    RAWFRAME_EXPECT(kClearApart > 150);
    RAWFRAME_EXPECT(kFrostedApart * 2 < kClearApart);
}

RAWFRAME_TEST(AFrostedGlassGlowsOfALightBehindItAndAClearOneDoesNot) {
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
    // A frosted glass ball alone, in the dark but for the sun straight behind
    // it: its light passes through the glass toward the eye. With no sun, the ball
    // shows only the dark behind it.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.toSun = {0, 0, -1};
    SceneDraw ball = box(3, 0.8F, {1, 1, 1, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {ball};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    seenThrough(frame);
    const auto kOf = [&frame](std::span<const std::uint8_t> scene, std::span<const std::uint8_t> shadow) {
        auto glass = std::make_shared<material::ProgramMaterial>(*programOf(scene, shadow, material::Shading::Lit));
        glass->transmits = true;
        frame.programs = {nullptr, glass};
    };
    kOf(kFrostedGraphScene, kFrostedGraphShadow);
    frame.lights.sun = {0, 0, 0};
    const auto kDark =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    frame.lights.sun = {100000, 100000, 100000};
    const auto kLit =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    RAWFRAME_EXPECT(kDark.has_value() && kLit.has_value());
    if (!kDark.has_value() || !kLit.has_value()) {
        return;
    }
    const std::array<int, 3> kThrough = at(*kLit, 32, 32);
    const std::array<int, 3> kUnlit = at(*kDark, 32, 32);
    std::printf("the ball's middle: no sun %d %d %d, sun behind %d %d %d\n",
                kUnlit[0],
                kUnlit[1],
                kUnlit[2],
                kThrough[0],
                kThrough[1],
                kThrough[2]);
    RAWFRAME_EXPECT(kUnlit[0] + kUnlit[1] + kUnlit[2] < 30);
    RAWFRAME_EXPECT(kThrough[0] > 100 && kThrough[1] > 100 && kThrough[2] > 100);
    // So does the light of a lamp as strong there, though a model shows its bulb
    // and it has no mirror image of its own. Through clear glass one sees what is
    // behind it as it is drawn, and neither light is.
    const render_scene::SceneLight kBehind{
        .position = {0, 0, -8}, .range = 100, .intensity = {2500000, 2500000, 2500000}, .shine = 0};
    const auto kMost = [&](bool lamp) {
        frame.lights.sun = lamp ? std::array<float, 3>{} : std::array<float, 3>{100000, 100000, 100000};
        frame.lights3d = lamp ? std::vector{kBehind} : std::vector<render_scene::SceneLight>{};
        frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, lamp ? 1U : 0U, 0, 0}, .indices = {0}};
        const auto kSeen =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kSeen.has_value());
        int most = 0;
        for (std::uint32_t pixel = 0; kSeen.has_value() && pixel < 25; ++pixel) {
            most = std::max(most, at(*kSeen, 30 + (pixel % 5), 30 + (pixel / 5))[0]);
        }
        return most;
    };
    const int kFrosted = kMost(true);
    kOf(kGlassGraphScene, kGlassGraphShadow);
    const int kClearSun = kMost(false);
    const int kClearLamp = kMost(true);
    std::printf(
        "a lamp behind frosted glass %d; behind clear the sun %d, the lamp %d\n", kFrosted, kClearSun, kClearLamp);
    RAWFRAME_EXPECT(kFrosted > 100 && kClearSun < 10 && kClearLamp < 10);
}

RAWFRAME_TEST(ACoatReflectsTheProbesThatHoldIt) {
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
    // A sky's picture red all round and a room's green all round, each a
    // cube of one level.
    constexpr std::uint64_t kSky = 0x51c7e0a2b9d34f68ULL;
    constexpr std::uint64_t kRoom = 0x7c2d5e18a94b03f1ULL;
    const auto kCubeOf = [](float red, float green) {
        texture::Texture cube{.format = texture::Format::Rgba16Float, .faces = 6};
        texture::Level level{.width = 4, .height = 4};
        for (std::uint32_t texel = 0; texel < 6 * 16; ++texel) {
            for (const float kChannel : {red, green, 0.0F, 1.0F}) {
                const std::uint16_t kHalf = base::halfOf(kChannel);
                level.bytes.push_back(static_cast<std::byte>(kHalf & 0xFFU));
                level.bytes.push_back(static_cast<std::byte>(kHalf >> 8U));
            }
        }
        cube.levels.push_back(std::move(level));
        return std::make_shared<const texture::Texture>(std::move(cube));
    };
    const std::shared_ptr<const texture::Texture> kRed = kCubeOf(1, 0);
    const std::shared_ptr<const texture::Texture> kGreen = kCubeOf(0, 1);
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == kSky ? kRed : id == kRoom ? kGreen : nullptr;
    };
    // A black ball under coated.material's smooth coat (coated_graph.slang)
    // in a green room, under a red sky: its coat reflects the room
    // that holds it, as its base does, and not the sky beyond it.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {20000, 20000, 20000};
    frame.lights.environment = kSky;
    SceneDraw ball = box(4, 1.5F, {0, 0, 0, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {ball};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    frame.probes = {
        render_scene::SceneProbe{.position = {0, 0, -4}, .half = {3, 3, 3}, .environment = kRoom, .intensity = 20000}};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1};
    frame.clusters.ranges = {0, 0, 0, 1};
    frame.clusters.indices = {0};
    frame.programs = {nullptr, programOf(kCoatedGraphScene, kCoatedGraphShadow, material::Shading::Lit)};
    // Its probe's pipeline, then its program's, each made as the device
    // answers.
    static_cast<void>(
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::probesDrawn, kTextures));
    const auto kCoated = drawnWith(
        **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn, kTextures);
    RAWFRAME_EXPECT(kCoated.has_value());
    if (!kCoated.has_value()) {
        return;
    }
    const std::array<int, 3> kMiddle = at(*kCoated, kSide / 2, kSide / 2);
    std::printf("a coat in a green room under a red sky: %d %d %d\n", kMiddle[0], kMiddle[1], kMiddle[2]);
    RAWFRAME_EXPECT(kMiddle[1] > kMiddle[0] + 30 && kMiddle[0] < 20);
}

RAWFRAME_TEST(ASeeThroughCasterCastsAsMuchShadowAsItCovers) {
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
    // The sun's shadows' scene again: a white floor and a box above it. The
    // box opaque casts all its shadow; drawn translucent at half its
    // opacity, about half; of glass.material, which transmits all
    // but its reflection, almost none. Each blends, as the scene marks it.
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
    const auto kShade = [](const std::vector<std::byte>& pixels) {
        int sum = 0;
        for (std::uint32_t y = 38; y < 41; ++y) {
            for (std::uint32_t x = 28; x < 32; ++x) {
                sum += at(pixels, x, y)[0];
            }
        }
        return sum;
    };
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    frame.programs = {nullptr, nullptr};
    const auto kOpaque = drawn(**framer, **made, frame, kMeshes);
    render_scene::MaterialBlob half = render_scene::noMaterial();
    half[12] = 0.5F;
    half = render_scene::blending(half);
    frame.materials = {render_scene::noMaterial(), half};
    frame.translucent = 1;
    const auto kHalf = drawn(**framer, **made, frame, kMeshes);
    frame.materials = {render_scene::noMaterial(), render_scene::blending(render_scene::noMaterial())};
    auto glass = std::make_shared<material::ProgramMaterial>(
        *programOf(kGlassGraphScene, kGlassGraphShadow, material::Shading::Lit));
    glass->transmits = true;
    frame.programs = {nullptr, glass};
    const auto kGlass =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    frame.shadows.count = 0;
    const auto kUnshaded = drawn(**framer, **made, frame, kMeshes);
    RAWFRAME_EXPECT(kOpaque.has_value() && kHalf.has_value() && kGlass.has_value() && kUnshaded.has_value());
    if (!kOpaque.has_value() || !kHalf.has_value() || !kGlass.has_value() || !kUnshaded.has_value()) {
        return;
    }
    const int kOpaqueShade = kShade(*kOpaque);
    const int kHalfShade = kShade(*kHalf);
    const int kGlassShade = kShade(*kGlass);
    const int kNoShade = kShade(*kUnshaded);
    std::printf("the shadow's window: opaque %d, half translucent %d, glass %d, no shadow %d\n",
                kOpaqueShade,
                kHalfShade,
                kGlassShade,
                kNoShade);
    // The half's shadow lies between; the noise and the filter make it
    // lighter than half.
    RAWFRAME_EXPECT(kOpaqueShade + 300 < kHalfShade && kHalfShade + 100 < kNoShade);
    RAWFRAME_EXPECT(kGlassShade + 50 > kNoShade && kHalfShade + 100 < kGlassShade);
}

RAWFRAME_TEST(ADoubleSidedModelsBackIsLitAsItsFront) {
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
    const std::array kLeaves = {leaf(1), leaf(-1)};
    const render_scene_gpu::MeshSource kMeshes = [&kLeaves](std::uint64_t id) {
        return kLeaves.at(id - 1);
    };
    // The sun behind the eye, nothing else: what faces it is lit.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.toSun = {0, 0, 1};
    render_scene::MaterialBlob both = render_scene::noMaterial();
    both[render_scene::kFlagsAt] = 64;
    frame.materials = {render_scene::noMaterial(), both};
    const auto kLit = [&](std::uint64_t mesh, std::uint32_t material, float across) {
        SceneDraw draw = box(2, 1, {1, 1, 1, 1}, mesh);
        draw.material = material;
        draw.model[0] = across;
        frame.draws = {draw};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2)[1] : 0;
    };
    const int kFront = kLit(1, 1, 1);
    const int kBack = kLit(2, 1, 1);
    const int kMirroredFront = kLit(1, 1, -1);
    const int kMirroredBack = kLit(2, 1, -1);
    const int kOneSided = kLit(2, 0, 1);
    std::printf("front %d, back %d, mirrored %d and %d, one-sided back %d\n",
                kFront,
                kBack,
                kMirroredFront,
                kMirroredBack,
                kOneSided);
    RAWFRAME_EXPECT(kFront > 100 && kBack == kFront && kMirroredFront == kFront && kMirroredBack == kFront);
    RAWFRAME_EXPECT(kOneSided < 10);
}

RAWFRAME_TEST(ABrushedLeafsGrainRunsTheSameWayFromBehind) {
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
    const std::array kLeaves = {leaf(1), leaf(-1)};
    const render_scene_gpu::MeshSource kMeshes = [&kLeaves](std::uint64_t id) {
        return kLeaves.at(id - 1);
    };
    // The brushed material turned an eighth, the sun behind the eye: the
    // highlight lies aslant, and from behind, where the leaf's u runs the
    // other way, as its picture in a mirror. How far aslant is the red
    // times the place across times the place up, summed: above nought
    // rising to the right.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.toSun = {0, 0, 1};
    render_scene::MaterialBlob both = render_scene::noMaterial();
    both[render_scene::kFlagsAt] = 64;
    both[material::kBlobFloats] = 0.7853982F;
    frame.materials = {render_scene::noMaterial(), both};
    frame.programs = {nullptr, programOf(kBrushedGraphScene, kBrushedGraphShadow, material::Shading::Lit)};
    const auto kAslant = [&](std::uint64_t mesh) {
        SceneDraw draw = box(2, 1.8F, {0, 0, 0, 1}, mesh);
        draw.material = 1;
        frame.draws = {draw};
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kPixels.has_value());
        std::int64_t sum = 0;
        for (std::uint32_t y = 0; kPixels.has_value() && y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                sum += std::int64_t{at(*kPixels, x, y)[0]} * ((2 * std::int64_t{x}) + 1 - kSide) *
                       (std::int64_t{kSide} - 1 - (2 * std::int64_t{y}));
            }
        }
        return sum;
    };
    const std::int64_t kFront = kAslant(1);
    const std::int64_t kBack = kAslant(2);
    std::printf(
        "the grain aslant, front %lld, back %lld\n", static_cast<long long>(kFront), static_cast<long long>(kBack));
    RAWFRAME_EXPECT(std::abs(kFront) > 1'000'000 && (kFront > 0) != (kBack > 0));
    RAWFRAME_EXPECT(std::abs(kFront + kBack) * 20 < std::abs(kFront));
}

RAWFRAME_TEST(ASurfaceOfNoSpecularWeightReflectsNothingAtAGrazingAngle) {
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
    // A black floor toward a low sun, the way a leaf stands against it: all
    // that leaves it is its reflection.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.toSun = {0, 0.2F, -0.98F};
    render_scene::MaterialBlob none = render_scene::noMaterial();
    none[4] = none[5] = none[6] = 0;
    render_scene::MaterialBlob red = render_scene::noMaterial();
    red[5] = red[6] = 0;
    frame.materials = {render_scene::noMaterial(), none, red};
    const auto kSeen = [&](std::uint32_t material) {
        // It ends a meter before the eye: SwiftShader draws a triangle with a
        // corner exactly in the eye's plane as if all of it were one corner.
        SceneDraw floor = box(21, 1, {0, 0, 0, 1});
        floor.material = material;
        floor.model[0] = floor.model[10] = 20;
        floor.model[13] = -1.5F;
        frame.draws = {floor};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2 + 3) : std::array<int, 3>{};
    };
    const int kWhole = kSeen(0)[1];
    const int kNone = kSeen(1)[1];
    // Through no curve that turns a bright red white.
    frame.tonemapper = render_scene::Tonemapper::Linear;
    const std::array<int, 3> kRed = kSeen(2);
    std::printf("a grazing reflection, whole %d, of no weight %d, of a red color %d %d %d\n",
                kWhole,
                kNone,
                kRed[0],
                kRed[1],
                kRed[2]);
    RAWFRAME_EXPECT(kWhole > 100 && kNone < 3);
    // The specular color tints it as it does the reflection head on.
    RAWFRAME_EXPECT(kRed[0] > 100 && kRed[1] < 5 && kRed[2] < 5);
}

RAWFRAME_TEST(WhatIsSeenThroughGlassGetsTheAirOnce) {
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
    // An unlit wall past half the visibility, and glass just before it: a
    // little over a tenth of the wall's light arrives, with the glass or
    // without it.
    SceneFrame frame = looking();
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.dither = false;
    frame.shadows.count = 0;
    frame.lights.sun = {0, 0, 0};
    render_scene::MaterialBlob wall = render_scene::noMaterial();
    wall[render_scene::kFlagsAt] = 1;
    frame.materials = {render_scene::noMaterial(), wall};
    auto glass = std::make_shared<material::ProgramMaterial>(
        *programOf(kGlassGraphScene, kGlassGraphShadow, material::Shading::Lit));
    glass->transmits = true;
    frame.programs = {glass, nullptr};
    frame.air = render_scene::airOf(render_scene::Fog{.visibility = 2000}, 0);
    const auto kMiddle = [&](bool glazed, float color, float light) {
        SceneDraw behind = box(1400, 300, {color, color, color, 1});
        behind.material = 1;
        frame.draws = {behind};
        frame.translucent = 0;
        if (glazed) {
            SceneDraw pane = box(1095, 100, {1, 1, 1, 1});
            pane.model[10] = 1;
            frame.draws.push_back(pane);
            seenThrough(frame);
        }
        frame.lights.sky = {light, light, light};
        frame.lights.ground = {light, light, light};
        const auto kPixels =
            glazed
                ? drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn)
                : drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array<int, 3>{};
    };
    // In black air, a white wall; in bright air, a black one.
    const std::array<int, 3> kWhite = kMiddle(false, 1, 0);
    const std::array<int, 3> kWhiteThrough = kMiddle(true, 1, 0);
    const std::array<int, 3> kBlack = kMiddle(false, 0, 12000);
    const std::array<int, 3> kBlackThrough = kMiddle(true, 0, 12000);
    std::printf("a white wall %d, through glass %d; a black one in bright air %d, through glass %d\n",
                kWhite[2],
                kWhiteThrough[2],
                kBlack[2],
                kBlackThrough[2]);
    RAWFRAME_EXPECT(kWhite[2] > 80 && std::abs(kWhite[2] - kWhiteThrough[2]) <= 6);
    RAWFRAME_EXPECT(kBlack[2] > 80 && kBlack[2] < 250 && std::abs(kBlack[2] - kBlackThrough[2]) <= 4);
}

RAWFRAME_TEST(ALeafBetweenTheEyeAndALightIsLitThroughInItsOwnColor) {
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
    const std::shared_ptr<const mesh::Mesh> kLeaf = leaf(1);
    const render_scene_gpu::MeshSource kMeshes = [&kLeaf](std::uint64_t id) {
        return id == 1 ? kLeaf : render_scene::engineMesh(id);
    };
    // leaf.material as rawframe.material writes it: green, and half of its
    // light through it, orange. The other is as green, and lets none
    // through.
    render_scene::MaterialBlob sided = render_scene::noMaterial();
    sided[4] = sided[5] = sided[6] = 0;
    sided[render_scene::kFlagsAt] = 64;
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.materials = {sided, sided};
    frame.programs = {nullptr, programOf(kLeafGraphScene, kLeafGraphShadow, material::Shading::Lit)};
    const auto kMiddle = [&](std::uint32_t material) {
        SceneDraw draw =
            box(2, 1, material == 0 ? std::array{0.35F, 0.74F, 0.35F, 1.0F} : std::array{1.0F, 1.0F, 1.0F, 1.0F}, 1);
        draw.material = material;
        frame.draws = {draw};
        const auto kPixels =
            material == 0
                ? drawn(**framer, **made, frame, kMeshes)
                : drawnWith(
                      **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kPixels.has_value());
        const std::array<int, 3> kAt = kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array{0, 0, 0};
        std::printf("material %u: %d %d %d\n", material, kAt[0], kAt[1], kAt[2]);
        return kAt;
    };
    const auto kOrange = [](const std::array<int, 3>& pixel) {
        return pixel[0] > 100 && pixel[0] > pixel[1] + 15 && pixel[1] > pixel[2] + 50;
    };
    const auto kDark = [](const std::array<int, 3>& pixel) {
        return pixel[0] < 6 && pixel[1] < 6 && pixel[2] < 6;
    };
    // The sun straight behind it.
    frame.lights.toSun = {0, 0, -1};
    const std::array<int, 3> kBehind = kMiddle(1);
    RAWFRAME_EXPECT(kOrange(kBehind) && kDark(kMiddle(0)));
    // Before it, it is green, as what lets no light through.
    frame.lights.toSun = {0, 0, 1};
    const std::array<int, 3> kFront = kMiddle(1);
    RAWFRAME_EXPECT(kFront[1] > 80 && kFront[1] > kFront[0] + 50 && kFront[1] > kFront[2] + 50);
    // A lamp two meters behind it, as bright there as the sun was, and no
    // sun: the same light comes through.
    const std::array<float, 3> kSun = frame.lights.sun;
    frame.lights.sun = {0, 0, 0};
    frame.lights3d = {{.position = {0, 0, -4}, .range = 20, .intensity = {kSun[0] * 4, kSun[1] * 4, kSun[2] * 4}}};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 1, 0, 0}, .indices = {0}};
    const std::array<int, 3> kLamp = kMiddle(1);
    for (std::size_t channel = 0; channel < 3; ++channel) {
        RAWFRAME_EXPECT(std::abs(kLamp.at(channel) - kBehind.at(channel)) <= 3);
    }
    RAWFRAME_EXPECT(kDark(kMiddle(0)));
}

RAWFRAME_TEST(ALeafOverheadIsLitThroughByTheSunAndTheSkyUnlessInShadow) {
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
    const std::shared_ptr<const mesh::Mesh> kLeaf = leaf(1);
    const render_scene_gpu::MeshSource kMeshes = [&kLeaf](std::uint64_t id) {
        return id == 1 ? kLeaf : render_scene::engineMesh(id);
    };
    // A leaf lying flat a meter and a half over the eye, its face down: the
    // sun and the sky are above it, and nothing below. In the second frame
    // a slab stands over it.
    const auto kSeen = [&](bool sun, bool sky, bool shadows, bool covered, float above = 0, float below = 0) {
        SceneFrame frame = looking();
        frame.lights.above = {above, above, above};
        frame.lights.below = {below, below, below};
        if (!shadows) {
            frame.shadows.count = 0;
        }
        frame.lights.sky = sky ? std::array{20000.0F, 20000.0F, 20000.0F} : std::array{0.0F, 0.0F, 0.0F};
        frame.lights.ground = {0, 0, 0};
        if (!sun) {
            frame.lights.sun = {0, 0, 0};
        }
        SceneDraw flat = box(4, 1, {1, 1, 1, 1}, 1);
        flat.model = {3, 0, 0, 0, 0, 0, 3, 0, 0, -3, 0, 0, 0, 1.5F, -4, 1};
        flat.previous = flat.model;
        flat.material = 1;
        SceneDraw slab = box(4, 1, {1, 1, 1, 1});
        slab.model[0] = slab.model[10] = 12;
        slab.model[13] = 5;
        render_scene::MaterialBlob sided = render_scene::noMaterial();
        sided[render_scene::kFlagsAt] = 64;
        frame.materials = {render_scene::noMaterial(), sided};
        frame.programs = {nullptr, programOf(kLeafGraphScene, kLeafGraphShadow, material::Shading::Lit)};
        frame.draws = {flat};
        frame.shadows.casters = {flat};
        if (covered) {
            frame.shadows.casters.push_back(slab);
        }
        for (std::size_t at = 0; at < frame.shadows.count; ++at) {
            frame.shadows.cascades[at].firstCaster = 0;
            frame.shadows.cascades[at].casterCount = static_cast<std::uint32_t>(frame.shadows.casters.size());
        }
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::programModelsDrawn);
        RAWFRAME_EXPECT(kPixels.has_value());
        const std::array<int, 3> kAt = kPixels.has_value() ? at(*kPixels, 32, 20) : std::array{0, 0, 0};
        std::printf(
            "sun %d sky %d shadows %d covered %d: %d %d %d\n", sun, sky, shadows, covered, kAt[0], kAt[1], kAt[2]);
        return kAt;
    };
    const std::array<int, 3> kFree = kSeen(true, false, false, false);
    RAWFRAME_EXPECT(kFree[0] > 60 && kFree[0] > kFree[1] && kFree[1] > kFree[2]);
    // It is not found in its own shadow, and is dark in another's.
    const std::array<int, 3> kShadowed = kSeen(true, false, true, false);
    RAWFRAME_EXPECT(std::abs(kShadowed[0] - kFree[0]) <= 2);
    const std::array<int, 3> kCovered = kSeen(true, false, true, true);
    RAWFRAME_EXPECT(kCovered[0] < 6 && kCovered[1] < 6 && kCovered[2] < 6);
    // The sky alone comes through too.
    const std::array<int, 3> kSky = kSeen(false, true, false, false);
    RAWFRAME_EXPECT(kSky[0] > 30 && kSky[0] > kSky[1] && kSky[1] > kSky[2]);
    // And so does a light a game gives from above: the leaf is as bright by
    // it as by a sky of the same light. What comes from below lights the
    // face seen.
    const std::array<int, 3> kAbove = kSeen(false, false, false, false, 20000);
    RAWFRAME_EXPECT(std::abs(kAbove[0] - kSky[0]) <= 2 && std::abs(kAbove[1] - kSky[1]) <= 2 &&
                    std::abs(kAbove[2] - kSky[2]) <= 2);
    const std::array<int, 3> kBelow = kSeen(false, false, false, false, 0, 20000);
    RAWFRAME_EXPECT(kBelow[1] > 30 && kBelow != kAbove);
}

RAWFRAME_TEST(WhatStandsStillToALampIsDrawnIntoItsShadowsOnce) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto plain = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && plain.has_value() && framer.has_value());
    if (!made.has_value() || !plain.has_value() || !framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A lamp that is turned, the floor still to it, then the box too, then the
    // box moves and comes back. Each time the picture is that of a renderer
    // that is told of nothing still and so keeps nothing, and only what stands
    // still and is another thing is drawn into what is kept.
    const auto kKept = [&](float aside, std::uint32_t still, material::Address address = material::Address::Repeat) {
        SceneFrame frame = lamplit(false);
        render_scene::SceneLight& light = frame.lights3d[0];
        light.turn = {0, std::sin(0.4F), 0, std::cos(0.4F)};
        frame.textures = {{.base = {.id = 0x77, .address = address}}};
        frame.draws[1].model[12] += aside;
        frame.lightShadows.casters[1].model[12] += aside;
        for (std::uint32_t face = 0; face < 6; ++face) {
            render_scene::ShadowSlot& slot = frame.lightShadows.slots[face];
            render_scene::ShadowSlot turned = render_scene::shadowSlotOf(light, face);
            turned.x = slot.x;
            turned.y = slot.y;
            turned.side = slot.side;
            turned.casterCount = 2;
            turned.stillCount = still;
            turned.still = still;
            slot = turned;
        }
        SceneFrame moving = frame;
        for (render_scene::ShadowSlot& slot : moving.lightShadows.slots) {
            slot.stillCount = 0;
            slot.still = 0;
        }
        const auto kAlone = drawn(**framer, **plain, moving, kMeshes);
        const std::uint64_t kBefore = (*made)->statistics().lightSquaresAnew;
        const auto kOver = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kAlone.has_value() && kOver.has_value() && *kAlone == *kOver);
        const int kShade = kOver.has_value() ? at(*kOver, 27, 39)[0] : -1;
        const std::uint64_t kAnew = (*made)->statistics().lightSquaresAnew - kBefore;
        std::printf("box %.1f aside, %u still: %d in its shadow, %llu squares anew\n",
                    static_cast<double>(aside),
                    still,
                    kShade,
                    static_cast<unsigned long long>(kAnew));
        return std::pair{kShade, kAnew};
    };
    // Until the pipelines that keep them are made, all are drawn in every
    // picture.
    for (int attempt = 0; attempt < 100 && kKept(0, 0).second != 0; ++attempt) {
    }
    const std::uint64_t kPlainly = (*plain)->statistics().lightSquaresAnew;
    const auto [kAtFirst, kFirstAnew] = kKept(0, 1);
    const auto [kAgain, kAgainAnew] = kKept(0, 1);
    const auto [kAside, kAsideAnew] = kKept(1.5F, 1);
    const auto [kBack, kBackAnew] = kKept(0, 1);
    const auto [kWhole, kWholeAnew] = kKept(0, 2);
    const auto [kHeld, kHeldAnew] = kKept(0, 2);
    RAWFRAME_EXPECT(kAtFirst < 20 && kAgain == kAtFirst && kAside > 60 && kBack == kAtFirst && kWhole == kAtFirst &&
                    kHeld == kAtFirst);
    RAWFRAME_EXPECT(kFirstAnew == 6 && kAgainAnew == 0 && kAsideAnew == 0 && kBackAnew == 0 && kWholeAnew == 6 &&
                    kHeldAnew == 0);
    RAWFRAME_EXPECT((*plain)->statistics().lightSquaresAnew == kPlainly);
    // A picture that ends where it was repeated cuts other holes.
    RAWFRAME_EXPECT(kKept(0, 2, material::Address::Clamp).second == 6 &&
                    kKept(0, 2, material::Address::Clamp).second == 0);
}
