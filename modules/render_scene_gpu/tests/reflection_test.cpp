// The screen-space reflections on lavapipe: a mirror floor shows
// the red block standing on it below the block's foot with the
// reflections, where without them it shows only the sky's light; and the
// first frame, with no picture before, draws none. Where the floor's normal
// map leans, what it mirrors moves, and the ambient occlusion does not.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// A view, looking down unless `camera` says else, across a mirror floor at
/// a red block standing on it, antialiased over time.
SceneFrame hall(bool reflecting,
                const render_scene::SceneCamera& camera = {
                    .pitch = -0.7F, .fovY = 1.5707964F, .near = 0.1F, .exposure = 12, .aspect = 1}) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    SceneFrame made = scene->queue(camera);
    made.temporal.enabled = true;
    made.shadows.count = 0;
    made.lights.sun = {0, 0, 0};
    made.lights.sky = {4000, 4000, 4000};
    made.lights.ground = {0, 0, 0};
    render_scene::SceneDraw floor = box(5, 1, {1, 1, 1, 1});
    floor.model[0] = 20;
    floor.model[5] = 0.5F;
    floor.model[10] = 20;
    floor.normal[0] = 1.0F / 20;
    floor.normal[5] = 2;
    floor.normal[10] = 1.0F / 20;
    floor.model[13] = -2.5F;
    floor.material = 1;
    render_scene::SceneDraw block = box(5, 1, {1, 0, 0, 1});
    block.model[13] = -1;
    made.draws = {floor, block};
    render_scene::MaterialBlob mirror = render_scene::noMaterial();
    mirror[3] = 1;
    mirror[7] = 0;
    made.materials = {render_scene::noMaterial(), mirror};
    if (reflecting) {
        made.reflections = {.enabled = true, .distance = 20};
    }
    // Nothing moves.
    for (render_scene::SceneDraw& draw : made.draws) {
        draw.previous = draw.model;
    }
    return made;
}

bool red(const std::array<int, 3>& pixel) {
    return pixel[0] > pixel[1] + 40;
}

} // namespace

RAWFRAME_TEST(AMirrorFloorShowsTheBlockOnItWithScreenSpaceReflections) {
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
    // Eight jittered frames, each after the first reusing the picture
    // before, as the reflections need.
    const auto kDrawn = [&](SceneFrame frame) {
        std::optional<std::vector<std::byte>> pixels;
        for (std::uint64_t index = 0; index < 8; ++index) {
            frame.temporal.jitter = render_scene::temporalJitter(index);
            frame.temporal.history = index > 0;
            pixels = drawn(**framer, **made, frame, kMeshes);
        }
        return pixels;
    };
    const auto kPlain = kDrawn(hall(false));
    const std::uint64_t kBefore = (*made)->statistics().framesReflected;
    const auto kReflected = kDrawn(hall(true));
    RAWFRAME_EXPECT(kPlain.has_value() && kReflected.has_value());
    if (!kPlain.has_value() || !kReflected.has_value()) {
        return;
    }
    // The first frame has no picture before to reflect.
    RAWFRAME_EXPECT(kBefore == 0 && (*made)->statistics().framesReflected == 7);
    // The block's foot: the lowest red pixel down the middle without the
    // reflections.
    std::uint32_t foot = 0;
    for (std::uint32_t row = 0; row < kSide; ++row) {
        if (red(at(*kPlain, kSide / 2, row))) {
            foot = row;
        }
    }
    RAWFRAME_EXPECT(foot > 10 && foot + 8 < kSide);
    const std::array<int, 3> kWithout = at(*kPlain, kSide / 2, foot + 4);
    const std::array<int, 3> kWith = at(*kReflected, kSide / 2, foot + 4);
    const std::array<int, 3> kAside = at(*kReflected, 2, kSide - 3);
    std::printf("foot at row %u; below it without %d %d %d, with %d %d %d; the floor aside %d %d %d\n",
                foot,
                kWithout[0],
                kWithout[1],
                kWithout[2],
                kWith[0],
                kWith[1],
                kWith[2],
                kAside[0],
                kAside[1],
                kAside[2]);
    RAWFRAME_EXPECT(!red(kWithout) && red(kWith) && !red(kAside));
    // From a hand's breadth over the floor, ten meters off, where a normal a
    // thousandth out of true shows: the block's side goes straight on down
    // the middle of what the floor mirrors.
    SceneFrame low = hall(true, {.pitch = -0.005F, .fovY = 0.015F, .near = 0.1F, .exposure = 12, .aspect = 1});
    low.draws[0].model[13] = -0.55F;
    low.draws[1].model[0] = low.draws[1].model[5] = low.draws[1].model[10] = 0.5F;
    low.draws[1].model[12] = -0.5F;
    low.draws[1].model[13] = 0.45F;
    low.draws[1].model[14] = -10.5F;
    for (render_scene::SceneDraw& draw : low.draws) {
        draw.previous = draw.model;
    }
    const auto kStraight = kDrawn(low);
    RAWFRAME_EXPECT(kStraight.has_value());
    if (!kStraight.has_value()) {
        return;
    }
    // Its last red column, and that of what the floor mirrors.
    std::array<int, 2> side{};
    for (std::uint32_t column = 0; column < kSide; ++column) {
        side[0] = red(at(*kStraight, column, kSide / 4)) ? static_cast<int>(column) : side[0];
        side[1] = red(at(*kStraight, column, (kSide * 3) / 4)) ? static_cast<int>(column) : side[1];
    }
    std::printf("the block's side at column %d, in the mirror %d\n", side[0], side[1]);
    RAWFRAME_EXPECT(side[0] >= 31 && side[0] <= 32 && std::abs(side[0] - side[1]) <= 1);
}

RAWFRAME_TEST(WhatAMirrorShowsGetsTheAirOnce) {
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
    // An unlit block five meters off in an air that lets about half through:
    // the mirror shows its foot as it looks itself, a pixel or two away.
    const auto kLook = [&](float color, float light, std::uint32_t row) {
        SceneFrame frame = hall(true);
        frame.tonemapper = render_scene::Tonemapper::Linear;
        frame.dither = false;
        frame.lights.sky = {light, light, light};
        frame.lights.ground = {light, light, light};
        frame.air = render_scene::airOf(render_scene::Fog{.visibility = 25}, 0);
        render_scene::MaterialBlob unlit = render_scene::noMaterial();
        unlit[render_scene::kFlagsAt] = 1;
        frame.materials.push_back(unlit);
        frame.draws[1].material = 2;
        frame.draws[1].color = {color, color, color, 1};
        std::optional<std::vector<std::byte>> pixels;
        for (std::uint64_t index = 0; index < 8; ++index) {
            frame.temporal.jitter = render_scene::temporalJitter(index);
            frame.temporal.history = index > 0;
            pixels = drawn(**framer, **made, frame, kMeshes);
        }
        RAWFRAME_EXPECT(pixels.has_value());
        return pixels.has_value() ? lightAt(*pixels, kSide / 2, row)[1] : 0.0F;
    };
    // The block's foot is where a white one ends, in black air.
    constexpr std::uint32_t kAbove = 21;
    constexpr std::uint32_t kUnder = 25;
    const float kWhite = kLook(1, 0, kAbove);
    const float kWhiteShown = kLook(1, 0, kUnder);
    const float kBlack = kLook(0, 4000, kAbove);
    const float kBlackShown = kLook(0, 4000, kUnder);
    std::printf("a white block %.3f, in the mirror %.3f; a black one in bright air %.3f, in the mirror %.3f\n",
                kWhite,
                kWhiteShown,
                kBlack,
                kBlackShown);
    RAWFRAME_EXPECT(kWhite > 0.2F && std::abs(kWhite - kWhiteShown) < kWhite * 0.15F);
    RAWFRAME_EXPECT(kBlack > 0.05F && kBlack < 0.95F && std::abs(kBlack - kBlackShown) < kBlack * 0.15F);
}

RAWFRAME_TEST(ALeaningNormalMapTurnsWhatAFloorMirrorsAndDoesNotDarkenIt) {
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
    // Every normal thirty degrees along the floor, (0.5, 0, 0.87) as a
    // normal map holds it: what the floor mirrors is off to that side.
    texture::Texture texel{.format = texture::Format::Rgba8};
    texel.levels.push_back(
        {.width = 1, .height = 1, .bytes = {std::byte{191}, std::byte{128}, std::byte{238}, std::byte{255}}});
    const auto kLeaning = std::make_shared<const texture::Texture>(std::move(texel));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xdf ? kLeaning : nullptr;
    };
    const auto kDrawn = [&](bool leaning, bool reflecting, bool occluded) {
        SceneFrame frame = hall(reflecting);
        frame.textures = {{}, {}};
        if (leaning) {
            // Its flag that its normal texture bends it.
            frame.materials[1][15] = 16;
            frame.textures[1].normal.id = 0xdf;
        }
        if (!reflecting) {
            // A dull floor, lit from all around, with nothing on it.
            frame.materials[1][3] = 0;
            frame.materials[1][7] = 1;
            frame.draws.pop_back();
            frame.lights.ground = frame.lights.sky;
        }
        frame.occlusion = {.enabled = occluded, .radius = 1, .intensity = 1};
        std::optional<std::vector<std::byte>> pixels;
        for (std::uint64_t index = 0; index < 8; ++index) {
            frame.temporal.jitter = render_scene::temporalJitter(index);
            frame.temporal.history = index > 0;
            pixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        }
        return pixels;
    };
    const auto kFlat = kDrawn(false, true, false);
    const auto kBent = kDrawn(true, true, false);
    const auto kOpen = kDrawn(true, false, false);
    const auto kOccluded = kDrawn(true, false, true);
    RAWFRAME_EXPECT(kFlat.has_value() && kBent.has_value() && kOpen.has_value() && kOccluded.has_value());
    if (!kFlat.has_value() || !kBent.has_value() || !kOpen.has_value() || !kOccluded.has_value()) {
        return;
    }
    // The block's lowest row down the middle, as the test before finds it.
    constexpr std::uint32_t kFoot = 23;
    // The floor's red pixels, from below the block's foot.
    const auto kRed = [](const std::vector<std::byte>& pixels) {
        std::uint32_t count = 0;
        for (std::uint32_t row = kFoot + 4; row < kSide; ++row) {
            count += red(at(pixels, kSide / 2, row)) ? 1 : 0;
        }
        return count;
    };
    const std::array<int, 3> kBefore = at(*kOpen, kSide / 2, kSide - 8);
    const std::array<int, 3> kAfter = at(*kOccluded, kSide / 2, kSide - 8);
    std::printf("red down the middle: flat %u, bent %u; the floor open %d, occluded %d; occluded frames %llu\n",
                kRed(*kFlat),
                kRed(*kBent),
                kBefore[1],
                kAfter[1],
                static_cast<unsigned long long>((*made)->statistics().framesOccluded));
    RAWFRAME_EXPECT(kRed(*kBent) * 2 < kRed(*kFlat));
    RAWFRAME_EXPECT((*made)->statistics().framesOccluded > 0 && kBefore[1] > 60 &&
                    std::abs(kAfter[1] - kBefore[1]) <= 2);
}
