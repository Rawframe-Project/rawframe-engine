// What grows on a ground, drawn: clumps where the cover puts them, with the
// models, in depth and in light; and none without the ground's textures.
// And a stand's plants, each with the mesh its distance asks for.

#include "../src/clumps.h"
#include "fixture.h"
#include "rawframe/cover/cover.h"
#include "rawframe/stand/stand.h"
#include "rawframe/terrain/pictures.h"

#include <algorithm>
#include <cmath>

using namespace rawframe;
using namespace rawframe::scene_fixture;

namespace {

constexpr std::uint64_t kHeight = 0x51;
constexpr std::uint64_t kWeights = 0x52;

/// A level ground of turf, 64 m a side, its first sample at `at`.
struct Lawn {
    std::shared_ptr<const terrain::Ground> ground;
    std::shared_ptr<const texture::Texture> height;
    std::shared_ptr<const texture::Texture> weights;

    Lawn() {
        terrain::Ground made{
            .terrain = {.columns = 33, .rows = 33, .cell = 2, .beside = {}, .layers = {{"turf", 1}}, .heights = {}},
            .seams = {}};
        made.terrain.heights.assign(33 * 33, 0);
        made.terrain.weights.assign(33 * 33, 255);
        terrain::Pictures pictures = terrain::picturesOf(made);
        ground = std::make_shared<const terrain::Ground>(std::move(made));
        height = std::make_shared<const texture::Texture>(std::move(pictures.height));
        weights = std::make_shared<const texture::Texture>(std::move(pictures.weights[0]));
    }

    [[nodiscard]] render_scene::SceneGround shown() const {
        return {.entity = {},
                .position = {-32, -1.5, -48},
                .columns = 33,
                .rows = 33,
                .cell = 2,
                .height = kHeight,
                .weights = {kWeights, 0, 0, 0},
                .ground = ground};
    }

    [[nodiscard]] render_scene_gpu::TextureSource textures() const {
        return [this](std::uint64_t id) {
            return id == kHeight ? height : id == kWeights ? weights : nullptr;
        };
    }
};

/// Boxes a meter high at every place within thirty meters.
render_scene::SceneCover hedges() {
    auto made = cover::parseCover("cover 1\nring 0.5 20 30\nkind hedge\non turf 1 0.6 0.8\n"
                                  "draw 0 3ff8cd61f01cf46b 00000000000000a1\n");
    RAWFRAME_EXPECT(made.has_value());
    return {.cover = std::make_shared<const cover::Cover>(*std::move(made)), .clears = {}, .materials = {}};
}

} // namespace

RAWFRAME_TEST(WhatGrowsIsDrawnWithTheModels) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    auto renderer = render_scene_gpu::SceneRenderer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value() && renderer.has_value());
    const Lawn kLawn;
    const auto kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::SceneFrame frame = looking();
    // A box before the clumps, which are green.
    frame.draws.push_back(box(3, 0.4F, {1, 0, 0, 1}));
    render_scene::MaterialBlob green = render_scene::noMaterial();
    green[0] = 0;
    green[1] = 1;
    green[2] = 0;
    frame.materials = {render_scene::noMaterial(), green};
    frame.textures.resize(2);
    const auto kBare = drawnWith(
        **framer, **renderer, frame, kMeshes, &render_scene_gpu::RendererStatistics::frames, kLawn.textures());
    frame.grounds.push_back(kLawn.shown());
    frame.covers.push_back(hedges());
    frame.covers.back().materials = {{0xA1, 1}};
    std::optional<std::vector<std::byte>> grown;
    for (int attempt = 0; attempt < 1000 && (*renderer)->statistics().clumpDraws == 0; ++attempt) {
        grown = drawn(**framer, **renderer, frame, kMeshes, kLawn.textures());
        // A still window must go on until they are there.
        RAWFRAME_EXPECT((*renderer)->statistics().clumpDraws > 0 || !(*renderer)->settled());
    }
    const auto& kGrown = grown;
    RAWFRAME_EXPECT(kBare.has_value() && kGrown.has_value());
    if (!kBare.has_value() || !kGrown.has_value()) {
        return;
    }
    RAWFRAME_EXPECT((*renderer)->statistics().clumpDraws >= 1 && (*renderer)->statistics().clumpsLeftOut == 0);
    // Below the eye's height the field is green; the sky over it, and the
    // box before it, are what they were.
    const auto kField = at(*kGrown, 8, 44);
    const auto kNothing = at(*kBare, 8, 44);
    RAWFRAME_EXPECT(kField[1] > kField[0] + 20 && kField[1] > kField[2] + 20 && kField != kNothing);
    RAWFRAME_EXPECT(at(*kGrown, 8, 10) == at(*kBare, 8, 10));
    const auto kBox = at(*kGrown, 32, 32);
    RAWFRAME_EXPECT(kBox[0] > kBox[1] + 20);
    // Without the ground's textures nothing grows, and the rest is drawn.
    const std::uint64_t kBefore = (*renderer)->statistics().clumpDraws;
    frame.grounds.back().height = 0x99;
    const auto kWithout = drawn(**framer, **renderer, frame, kMeshes, kLawn.textures());
    RAWFRAME_EXPECT(kWithout.has_value() && (*renderer)->statistics().clumpDraws == kBefore &&
                    at(*kWithout, 8, 44) == kNothing);
}

RAWFRAME_TEST(PlantsAreDrawnAsTheModelsTheyStandFor) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    auto renderer = render_scene_gpu::SceneRenderer::create(*kDevice);
    // One before the change, green, and one past it, blue: at ten meters for a
    // view 60 degrees high, so nearer than six in this wider one.
    const auto kRead = stand::parseStand("stand 1\nkind stone 1 1\n"
                                         "level 10 0 3ff8cd61f01cf46b 00000000000000a1\n"
                                         "level 50 0 3ff8cd61f01cf46b 00000000000000a2\n"
                                         "plant stone 0 0 -3 0 0.4 0.4\nplant stone 3 0 -8 0 1 1\n");
    const auto kChanging = stand::parseStand("stand 1\nkind stone 1 1\n"
                                             "level 10.4 10.4 3ff8cd61f01cf46b 00000000000000a1\n"
                                             "level 50 0 3ff8cd61f01cf46b 00000000000000a2\n"
                                             "plant stone 0 0 -3 0 0.4 0.4\n");
    RAWFRAME_EXPECT(framer.has_value() && renderer.has_value() && kRead.has_value() && kChanging.has_value());
    if (!framer.has_value() || !renderer.has_value() || !kRead.has_value() || !kChanging.has_value()) {
        return;
    }
    const auto kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::MaterialBlob green = render_scene::noMaterial();
    green[0] = green[2] = 0;
    render_scene::MaterialBlob blue = render_scene::noMaterial();
    blue[0] = blue[1] = 0;
    render_scene::SceneFrame models = looking();
    models.materials = {render_scene::noMaterial(), green, blue};
    models.textures.resize(3);
    render_scene::SceneFrame plants = models;
    models.draws = {box(3, 0.4F, {1, 1, 1, 1}), box(8, 1, {1, 1, 1, 1})};
    models.draws[0].material = 1;
    models.draws[1].material = 2;
    models.draws[1].model[12] = 3;
    plants.stands.push_back({.stand = std::make_shared<const stand::Packed>(stand::packed(*kRead)),
                             .position = {},
                             .materials = {{0xA1, 1}, {0xA2, 2}}});
    const auto kModels = drawn(**framer, **renderer, models, kMeshes);
    const auto kPlants =
        drawnWith(**framer, **renderer, plants, kMeshes, &render_scene_gpu::RendererStatistics::plantDraws);
    RAWFRAME_EXPECT(kModels.has_value() && kPlants.has_value());
    if (!kModels.has_value() || !kPlants.has_value()) {
        return;
    }
    // Those that change have a draw of each level, without a plant in it.
    RAWFRAME_EXPECT((*renderer)->statistics().plantDraws >= 2);
    std::size_t apart = 0;
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const auto kModel = at(*kModels, x, y);
            const auto kPlant = at(*kPlants, x, y);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                apart += std::abs(kModel.at(channel) - kPlant.at(channel)) > 2 ? 1U : 0U;
            }
        }
    }
    RAWFRAME_EXPECT(apart == 0);
    // With the near one in the middle of its margin, each of its pixels is
    // one level's or the other's, about as many of each, and none is empty.
    plants.stands[0].stand = std::make_shared<const stand::Packed>(stand::packed(*kChanging));
    auto another = render_scene_gpu::SceneRenderer::create(*kDevice);
    RAWFRAME_EXPECT(another.has_value());
    if (!another.has_value()) {
        return;
    }
    const auto kBoth =
        drawnWith(**framer, **another, plants, kMeshes, &render_scene_gpu::RendererStatistics::plantDraws);
    RAWFRAME_EXPECT(kBoth.has_value());
    int greens = 0;
    int blues = 0;
    int others = 0;
    for (std::uint32_t y = 0; kBoth.has_value() && y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const auto kModel = at(*kModels, x, y);
            if (kModel[1] <= kModel[2] + 20) {
                continue;
            }
            const auto kPlant = at(*kBoth, x, y);
            greens += kPlant[1] > kPlant[2] + 20 ? 1 : 0;
            blues += kPlant[2] > kPlant[1] + 20 ? 1 : 0;
            others += std::abs(kPlant[1] - kPlant[2]) <= 20 ? 1 : 0;
        }
    }
    std::printf("changing: %d green, %d blue, %d neither\n", greens, blues, others);
    RAWFRAME_EXPECT(others == 0 && greens > 20 && blues > 20 && std::abs(greens - blues) < (greens + blues) / 3);
    // Antialiased over time every pixel shows both, and none stands out.
    plants.temporal.enabled = true;
    std::optional<std::vector<std::byte>> blended;
    for (std::uint64_t index = 0; index < 32; ++index) {
        plants.temporal.jitter = render_scene::temporalJitter(index);
        plants.temporal.history = index > 0;
        blended = drawn(**framer, **another, plants, kMeshes);
    }
    RAWFRAME_EXPECT(blended.has_value());
    int least = 255;
    int most = 0;
    for (std::uint32_t y = 28; blended.has_value() && y < 36; ++y) {
        for (std::uint32_t x = 28; x < 36; ++x) {
            least = std::min(least, static_cast<int>(at(*blended, x, y)[1]));
            most = std::max(most, static_cast<int>(at(*blended, x, y)[1]));
        }
    }
    std::printf("blended: green from %d to %d\n", least, most);
    RAWFRAME_EXPECT(least * 10 > most * 9);
}
