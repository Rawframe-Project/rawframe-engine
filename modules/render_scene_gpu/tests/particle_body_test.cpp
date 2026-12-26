// Lit bodies of particles: a body's are put together in any order, so two that
// pass each other change nothing at once; what lies among them is seen past those
// before it; and one body lies over another by where each ends.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
        made.particles.records.push_back(
            {.place = {0, 0, -kPuff.ahead}, .size = 3, .color = {kPuff.color[0], kPuff.color[1], kPuff.color[2], 1}});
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
