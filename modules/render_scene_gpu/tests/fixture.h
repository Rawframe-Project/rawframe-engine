#pragma once

// What the scene's GPU tests share: the device opened, a view as
// the queue stage makes it, boxes, and a frame drawn and read back.

#include "rawframe/base/half.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/mesh/shape.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/device.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::scene_fixture {

/// How long a test waits for a frame it drew: lavapipe compiles a
/// pipeline on the CPU the first time a frame uses it, which a machine
/// loaded by other builds takes far longer over than its five seconds
/// alone; past this, a frame that never ends still fails.
inline constexpr std::uint64_t kFrameWait = 60'000'000'000;

using test::opened;

/// The target's side, in pixels.
inline constexpr std::uint32_t kSide = 64;

/// A view from the origin along -Z, a square field a quarter turn high, as
/// the queue stage would make it, with the engine's default light; not
/// antialiased over time unless asked, so a frame is drawn alone.
inline render_scene::SceneFrame looking(bool temporal = false) {
    const auto kSchema = *schema::RegistryBuilder{}.freeze();
    auto scene = *render_scene::Scene::create(*kSchema, {});
    render_scene::SceneFrame made = scene->queue({.fovY = 1.5707964F, .near = 0.1F, .exposure = 15, .aspect = 1});
    made.temporal.enabled = temporal;
    return made;
}

/// A box of half sides `half` at `z` meters ahead, in sRGB `color`.
inline render_scene::SceneDraw
box(float z, float half, std::array<float, 4> color, std::uint64_t mesh = render_scene::kBox) {
    render_scene::SceneDraw draw{.mesh = mesh, .color = color};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        draw.model[(axis * 4) + axis] = half;
    }
    draw.model[14] = -z;
    draw.model[15] = 1;
    return draw;
}

/// The last `count` of a frame's draws seen through, told as the scene tells
/// it: by their place, and by their materials, which are set before.
inline void seenThrough(render_scene::SceneFrame& frame, std::size_t count = 1) {
    frame.translucent = count;
    for (std::size_t at = frame.draws.size() - count; at < frame.draws.size(); ++at) {
        render_scene::MaterialBlob& blob = frame.materials.at(frame.draws[at].material);
        blob = render_scene::blending(blob);
    }
}

/// A leaf two meters wide, its one face and its normals toward `z`, one for
/// the eye and minus one away from it.
inline std::shared_ptr<const mesh::Mesh> leaf(float z) {
    mesh::Shape made;
    made.positions = {{-z, -1, 0}, {z, -1, 0}, {z, 1, 0}, {-z, 1, 0}};
    made.normals.assign(4, {0, 0, z});
    made.uvs = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    made.indices = {0, 1, 2, 0, 2, 3};
    made.parts = {{.firstIndex = 0, .indexCount = 6}};
    return std::make_shared<const mesh::Mesh>(*mesh::cooked(made));
}

/// A pixel's red, green, and blue.
inline std::array<int, 3> at(const std::vector<std::byte>& pixels, std::uint32_t x, std::uint32_t y) {
    const std::size_t kAt = (std::size_t{y} * kSide + x) * 4;
    return {std::to_integer<int>(pixels[kAt]),
            std::to_integer<int>(pixels[kAt + 1]),
            std::to_integer<int>(pixels[kAt + 2])};
}

/// A cube of one level, each face one light: +X, -X, +Y, -Y, +Z, -Z.
inline std::shared_ptr<const texture::Texture> cubeOf(const std::array<std::array<float, 3>, 6>& faces, float own = 1) {
    texture::Texture made{.format = texture::Format::Rgba16Float, .faces = 6};
    texture::Level level{.width = 4, .height = 4};
    for (const std::array<float, 3>& kFace : faces) {
        for (std::uint32_t texel = 0; texel < 16; ++texel) {
            for (const float kChannel : {kFace[0], kFace[1], kFace[2], own}) {
                const std::uint16_t kHalf = base::halfOf(kChannel);
                level.bytes.push_back(static_cast<std::byte>(kHalf & 0xFFU));
                level.bytes.push_back(static_cast<std::byte>(kHalf >> 8U));
            }
        }
    }
    made.levels.push_back(std::move(level));
    return std::make_shared<const texture::Texture>(std::move(made));
}

/// The light a pixel's sRGB bytes stand for, of one, a channel each.
inline std::array<float, 3> lightAt(const std::vector<std::byte>& pixels, std::uint32_t x, std::uint32_t y) {
    const auto kLightOf = [](int byte) {
        const float kShare = static_cast<float>(byte) / 255;
        return kShare <= 0.04045F ? kShare / 12.92F : std::pow((kShare + 0.055F) / 1.055F, 2.4F);
    };
    const std::array<int, 3> kAt = at(pixels, x, y);
    return {kLightOf(kAt[0]), kLightOf(kAt[1]), kLightOf(kAt[2])};
}

/// One frame drawn and read back through `render`'s framer; the
/// pipelines are made as the device answers, a few frames at most.
inline std::optional<std::vector<std::byte>> drawn(render::Framer& framer,
                                                   render_scene_gpu::SceneRenderer& renderer,
                                                   const render_scene::SceneFrame& frame,
                                                   const render_scene_gpu::MeshSource& meshes,
                                                   const render_scene_gpu::TextureSource& textures = {},
                                                   std::uint32_t side = kSide,
                                                   const render::PartsLeftOut* leftOut = nullptr) {
    const std::array<render::FrameRecorder*, 2> kRecorders = {&renderer, &renderer.ahead()};
    const std::uint64_t kBefore = renderer.statistics().frames;
    for (int attempt = 0; attempt < 1000 && renderer.statistics().frames == kBefore; ++attempt) {
        renderer.prepare(&frame, meshes, textures);
        RAWFRAME_EXPECT(framer.finish(kFrameWait).has_value());
        const auto kMade =
            framer.make(kRecorders, {.width = side, .height = side, .readBack = true, .leftOut = leftOut});
        RAWFRAME_EXPECT(kMade.has_value());
        if (!kMade.has_value()) {
            std::printf("%s\n", std::string{kMade.error().description()}.c_str());
            for (const auto& each : kMade.error().context()) {
                std::printf("  %s: %s\n", std::string{each.key}.c_str(), std::string{each.value}.c_str());
            }
            return std::nullopt;
        }
    }
    RAWFRAME_EXPECT(framer.finish(kFrameWait).has_value());
    // Whatever a test draws, the view named all it wrote.
    RAWFRAME_EXPECT(framer.statistics().mostUnnamedBytes == 0);
    return framer.pixels();
}

/// One frame drawn and read back once the renderer draws what `counted`
/// counts: an effect's pipelines are asked for when a frame first wants
/// it, and the frames before the device answers go without it.
inline std::optional<std::vector<std::byte>> drawnWith(render::Framer& framer,
                                                       render_scene_gpu::SceneRenderer& renderer,
                                                       const render_scene::SceneFrame& frame,
                                                       const render_scene_gpu::MeshSource& meshes,
                                                       std::uint64_t render_scene_gpu::RendererStatistics::* counted,
                                                       const render_scene_gpu::TextureSource& textures = {}) {
    const std::uint64_t kBefore = renderer.statistics().*counted;
    std::optional<std::vector<std::byte>> pixels;
    for (int attempt = 0; attempt < 1000 && renderer.statistics().*counted == kBefore; ++attempt) {
        pixels = drawn(framer, renderer, frame, meshes, textures);
    }
    return pixels;
}

/// One frame drawn and read back once it lacks nothing it asked for, its
/// models' own pipelines among it.
inline std::optional<std::vector<std::byte>> drawnWhole(render::Framer& framer,
                                                        render_scene_gpu::SceneRenderer& renderer,
                                                        const render_scene::SceneFrame& frame,
                                                        const render_scene_gpu::MeshSource& meshes,
                                                        const render_scene_gpu::TextureSource& textures = {}) {
    std::optional<std::vector<std::byte>> pixels = drawn(framer, renderer, frame, meshes, textures);
    for (int attempt = 0; attempt < 1000 && !renderer.settled(); ++attempt) {
        pixels = drawn(framer, renderer, frame, meshes, textures);
    }
    RAWFRAME_EXPECT(renderer.settled());
    return pixels;
}

/// A dark room's frame: a white floor two meters below the eye, a
/// half-meter box standing on it eight ahead, and a light to its right
/// casting its shadow left: a spot three meters up shining down, or a lamp
/// at the eye's height; one cluster holding it, and its squares of a small
/// atlas taking both models, as the queue stage would place them; exposed
/// for a dim room.
inline render_scene::SceneFrame lamplit(bool spot) {
    render_scene::SceneFrame frame = looking();
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {0, 0, 0};
    frame.exposure = 0;
    frame.shadows.count = 0;
    render_scene::SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    render_scene::SceneDraw cube = box(8, 0.5F, {1, 1, 1, 1});
    cube.model[13] = -1.4F;
    frame.draws = {floor, cube};
    render_scene::SceneLight light{.position = {2, spot ? 1.0F : 0.0F, -8}, .range = 10};
    const float kCandela = spot ? 300 / std::numbers::pi_v<float> : 1200 / (4 * std::numbers::pi_v<float>);
    light.intensity = {kCandela, kCandela, kCandela};
    if (spot) {
        light.spot = true;
        light.direction = {0, -1, 0};
        light.cosInner = std::cos(0.9F);
        light.cosOuter = std::cos(1.1F);
    }
    light.shadowSlots = spot ? 1 : 6;
    frame.lights3d = {light};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 1, 0, 0}, .indices = {0}};
    frame.lightShadows.side = 512;
    frame.lightShadows.casters = {floor, cube};
    for (std::uint32_t face = 0; face < light.shadowSlots; ++face) {
        render_scene::ShadowSlot slot = render_scene::shadowSlotOf(light, face);
        slot.x = (face % 4) * 128;
        slot.y = (face / 4) * 128;
        slot.side = 128;
        slot.casterCount = 2;
        frame.lightShadows.slots.push_back(slot);
    }
    return frame;
}

/// `given` drawn as `drawnWith` does, its lit emitters given the square toward
/// the sun that a player gives them: about all of its particles, in view or not.
inline std::optional<std::vector<std::byte>> litWith(render::Framer& framer,
                                                     render_scene_gpu::SceneRenderer& renderer,
                                                     render_scene::SceneFrame given,
                                                     const render_scene_gpu::MeshSource& meshes,
                                                     std::uint64_t render_scene_gpu::RendererStatistics::* counted,
                                                     const render_scene_gpu::TextureSource& textures = {}) {
    particles::SunSquare square;
    float across = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        float least = 0;
        float most = 0;
        for (const particles::ParticleRecord& kRecord : given.particles.records) {
            const bool kFirst = &kRecord == given.particles.records.data();
            least =
                kFirst ? kRecord.place.at(axis) - kRecord.size : std::min(least, kRecord.place.at(axis) - kRecord.size);
            most =
                kFirst ? kRecord.place.at(axis) + kRecord.size : std::max(most, kRecord.place.at(axis) + kRecord.size);
        }
        square.middle.at(axis) = (least + most) / 2;
        across += (most - least) * (most - least);
    }
    square.width = std::sqrt(across);
    for (std::vector<particles::EmitterDraw>* const kList : {&given.particles.emitters, &given.particles.unseen}) {
        for (particles::EmitterDraw& emitter : *kList) {
            emitter.sun = emitter.lit ? square : particles::SunSquare{};
        }
    }
    return drawnWith(framer, renderer, given, meshes, counted, textures);
}

} // namespace rawframe::scene_fixture
