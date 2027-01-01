// What grows on a ground, drawn: clumps where the cover puts them, with the
// models, in depth and in light; and none without the ground's textures.
// And a stand's plants, each with the mesh its distance asks for.

#include "../src/clumps.h"
#include "fixture.h"
#include "generated/facing_graph_scene_container.h"
#include "generated/facing_graph_shadow_container.h"
#include "generated/windy_graph_scene_container.h"
#include "generated/windy_graph_shadow_container.h"
#include "programs.h"
#include "rawframe/cover/cover.h"
#include "rawframe/material/material.h"
#include "rawframe/stand/stand.h"
#include "rawframe/terrain/pictures.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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
    // One before the change, green, and one past it, blue: at forty meters for a
    // view 60 degrees high and of 1,080 lines, so at a fourth of that in this one of
    // so few, and nearer than six as it is wider too.
    const auto kRead = stand::parseStand("stand 1\nkind stone 1 1\n"
                                         "level 40 0 3ff8cd61f01cf46b 00000000000000a1\n"
                                         "level 50 0 3ff8cd61f01cf46b 00000000000000a2\n"
                                         "plant stone 0 0 -3 0 0.4 0.4\nplant stone 3 0 -8 0 1 1\n");
    const auto kChanging = stand::parseStand("stand 1\nkind stone 1 1\n"
                                             "level 41.6 41.6 3ff8cd61f01cf46b 00000000000000a1\n"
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
    models.halfLine = 1 / static_cast<float>(kSide);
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
    const auto kApart = [](const std::vector<std::byte>& one, const std::vector<std::byte>& other) {
        std::size_t apart = 0;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    apart += std::abs(at(one, x, y).at(channel) - at(other, x, y).at(channel)) > 2 ? 1U : 0U;
                }
            }
        }
        return apart;
    };
    RAWFRAME_EXPECT(kApart(*kModels, *kPlants) == 0);
    // Lifted by the wind at its foot, in gusts and in the air a fan moves,
    // a plant that was given it stands as a model whose vertices work it out.
    material::ProgramMaterial windy = *programOf(kWindyGraphScene, kWindyGraphShadow, material::Shading::Unlit);
    windy.moves = true;
    const auto kWindy = std::make_shared<const material::ProgramMaterial>(std::move(windy));
    const auto kSwept = [&](render_scene::SceneFrame frame,
                            std::uint64_t render_scene_gpu::RendererStatistics::* drew) {
        frame.programs = {nullptr, kWindy, kWindy};
        frame.materials[1][15] = frame.materials[2][15] = 1;
        const render_scene::SceneWind kWind{.velocity = {5, -4}, .gust = 0.8F, .gustSize = 6, .drift = {40, 70}};
        frame.wind = {kWind, kWind};
        // Away from the World's origin, where a place and what it is from the
        // eye are not one.
        frame.eye = {37, 0, -19};
        for (render_scene::SceneStand& stand : frame.stands) {
            stand.position = {37, 0, -19};
        }
        const std::array<render_scene::AirPiece, 1> kFan = {render_scene::AirPiece{
            .from = {36, 0, -22}, .to = {38, 0, -22}, .radius = 0.5F, .reach = {4, 6}, .life = 2, .flow = {4, 0, 1}}};
        std::size_t leftOut = 0;
        frame.moved[0] = frame.moved[1] = render_scene::packedAir(kFan, frame.eye, leftOut);
        return drawnWith(**framer, **renderer, frame, kMeshes, drew);
    };
    const auto kModelsSwept = kSwept(models, &render_scene_gpu::RendererStatistics::programModelsDrawn);
    const auto kPlantsSwept = kSwept(plants, &render_scene_gpu::RendererStatistics::plantDraws);
    RAWFRAME_EXPECT(kModelsSwept.has_value() && kPlantsSwept.has_value() && kApart(*kModelsSwept, *kPlantsSwept) == 0 &&
                    kApart(*kModelsSwept, *kModels) > 0);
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

#if RAWFRAME_THREADS

RAWFRAME_TEST(WhatAGameNamesIsDrawnWithNothingMoreAskedFor) {
    // Every way a double-sided material is drawn, named in a frame that does not
    // show it yet and then shown while no pipeline can be made: one that asks
    // for any then was not told of what it draws. The models are leaves seen
    // from behind: one that lacks a pipeline and does not say so shows the sky.
    // By the engine's own pipelines and by a program's; whole, cut, as glass and
    // as water; as a model, posed, in a mirror, and as a stand's plants, whose
    // materials share what changes from one to the other; with the prepass's
    // depth alone, with its surfaces, and at four samples a pixel. Those with a
    // program are named first and alone, since what the engine's own want would
    // hide what is not told of them. Without threads there is nothing to hold.
    constexpr execution::OwnerId kOwner{1};
    std::atomic<bool> held = false; // outlives the workers that read it
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 2}};
    RAWFRAME_EXPECT(workers.admitOwner(kOwner, {.maximumPendingTasks = 256}).has_value());
    const auto kDevice = opened({.adapters = render::Adapters::Any, .builders = &workers, .builder = kOwner});
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    auto renderer = render_scene_gpu::SceneRenderer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value() && renderer.has_value());
    if (!framer.has_value() || !renderer.has_value()) {
        return;
    }
    constexpr std::uint64_t kPosed = 0x5c1;
    constexpr std::uint64_t kLeaf = 0x5c0;
    const auto kTurnedLeaf = leaf(-1);
    mesh::Mesh posed = *kTurnedLeaf;
    posed.joints = {{.bone = {1, 1}, .inverseBind = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    posed.influences.assign(posed.positions.size(), {.joints = {}, .weights = {65535, 0, 0, 0}});
    const auto kPosedLeaf = std::make_shared<const mesh::Mesh>(std::move(posed));
    // The mesh of the plants to come, another in each round, until they are shown.
    std::uint64_t toCome = 0x5c2;
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t id) {
        return id == kPosed   ? kPosedLeaf
               : id == kLeaf  ? kTurnedLeaf
               : id == toCome ? nullptr
                              : render_scene::engineMesh(id > kPosed && id < toCome ? render_scene::kBox : id);
    };

    struct Way {
        std::string_view name;
        bool own = false;
        bool cut = false;
        bool blends = false;
        bool behind = false;
    };
    constexpr std::array<Way, 7> kWays = {{{.name = "whole"},
                                           {.name = "cut", .cut = true},
                                           {.name = "glass", .blends = true},
                                           {.name = "whole by its program", .own = true},
                                           {.name = "cut by its program", .own = true, .cut = true},
                                           {.name = "glass by its program", .own = true, .blends = true},
                                           {.name = "water", .own = true, .blends = true, .behind = true}}};
    const auto kName = [](render_scene::SceneFrame& frame, std::span<const Way> ways, bool doubled) {
        for (const Way& way : ways) {
            render_scene::MaterialBlob blob = render_scene::noMaterial();
            // Under how much the back of the program's own surface covers.
            blob[render_scene::kCutoffAt] = way.cut ? 0.25F : 0.0F;
            blob[render_scene::kFlagsAt] = static_cast<float>((doubled ? render_scene::kDoubleSidedFlag : 0) |
                                                              (way.blends ? render_scene::kBlendsFlag : 0));
            frame.materials.push_back(blob);
            std::shared_ptr<material::ProgramMaterial> program;
            if (way.own) {
                program = std::make_shared<material::ProgramMaterial>(
                    *programOf(kFacingGraphScene, kFacingGraphShadow, material::Shading::Unlit));
                program->transmits = way.behind;
                program->reachesBehind = way.behind;
            }
            frame.programs.push_back(std::move(program));
        }
        frame.textures.resize(frame.materials.size());
    };
    const auto kDraw = [](std::uint32_t material, bool skinned) {
        render_scene::SceneDraw made = box(4, 0.5F, {1, 1, 1, 1}, skinned ? kPosed : kLeaf);
        made.material = material;
        if (skinned) {
            made.palette = made.previousPalette = 0;
            made.joints = 1;
        }
        return made;
    };
    // A plant in the middle of its change from `near` to `far`, its mesh `mesh`.
    const auto kStand = [](std::uint32_t near, std::uint32_t far, std::uint64_t mesh) {
        std::array<char, 256> text{};
        std::snprintf(text.data(),
                      text.size(),
                      "stand 1\nkind stone 1 1\nlevel 10.4 10.4 %016llx 00000000000000a1\n"
                      "level 50 0 %016llx 00000000000000a2\nplant stone 0 0 -3 0 0.4 0.4\n",
                      static_cast<unsigned long long>(mesh),
                      static_cast<unsigned long long>(mesh));
        const auto kRead = stand::parseStand(text.data());
        RAWFRAME_EXPECT(kRead.has_value());
        return render_scene::SceneStand{.stand = std::make_shared<const stand::Packed>(stand::packed(*kRead)),
                                        .position = {},
                                        .materials = {{0xA1, near}, {0xA2, far}}};
    };
    // The first of each list of ways among the frame's materials.
    constexpr std::uint32_t kFronts = 1;
    constexpr std::uint32_t kDoubles = kFronts + kWays.size();
    constexpr std::size_t kEngines = 3;
    const std::array<std::span<const Way>, 2> kRounds = {std::span{kWays}.subspan(kEngines),
                                                         std::span{kWays}.first(kEngines)};
    for (const int kView : {0, 1, 2}) {
        render_scene::SceneFrame frame = looking();
        frame.shadows.count = 0;
        frame.samples = kView == 2 ? 4 : 1;
        frame.occlusion = {.enabled = kView == 1, .radius = 1, .intensity = 1};
        frame.reflections = {.enabled = kView == 1, .distance = 20};
        frame.palette = {render_scene::Matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        frame.materials = {render_scene::noMaterial()};
        frame.programs = {nullptr};
        render_scene::SceneFrame shown;
        const auto kShow = [&](render_scene::SceneFrame now) {
            if (kView == 1) {
                shown = now;
                now.mirror =
                    render_scene::SceneMirror{.normal = {0, 1, 0}, .offset = 2, .resolution = 1, .frame = &shown};
            }
            const auto kPixels = drawn(**framer, **renderer, now, kMeshes);
            return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array<int, 3>{};
        };
        // Nothing is drawn yet, so this is the sky.
        const std::array<int, 3> kSky = kShow(frame);
        const auto kSettle = [&](const render_scene::SceneFrame& now) {
            kShow(now);
            for (int wait = 0; wait < 6'000 && !(*renderer)->settled(); ++wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds{10});
                kShow(now);
            }
            RAWFRAME_EXPECT((*renderer)->settled());
        };
        // Every effect and every pass first, by ways that show fronts alone.
        kName(frame, kWays, false);
        for (const std::uint32_t kAt : {0U, 1U, 3U, 4U, 6U, 2U, 5U}) {
            frame.draws.push_back(kDraw(kFronts + kAt, kAt == 0));
        }
        frame.translucent = 3;
        frame.stands = {kStand(kFronts, kFronts + 1, render_scene::kBox)};
        kSettle(frame);
        const render_scene::SceneFrame kFrontsAlone = frame;
        for (const std::span<const Way> kRound : kRounds) {
            // Then the others named, with stands whose mesh has not come.
            frame = kFrontsAlone;
            kName(frame, kRound, true);
            const auto kLast = static_cast<std::uint32_t>(kRound.size() - 1);
            for (const auto& [kNear, kFar] : {std::pair{0U, 1U}, std::pair{kLast, kLast - 1}}) {
                frame.stands.push_back(kStand(kDoubles + kNear, kDoubles + kFar, toCome));
            }
            kSettle(frame);
            held = true;
            for (int worker = 0; worker < 2; ++worker) {
                RAWFRAME_EXPECT(workers
                                    .submit(kOwner,
                                            execution::Priority::Normal,
                                            [&held]() noexcept {
                                                held.wait(true);
                                            })
                                    .has_value());
            }
            // Of a round only the first is told: what comes after it waits too.
            const auto kAsksNothing = [&](const render_scene::SceneFrame& now, std::string_view what, const char* as) {
                const std::array<int, 3> kSeen = kShow(now);
                const bool kNothing = (*renderer)->settled();
                const bool kThere =
                    std::abs(kSeen[0] - kSky[0]) + std::abs(kSeen[1] - kSky[1]) + std::abs(kSeen[2] - kSky[2]) > 12;
                if (!kThere) {
                    std::printf(
                        "view %d: %.*s, %s, is not there\n", kView, static_cast<int>(what.size()), what.data(), as);
                }
                RAWFRAME_EXPECT(kThere);
                if (!kNothing) {
                    std::printf("view %d: %.*s, %s, asks for more as it is shown\n",
                                kView,
                                static_cast<int>(what.size()),
                                what.data(),
                                as);
                }
                RAWFRAME_EXPECT(kNothing);
                return kNothing;
            };
            bool nothing = true;
            for (std::uint32_t way = 0; way < kRound.size(); ++way) {
                for (const bool kSkinned : {false, true}) {
                    render_scene::SceneFrame now = frame;
                    now.draws = {kDraw(kDoubles + way, kSkinned)};
                    now.stands.clear(); // a plant would stand before it
                    now.translucent = kRound[way].blends ? 1 : 0;
                    nothing = nothing && kAsksNothing(now, kRound[way].name, kSkinned ? "posed" : "as a model");
                }
            }
            ++toCome;
            for (const std::size_t kAt : {1U, 2U}) {
                render_scene::SceneFrame now = frame;
                now.stands = {frame.stands.at(kAt)};
                kShow(now);
                nothing = nothing && kAsksNothing(now, kRound[kAt == 1 ? 0 : kLast].name, "a stand's");
                // Both levels, each alone and both together.
                RAWFRAME_EXPECT((*renderer)->statistics().plantDraws >= 4);
            }
            held = false;
            held.notify_all();
        }
    }
}

#endif
