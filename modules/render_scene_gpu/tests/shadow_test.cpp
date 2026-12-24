// The shadow filters on lavapipe: on a coarse map, the soft class
// draws a shadow's edge through more shades than the hardware's blend of
// four, the shadow as dark within and the floor as lit without; and the
// top class draws it as sharp as the soft class near its caster
// and wider away from it, as a lamp with a size does.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneDraw;
using render_scene::SceneFrame;

namespace {

/// The sun's shadows' test (renderer_test.cpp), its box twice as large, on a
/// map of 128 texels a cascade, filtered `filter`.
SceneFrame yard(render_scene::ShadowFilter filter) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {.shadows = {.side = 128, .filter = filter}});
    SceneFrame made = scene->queue({.fovY = 1.5707964F, .near = 0.1F, .exposure = 15, .aspect = 1});
    made.temporal.enabled = false;
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    made.draws = {floor, box(8, 1, {1, 1, 1, 1})};
    made.shadows.casters = made.draws;
    for (std::size_t at = 0; at < made.shadows.count; ++at) {
        made.shadows.cascades[at].firstCaster = 0;
        made.shadows.cascades[at].casterCount = 2;
    }
    return made;
}

/// A wall facing the eye six meters ahead, and a rod 30 cm square and a
/// meter and a half long standing out of it toward the eye, its shadow on
/// the wall falling below it, filtered `filter`, under a sun spanning
/// about seventeen degrees, lit by little else.
SceneFrame wall(render_scene::ShadowFilter filter) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {.shadows = {.side = 1024, .filter = filter}});
    SceneFrame made = scene->queue({.fovY = 1.5707964F, .near = 0.1F, .exposure = 15, .aspect = 1});
    made.temporal.enabled = false;
    made.lights.sunWidth = 0.1F;
    made.lights.sky = {500, 500, 500};
    made.lights.ground = {0, 0, 0};
    SceneDraw back = box(6.5F, 8, {1, 1, 1, 1});
    back.model[10] = 0.5F;
    SceneDraw rod = box(5.25F, 0.15F, {1, 1, 1, 1});
    rod.model[10] = 0.75F;
    made.draws = {back, rod};
    made.shadows.casters = made.draws;
    for (std::size_t at = 0; at < made.shadows.count; ++at) {
        made.shadows.cascades[at].firstCaster = 0;
        made.shadows.cascades[at].casterCount = 2;
    }
    return made;
}

/// The same wall and rod by night, under a lamp `radius` wide three meters
/// over the rod and before its tip.
SceneFrame wallByALamp(float radius) {
    SceneFrame made = wall(render_scene::ShadowFilter::Soft);
    made.exposure = 0;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = {0.5F, 0.5F, 0.5F};
    made.lights3d = {
        {.position = {0, 3, -3.5F}, .range = 40, .intensity = {3000, 3000, 3000}, .radius = radius, .shadowSlots = 6}};
    made.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 1, 0, 0}, .indices = {0}};
    made.lightShadows.side = 2048;
    made.lightShadows.casters = made.draws;
    for (std::uint32_t face = 0; face < 6; ++face) {
        render_scene::ShadowSlot slot = render_scene::shadowSlotOf(made.lights3d[0], face);
        slot.x = (face % 4) * 512;
        slot.y = (face / 4) * 512;
        slot.side = 512;
        slot.casterCount = 2;
        made.lightShadows.slots.push_back(slot);
    }
    return made;
}

} // namespace

RAWFRAME_TEST(TheSoftFilterDrawsAShadowsEdgeThroughMoreShades) {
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
    // Along the row through the box's shadow on the floor: how many
    // pixels lie between the shadow's darkest and the floor's lit, well
    // clear of both.
    std::array<std::size_t, 2> between{};
    std::array<std::array<int, 2>, 2> ends{};
    for (const render_scene::ShadowFilter kFilter :
         {render_scene::ShadowFilter::Hardware, render_scene::ShadowFilter::Soft}) {
        const auto kPixels = drawn(**framer, **made, yard(kFilter), kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        std::vector<int> row;
        for (std::uint32_t x = 16; x < 48; ++x) {
            row.push_back(at(*kPixels, x, 39)[0]);
        }
        const auto [kDarkest, kLitmost] = std::ranges::minmax(row);
        const auto kClass = static_cast<std::size_t>(kFilter);
        ends[kClass] = {kDarkest, kLitmost};
        between[kClass] = static_cast<std::size_t>(std::ranges::count_if(row, [&](int red) {
            return red > kDarkest + 8 && red < kLitmost - 8;
        }));
        std::printf("%s: shadow %d, lit %d, %zu between\n",
                    kFilter == render_scene::ShadowFilter::Soft ? "soft" : "hardware",
                    kDarkest,
                    kLitmost,
                    between[kClass]);
    }
    RAWFRAME_EXPECT(between[1] > between[0]);
    RAWFRAME_EXPECT(ends[0][1] > ends[0][0] + 30 && ends[1][1] > ends[1][0] + 30);
    RAWFRAME_EXPECT(std::abs(ends[0][1] - ends[1][1]) < 6);
}

RAWFRAME_TEST(TheTopFilterHardensShadowsAtContact) {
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
    // Across the rod's shadow, near where it meets the wall and a few
    // meters down: how dark it is and how many pixels it shades, by filter;
    // then under a lamp, by a point's and by one 60 cm wide.
    std::array<std::array<std::size_t, 2>, 4> shaded{};
    std::array<std::array<int, 2>, 4> darkest{};
    const std::array<SceneFrame, 4> kFrames = {wall(render_scene::ShadowFilter::Soft),
                                               wall(render_scene::ShadowFilter::ContactHardening),
                                               wallByALamp(0),
                                               wallByALamp(0.3F)};
    constexpr std::array<const char*, 4> kNames = {"soft", "hardening", "a point", "a lamp"};
    for (std::size_t each = 0; each < kFrames.size(); ++each) {
        const auto kPixels = drawn(**framer, **made, kFrames.at(each), kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        for (const std::uint32_t kRow : {34U, 48U}) {
            std::vector<int> row;
            for (std::uint32_t x = 8; x < 40; ++x) {
                row.push_back(at(*kPixels, x, kRow)[0]);
            }
            const auto [kDarkest, kLitmost] = std::ranges::minmax(row);
            const std::size_t kFar = kRow == 48 ? 1 : 0;
            darkest.at(each)[kFar] = kDarkest;
            shaded.at(each)[kFar] = static_cast<std::size_t>(std::ranges::count_if(row, [&](int red) {
                return red < kLitmost - 8;
            }));
            std::printf("%s %s: shadow %d, lit %d, %zu shaded\n",
                        kNames.at(each),
                        kFar == 0 ? "near" : "far",
                        kDarkest,
                        kLitmost,
                        shaded.at(each)[kFar]);
        }
    }
    // Near the wall, as dark and narrow as the soft class draws it; away,
    // wider and lighter, the penumbra wider than the rod.
    RAWFRAME_EXPECT(std::abs(darkest[1][0] - darkest[0][0]) < 10 && shaded[1][0] <= shaded[0][0] + 1);
    RAWFRAME_EXPECT(shaded[1][1] > shaded[0][1] + 1 && darkest[1][1] > darkest[0][1] + 30);
    RAWFRAME_EXPECT(std::abs(darkest[3][0] - darkest[2][0]) < 10 && shaded[3][0] <= shaded[2][0] + 1);
    RAWFRAME_EXPECT(shaded[3][1] >= shaded[2][1] && darkest[3][1] > darkest[2][1] + 30);
}
