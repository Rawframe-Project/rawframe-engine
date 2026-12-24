// The contact shadows on lavapipe: with the shadow maps off and the
// sun low on the left, the floor just right of a block standing on it is
// darker with the contact shadows than without, and the floor far from
// the block is as lit. A body of steam between the sun and the near floor
// shades that and not the floor by the block, and its view asks for no
// contact shadows.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// A view looking down a little across a white floor at a red block
/// standing on it, lit by a low sun from the left and a dim sky.
SceneFrame yard(bool contacted) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    SceneFrame made = scene->queue({.pitch = -0.7F, .fovY = 1.5707964F, .near = 0.1F, .exposure = 12, .aspect = 1});
    made.temporal.enabled = false;
    made.shadows.count = 0;
    made.dither = false;
    const float kLength = std::sqrt(1.25F);
    made.lights.toSun = {-1 / kLength, 0.5F / kLength, 0};
    made.lights.sun = {8000, 8000, 8000};
    made.lights.sky = {1000, 1000, 1000};
    made.lights.ground = {0, 0, 0};
    render_scene::SceneDraw floor = box(5, 1, {1, 1, 1, 1});
    floor.model[0] = 20;
    floor.model[5] = 0.5F;
    floor.model[10] = 20;
    floor.model[13] = -2.5F;
    render_scene::SceneDraw block = box(5, 1, {1, 0, 0, 1});
    block.model[13] = -1;
    made.draws = {floor, block};
    if (contacted) {
        made.contactShadows = {.enabled = true, .length = 1};
    }
    return made;
}

/// The yard with a body before the sun, whose shadow falls within two meters
/// of the eye.
SceneFrame steamed() {
    SceneFrame made = yard(false);
    const auto& [kX, kY, kZ] = made.lights.toSun;
    // Its map stands three meters toward the sun from the floor at the left
    // of the picture's foot, ten meters along the sun's height and four deep.
    made.particles.shadows = {{.corner = {-2.2F + (3 * kX) - (5 * kY), -2.25F + (3 * kY) + (5 * kX), -2},
                               .edgeX = {0, 0, 4},
                               .edgeY = {10 * kY, -10 * kX, 0},
                               .away = {-2 * kX, -2 * kY, 0},
                               .first = 0,
                               .size = 4}};
    // Four deep, standing halfway along on the mean.
    made.particles.shadowCells.assign(16, {0x4400, 0x4000});
    return made;
}

/// How many pixels of `picture` are darker than `other`'s.
int darker(const std::vector<std::byte>& picture, const std::vector<std::byte>& other) {
    int count = 0;
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            count += at(picture, x, y)[1] + 3 < at(other, x, y)[1] ? 1 : 0;
        }
    }
    return count;
}

bool red(const std::array<int, 3>& pixel) {
    return pixel[0] > pixel[1] + 40;
}

} // namespace

RAWFRAME_TEST(TheFloorBesideABlockIsShadedByContactShadows) {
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
    const auto kPlain = drawn(**framer, **made, yard(false), kMeshes);
    const auto kShaded =
        drawnWith(**framer, **made, yard(true), kMeshes, &render_scene_gpu::RendererStatistics::framesContactShadowed);
    const auto kSteamed =
        drawnWith(**framer, **made, steamed(), kMeshes, &render_scene_gpu::RendererStatistics::framesContactShadowed);
    RAWFRAME_EXPECT(kPlain.has_value() && kShaded.has_value() && kSteamed.has_value());
    if (!kPlain.has_value() || !kShaded.has_value() || !kSteamed.has_value()) {
        return;
    }
    // The block's foot, the lowest red pixel down the middle, and its right
    // edge two rows above it.
    std::uint32_t foot = 0;
    for (std::uint32_t row = 0; row < kSide; ++row) {
        if (red(at(*kPlain, kSide / 2, row))) {
            foot = row;
        }
    }
    std::uint32_t right = kSide / 2;
    while (right + 1 < kSide && red(at(*kPlain, right + 1, foot - 2))) {
        ++right;
    }
    RAWFRAME_EXPECT(foot > 10 && right + 6 < kSide);
    const std::array<int, 3> kBesideLit = at(*kPlain, right + 3, foot - 2);
    const std::array<int, 3> kBesideShaded = at(*kShaded, right + 3, foot - 2);
    const std::array<int, 3> kFarLit = at(*kPlain, 3, kSide - 3);
    const std::array<int, 3> kFarShaded = at(*kShaded, 3, kSide - 3);
    std::printf("foot at row %u, right edge at %u; beside it %d, with contact shadows %d; far off %d and %d\n",
                foot,
                right,
                kBesideLit[1],
                kBesideShaded[1],
                kFarLit[1],
                kFarShaded[1]);
    const std::array<int, 3> kBesideSteamed = at(*kSteamed, right + 3, foot - 2);
    const std::array<int, 3> kFarSteamed = at(*kSteamed, 3, kSide - 3);
    std::printf("in the steam's shadow %d, beside the block %d\n", kFarSteamed[1], kBesideSteamed[1]);
    // However deep, a body leaves a fifth of the sun: not as dark as where
    // none of it comes.
    RAWFRAME_EXPECT(kFarSteamed[1] + 20 < kFarLit[1] && kFarSteamed[1] > kBesideShaded[1] + 6);
    RAWFRAME_EXPECT(std::abs(kBesideSteamed[1] - kBesideLit[1]) <= 3);
    RAWFRAME_EXPECT(kBesideShaded[1] + 30 < kBesideLit[1] && std::abs(kFarShaded[1] - kFarLit[1]) <= 3);
    // The block drawn as before, and casting nothing: the picture is the one
    // without contact shadows, along the block's edge too, where some of a
    // pixel's samples are its and some the floor's. A roughness past its range,
    // which a texture can give, is no mark and hides none.
    for (const std::uint32_t kSamples : {1U, 4U}) {
        std::array<std::optional<std::vector<std::byte>>, 3> pictures;
        for (std::size_t which = 0; which < pictures.size(); ++which) {
            SceneFrame frame = yard(which > 0);
            frame.samples = kSamples;
            frame.draws[1].castsNothing = which == 2;
            frame.materials.push_back(render_scene::noMaterial());
            frame.materials.back()[7] = which == 2 ? -0.5F : 2.5F;
            frame.materials.back()[render_scene::kFlagsAt] = render_scene::kUnlitFlag;
            frame.draws[1].material = static_cast<std::uint32_t>(frame.materials.size() - 1);
            // The first frames ask for what the later ones draw with.
            for (int index = 0; index < 4; ++index) {
                pictures.at(which) = drawn(**framer, **made, frame, kMeshes);
            }
        }
        const auto& [kWithout, kCast, kNothing] = pictures;
        RAWFRAME_EXPECT(kWithout.has_value() && kCast.has_value() && kNothing.has_value());
        if (!kWithout.has_value() || !kCast.has_value() || !kNothing.has_value()) {
            return;
        }
        std::printf("%u samples: %d pixels darker for what casts, %d for what casts nothing\n",
                    kSamples,
                    darker(*kCast, *kWithout),
                    darker(*kNothing, *kWithout));
        RAWFRAME_EXPECT(darker(*kCast, *kWithout) > 10 && darker(*kNothing, *kWithout) == 0);
    }
}
