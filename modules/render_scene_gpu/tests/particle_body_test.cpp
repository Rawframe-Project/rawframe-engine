// Lit bodies of particles: a body's are put together in any order, so two that
// pass each other change nothing at once; what lies among them is seen past those
// before it; and one body lies over another by where each ends.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// Puffs in light from all around, each by its color, its place `ahead` of the eye
/// and its body's channel, drawn in this order; and one unlit spark, green, or none.
struct Puff {
    std::array<float, 3> color{};
    float ahead = 5;
    std::uint32_t channel = 0;
    float thickness = 2;
    /// How much of it the air has eaten, nought for none, and how large it is.
    float wear = 0;
    float size = 3;
    float up = 0;
};

SceneFrame puffs(const std::vector<Puff>& these, float spark = 0) {
    material::Material white;
    white.surface.baseColor = {1, 1, 1};
    material::Material glow;
    glow.surface.geometryOpacity = 0;
    glow.surface.emissionColor = {0, 1, 0};
    glow.surface.emissionLuminance = 20000;
    SceneFrame made = looking();
    made.tonemapper = render_scene::Tonemapper::Linear;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = made.lights.ground = {8000, 8000, 8000};
    made.materials = {render_scene::sceneBlobOf(material::blobOf(white)),
                      render_scene::sceneBlobOf(material::blobOf(glow))};
    made.textures.resize(2);
    for (const Puff& kPuff : these) {
        made.particles.emitters.push_back({.first = static_cast<std::uint32_t>(made.particles.records.size()),
                                           .count = 1,
                                           .lifetime = 2,
                                           .lit = true,
                                           .thickness = kPuff.thickness,
                                           .channel = kPuff.channel});
        if (kPuff.wear > 0) {
            made.particles.emitters.back().wear = particles::WearDraw{
                .wear = {.from = kPuff.wear, .to = kPuff.wear, .after = 0, .scale = 1}, .across = 4};
        }
        made.particles.records.push_back({.place = {0, kPuff.up, -kPuff.ahead},
                                          .size = kPuff.size,
                                          .color = {kPuff.color[0], kPuff.color[1], kPuff.color[2], 1}});
    }
    if (spark > 0) {
        made.particles.emitters.push_back({.material = 1,
                                           .first = static_cast<std::uint32_t>(made.particles.records.size()),
                                           .count = 1,
                                           .lifetime = 2});
        made.particles.records.push_back({.place = {0, 0, -spark}, .size = 0.5F});
    }
    return made;
}

} // namespace

RAWFRAME_TEST(ALitBodyIsPutTogetherInAnyOrder) {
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
    const auto kColor = [&](const char* name, const SceneFrame& given) {
        const auto kPixels =
            litWith(**framer, **made, given, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        const auto kThere = kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
        std::printf("%s %d %d %d\n", name, kThere[0], kThere[1], kThere[2]);
        return kThere;
    };
    const std::array<float, 3> kRed = {1, 0.1F, 0.1F};
    const std::array<float, 3> kBlue = {0.1F, 0.1F, 1};
    // Two that pass each other, a centimeter before and after.
    const auto kBefore = kColor("red passes blue", puffs({{kRed, 5.01F}, {kBlue, 5}}));
    const auto kAfter = kColor("and is past it", puffs({{kBlue, 5}, {kRed, 4.99F}}));
    for (std::size_t each = 0; each < 3; ++each) {
        RAWFRAME_EXPECT(std::abs(kBefore.at(each) - kAfter.at(each)) <= 3);
    }
    RAWFRAME_EXPECT(kBefore[0] > 20 && kBefore[2] > 20);
    // Apart, the nearer hides most of the farther, whichever is drawn first.
    const auto kNear = kColor("red before blue", puffs({{kRed, 4}, {kBlue, 9}}));
    RAWFRAME_EXPECT(kNear[0] > kNear[2] + 40);
    // Two bodies: the one that ends nearer lies over the other, of whose own color
    // next to nothing is left (each has a tenth of the other two in its own).
    const auto kOver = kColor("a red body before a blue", puffs({{kRed, 4, 0, 6}, {kBlue, 9, 1, 6}}));
    const auto kUnder = kColor("a red body behind a blue", puffs({{kRed, 9, 0, 6}, {kBlue, 4, 1, 6}}));
    RAWFRAME_EXPECT(kOver[2] <= kOver[1] + 6 && kUnder[0] <= kUnder[1] + 6);
    // A spark before a body, in it and behind it.
    const std::vector<Puff> kBody = {{kRed, 6}, {kRed, 5}, {kRed, 4}};
    const int kDark = kColor("a body", puffs(kBody))[1];
    const int kBright = kColor("a spark before it", puffs(kBody, 2))[1] - kDark;
    const int kAmong = kColor("in it", puffs(kBody, 4.5F))[1] - kDark;
    const int kBehind = kColor("behind it", puffs(kBody, 9))[1] - kDark;
    RAWFRAME_EXPECT(kBright > kAmong + 10 && kAmong > kBehind + 5 && kBehind >= 0);
}

RAWFRAME_TEST(ARimHidesAsMuchOfTheSmokeBehindItAsOfTheSky) {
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
    // A black puff that the air has half eaten, before the sky and before a gray
    // one that fills the view; and each of those two without it.
    const Puff kWorn{.ahead = 2.2F, .thickness = 7, .wear = 0.5F};
    const Puff kWhite{.color = {0.6F, 0.6F, 0.6F}, .ahead = 16, .thickness = 9, .size = 20};
    const auto kSeen = [&](const std::vector<Puff>& these) {
        const auto kPixels =
            litWith(**framer, **made, puffs(these), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        std::vector<double> light;
        for (std::uint32_t each = 0; each < 64 * 64 && kPixels.has_value(); ++each) {
            const double kShown = at(*kPixels, each % 64, each / 64)[1] / 255.0;
            light.push_back(std::pow((kShown + 0.055) / 1.055, 2.4));
        }
        return light;
    };
    const std::vector<double> kSky = kSeen({});
    const std::vector<double> kBefore = kSeen({kWorn});
    const std::vector<double> kSmoke = kSeen({kWhite});
    const std::vector<double> kAmong = kSeen({kWhite, kWorn});
    int rim = 0;
    double off = 0;
    double most = 0;
    for (std::size_t at = 0; at < kSky.size() && at < kAmong.size(); ++at) {
        const double kLeft = kBefore[at] / kSky[at];
        if (kLeft > 0.1 && kLeft < 0.9) {
            const double kOff = std::abs(kAmong[at] / kSmoke[at] - kLeft);
            ++rim;
            off += kOff;
            most = std::max(most, kOff);
        }
    }
    std::printf("%d pixels of rim, off by %.3f, at most %.3f\n", rim, off / std::max(rim, 1), most);
    RAWFRAME_EXPECT(rim > 100 && off / rim < 0.13);
}

RAWFRAME_TEST(NoCellShowsInTheSmokeThatItIsPutTogetherBy) {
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
    // A red puff before a blue one, so thick that within a cell of its rim it hides
    // nothing and all, in a picture of which a cell has some five rows; and the same
    // two rows higher: the one picture is the other, moved.
    constexpr std::uint32_t kRows = 1024;
    constexpr std::uint32_t kMoved = 2;
    constexpr float kRow = 2.0F / static_cast<float>(kRows);
    const auto kSeen = [&](std::uint32_t rows) {
        const float kUp = kRow * static_cast<float>(rows);
        return drawn(**framer,
                     **made,
                     puffs({{.color = {0.1F, 0.1F, 1}, .ahead = 9, .thickness = 40, .size = 12, .up = 9 * kUp},
                            {.color = {1, 0.1F, 0.1F}, .ahead = 5, .thickness = 400, .size = 4, .up = 5 * kUp}}),
                     kMeshes,
                     {},
                     kRows);
    };
    static_cast<void>(
        litWith(**framer, **made, puffs({{}}), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn));
    const auto kStill = kSeen(0);
    const auto kHigher = kSeen(kMoved);
    RAWFRAME_EXPECT(kStill.has_value() && kHigher.has_value());
    if (!kStill.has_value() || !kHigher.has_value()) {
        return;
    }
    int most = 0;
    for (std::size_t row = 256; row < 768; ++row) {
        for (std::size_t each = (row * kRows + 256) * 4; each < (row * kRows + 768) * 4; each += 4) {
            const int kRed = std::to_integer<int>((*kStill)[each]);
            const int kMovedRed = std::to_integer<int>((*kHigher)[each - (std::size_t{kMoved} * kRows * 4)]);
            most = std::max(most, std::abs(kRed - kMovedRed));
        }
    }
    std::printf("moved by two rows, a pixel changes by at most %d\n", most);
    RAWFRAME_EXPECT(most <= 10);
}

RAWFRAME_TEST(AGlassLiesOverTheSmokeBehindItAndUnderTheNearer) {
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
    // A pane three meters ahead, drawn as one sees through: gray and thick enough to
    // hide all behind it, and seen from its back, as a window is from inside. Red
    // smoke past it, before it, and both, as one body.
    const auto kPane = leaf(-1);
    const render_scene_gpu::MeshSource kMeshes = [&kPane](std::uint64_t) {
        return kPane;
    };
    const std::array<float, 3> kRed = {1, 0.1F, 0.1F};
    const Puff kPast{.color = kRed, .ahead = 8, .thickness = 6, .size = 10};
    const Puff kNearer{.color = kRed, .ahead = 1.4F, .thickness = 6, .size = 0.8F};
    const auto kSeen = [&](const char* name, SceneFrame given, bool pane) {
        if (pane) {
            given.materials.push_back(render_scene::noMaterial());
            // Double-sided.
            given.materials.back()[render_scene::kFlagsAt] = 64;
            given.textures.resize(3);
            render_scene::SceneDraw drawn = box(3, 0.4F, {0.5F, 0.5F, 0.5F, 1}, 1);
            drawn.material = 2;
            given.draws = {drawn};
            seenThrough(given);
        }
        const auto kPixels = drawnWhole(**framer, **made, given, kMeshes);
        const auto kMiddle = kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{-1, -1, -1};
        const auto kBeside = kPixels.has_value() ? at(*kPixels, 32, 18) : std::array<int, 3>{-1, -1, -1};
        std::printf("%s: %d %d %d, beside it %d %d %d\n",
                    name,
                    kMiddle[0],
                    kMiddle[1],
                    kMiddle[2],
                    kBeside[0],
                    kBeside[1],
                    kBeside[2]);
        // How many pixels in the pane are green, as the streak is.
        int green = 0;
        for (std::size_t pixel = 0; pixel < 81 && kPixels.has_value(); ++pixel) {
            const std::array<int, 3> kAt = at(*kPixels, 28 + (pixel % 9), 28 + (pixel / 9));
            green += kAt[1] > kAt[0] + 40 ? 1 : 0;
        }
        std::printf("%d of 81 pixels green\n", green);
        return std::tuple{kMiddle, kBeside, green};
    };
    // The first is drawn while the smoke's pipelines are still made.
    const auto [kGlass, kGlassBeside, kNone] = kSeen("a glass before it", puffs({kPast}), true);
    const auto [kSmoke, kSmokeBeside, kNoneAlone] = kSeen("smoke alone", puffs({kPast}), false);
    const auto [kOver, kOverBeside, kNoneOver] = kSeen("smoke before the glass", puffs({kNearer}), true);
    const auto [kBoth, kBothBeside, kNoneBoth] = kSeen("smoke on both sides", puffs({kPast, kNearer}), true);
    RAWFRAME_EXPECT(kSmoke[0] > kSmoke[1] + 60 && std::abs(kGlass[0] - kGlass[1]) < 8);
    RAWFRAME_EXPECT(kOver[0] > kOver[1] + 60 && kBoth[0] > kBoth[1] + 60);
    // Beside the glass the smoke is what it was.
    for (std::size_t each = 0; each < 3; ++each) {
        RAWFRAME_EXPECT(std::abs(kGlassBeside.at(each) - kSmokeBeside.at(each)) <= 2);
    }
    // A spark that flew through the glass, slowed by the air: its streak reaches four
    // times as far back as its speed tells, and its end is before the glass.
    SceneFrame flown = puffs({}, 4.4F);
    flown.particles.emitters.back().streak = 0.6F;
    flown.particles.emitters.back().drag = 4;
    flown.particles.records.back().size = 1;
    flown.particles.records.back().through = 0.5F;
    flown.particles.records.back().velocity = {0, -0.2F, -1};
    const auto [kStreak, kStreakBeside, kGreen] = kSeen("a streak through the glass", flown, true);
    RAWFRAME_EXPECT(kNone == 0 && kGreen > 0);
}
