// The lamps' light on a lit particle: from the side they stand at, by their
// range, their cone and what stands between, all of them together; and on what
// is seen of one whose middle is out of the picture.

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
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// A lit grey puff three meters wide and five ahead in the dark, `right` of the
/// middle, the side its body shows here at `across`; and a red lamp `away` to
/// its right, or `many` that share its light.
struct Given {
    float right = 0;
    std::int8_t across = 100;
    float away = 10;
    float range = 100;
    std::uint32_t many = 1;
    /// A spot that shines the other way; and a box halfway to it.
    bool turned = false;
    bool walled = false;
};

SceneFrame lampsOn(const Given& given) {
    material::Material grey;
    grey.surface.baseColor = {0.5F, 0.5F, 0.5F};
    SceneFrame made = looking();
    made.tonemapper = render_scene::Tonemapper::Linear;
    made.shadows.count = 0;
    made.lights.sun = made.lights.sky = made.lights.ground = {0, 0, 0};
    made.materials = {render_scene::sceneBlobOf(material::blobOf(grey))};
    made.textures = {render_scene::SceneTextures{}};
    made.particles.records = {
        particles::ParticleRecord{.place = {given.right, 0, -5}, .size = 3, .body = {given.across, 0, 0, 0}}};
    made.particles.emitters = {particles::EmitterDraw{.first = 0, .count = 1, .lifetime = 2, .lit = true}};
    render_scene::SceneLight lamp{.position = {given.right + given.away, 0, -5},
                                  .range = given.range,
                                  .intensity = {6e6F / static_cast<float>(given.many), 0, 0}};
    if (given.turned) {
        lamp.spot = true;
        lamp.direction = {1, 0, 0};
        lamp.cosInner = 0.9F;
        lamp.cosOuter = 0.8F;
    }
    if (given.walled) {
        lamp.shadowSlots = 6;
        made.lightShadows.side = 512;
        made.lightShadows.casters = {box(5, 1, {1, 1, 1, 1})};
        made.lightShadows.casters[0].model[12] = given.right + (given.away / 2);
        for (std::uint32_t face = 0; face < 6; ++face) {
            render_scene::ShadowSlot slot = render_scene::shadowSlotOf(lamp, face);
            slot.x = 128 * (face % 4);
            slot.y = 128 * (face / 4);
            slot.side = 128;
            slot.casterCount = 1;
            made.lightShadows.slots.push_back(slot);
        }
    }
    made.lights3d.assign(given.many, lamp);
    made.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, given.many, 0, 0}};
    for (std::uint32_t each = 0; each < given.many; ++each) {
        made.clusters.indices.push_back(each);
    }
    return made;
}

} // namespace

RAWFRAME_TEST(LampsLightALitParticle) {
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
    const auto kColor = [&](const Given& given, std::size_t x = 32) {
        const auto kPixels =
            litWith(**framer, **made, lampsOn(given), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, x, 32) : std::array<int, 3>{-1, -1, -1};
    };
    // In the lamp's color alone; some of it comes through to the far side.
    const auto kNear = kColor({});
    const int kBehind = kColor({.across = -100})[0];
    std::printf("by a red lamp %d %d %d, away from it %d\n", kNear[0], kNear[1], kNear[2], kBehind);
    RAWFRAME_EXPECT(kNear[0] > kBehind + 10 && kNear[1] < 3 && kNear[2] < 3);
    // Seventeen that share its light give the same.
    RAWFRAME_EXPECT(std::abs(kColor({.many = 17})[0] - kNear[0]) <= 1);
    // None out of its reach, behind its back, or behind a box.
    RAWFRAME_EXPECT(kColor({.range = 9})[0] == 0 && kColor({.turned = true})[0] == 0 &&
                    kColor({.walled = true})[0] == 0);
    // Nor through the sides of a closed room, into it or out of it; in one with the
    // lamp it is lit as in the open.
    const auto kRoomed = [&](float middle, float half, bool holdsLamp) {
        SceneFrame frame = lampsOn({});
        frame.probes = {render_scene::SceneProbe{.position = {middle, 0, -5}, .half = {half, half, half}, .room = 1}};
        frame.lights3d[0].room = holdsLamp ? 1 : 0;
        const auto kPixels =
            litWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    RAWFRAME_EXPECT(kRoomed(Given{}.away, 1, true) == 0 && kRoomed(0, 1, false) == 0 &&
                    std::abs(kRoomed(0, 20, true) - kNear[0]) <= 1);
    // Half out of the picture, whose edge is five meters to the right: lit by a
    // lamp out there, and not by one that reaches its middle and nothing that
    // is seen. The clusters no longer name that one, so it would go out at once.
    RAWFRAME_EXPECT(kColor({.right = 5.75F, .away = 3.25F}, 62)[0] > 10);
    RAWFRAME_EXPECT(kColor({.right = 5.75F, .away = 3.25F, .range = 3.6F}, 62)[0] == 0);
}
