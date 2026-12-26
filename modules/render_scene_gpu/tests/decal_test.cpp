// The decals on lavapipe: a decal thrown onto an unlit white box's
// face shows its texture there the right way round, green on its left and
// blue on its right, and the face around it stays white. A decal's normal
// texture turns a lit face toward its right where it lies, to a sun there,
// and its roughness spreads a smooth metal's highlight there. A
// double-sided wall seen from behind takes the decals thrown at that side,
// and none thrown at its front.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

RAWFRAME_TEST(ADecalLaysItsTextureOverTheSurfaceInItsBox) {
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
    // Two texels across: green, then blue.
    texture::Texture halves{.format = texture::Format::Rgba8Srgb};
    halves.levels.push_back({.width = 2,
                             .height = 1,
                             .bytes = {std::byte{0},
                                       std::byte{255},
                                       std::byte{0},
                                       std::byte{255},
                                       std::byte{0},
                                       std::byte{0},
                                       std::byte{255},
                                       std::byte{255}}});
    const auto kHalves = std::make_shared<const texture::Texture>(std::move(halves));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xde ? kHalves : nullptr;
    };
    // An unlit white box four meters ahead, its face toward the eye at 2.5
    // meters; a decal a meter square on the face's left half, thrown along
    // -Z.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.dither = false;
    render_scene::SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1;
    frame.materials = {render_scene::noMaterial(), unlit};
    render_scene::SceneDecal decal{.color = {1, 1, 1, 1}, .texture = 0xde};
    // Into its box: one over its half sides, about (-0.5, 0, -2.5).
    decal.toBox = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 1, 0, 5, 1};
    frame.decals = {decal};
    // One cluster holding the decal.
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 0, 1, 0}, .indices = {0}};
    const auto kPixels =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::decalsDrawn, kTextures);
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    const auto kLeft = at(*kPixels, 21, kSide / 2);
    const auto kRight = at(*kPixels, 30, kSide / 2);
    const auto kOutside = at(*kPixels, 15, kSide / 2);
    const auto kBeside = at(*kPixels, 45, kSide / 2);
    std::printf("the decal's left %d %d %d, right %d %d %d; the face outside %d %d %d and beside %d %d %d\n",
                kLeft[0],
                kLeft[1],
                kLeft[2],
                kRight[0],
                kRight[1],
                kRight[2],
                kOutside[0],
                kOutside[1],
                kOutside[2],
                kBeside[0],
                kBeside[1],
                kBeside[2]);
    RAWFRAME_EXPECT(kLeft[1] > kLeft[0] + 60 && kLeft[1] > kLeft[2] + 60);
    RAWFRAME_EXPECT(kRight[2] > kRight[0] + 60 && kRight[2] > kRight[1] + 60);
    RAWFRAME_EXPECT(kOutside[0] > 190 && kOutside[1] > 190 && kOutside[2] > 190 && kBeside[0] > 190 &&
                    kBeside[1] > 190 && kBeside[2] > 190);
}

RAWFRAME_TEST(ADecalOfAFrameThatFailedIsDrawnInTheNext) {
    const auto kTexel = [](std::byte red, std::byte green) {
        texture::Texture texel{.format = texture::Format::Rgba8Srgb};
        texel.levels.push_back({.width = 1, .height = 1, .bytes = {red, green, std::byte{0}, std::byte{255}}});
        return std::make_shared<const texture::Texture>(std::move(texel));
    };
    const auto kRed = kTexel(std::byte{255}, std::byte{0});
    const auto kGreen = kTexel(std::byte{0}, std::byte{255});
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xde ? kGreen : id == 0xdf ? kRed : nullptr;
    };
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // A decal over the middle of a box's face, if one is given.
    const auto kFrame = [](std::uint64_t decal, bool bloom) {
        SceneFrame frame = looking();
        frame.shadows.count = 0;
        frame.draws = {box(4, 1.5F, {1, 1, 1, 1})};
        frame.bloom.enabled = bloom;
        if (decal != 0) {
            render_scene::SceneDecal over{.color = {1, 1, 1, 1}, .texture = decal};
            over.toBox = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 2.5F, 1};
            frame.decals = {over};
            frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 0, 1, 0}, .indices = {0}};
        }
        return frame;
    };
    using Statistics = render_scene_gpu::RendererStatistics;
    // First how many passes a frame with a bloom has, then a device that holds
    // no more: one that has a decal to fill as well fails after that.
    std::uint32_t passes = 512;
    for (const bool kFull : {false, true}) {
        const auto kDevice = opened({.adapters = render::Adapters::Any, .framePasses = passes});
        if (kDevice == nullptr) {
            return;
        }
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
        auto framer = render::Framer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value() && framer.has_value());
        if (!made.has_value() || !framer.has_value()) {
            return;
        }
        RAWFRAME_EXPECT(
            drawnWith(**framer, **made, kFrame(0, true), kMeshes, &Statistics::framesBloomed, kTextures).has_value());
        passes = (*framer)->statistics().mostUsed.passes;
        if (!kFull) {
            continue;
        }
        // The decals' pipelines made, by another.
        RAWFRAME_EXPECT(
            drawnWith(**framer, **made, kFrame(0xdf, false), kMeshes, &Statistics::decalsDrawn, kTextures).has_value());
        const std::array<render::FrameRecorder*, 1> kRecorders = {made->get()};
        const SceneFrame kTooMuch = kFrame(0xde, true);
        bool failed = false;
        for (int attempt = 0; attempt < 10 && !failed; ++attempt) {
            (*made)->prepare(&kTooMuch, kMeshes, kTextures);
            RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value());
            failed = !(*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value();
        }
        const auto kPixels = drawn(**framer, **made, kFrame(0xde, false), kMeshes, kTextures);
        RAWFRAME_EXPECT(failed && kPixels.has_value());
        if (kPixels.has_value()) {
            const auto kMiddle = at(*kPixels, kSide / 2, kSide / 2);
            std::printf(
                "%u passes; the decal after a failed frame: %d %d %d\n", passes, kMiddle[0], kMiddle[1], kMiddle[2]);
            RAWFRAME_EXPECT(kMiddle[1] > kMiddle[0] + 60);
        }
    }
}

RAWFRAME_TEST(ADecalBendsTheNormalsAndLaysTheRoughnessInItsBox) {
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
    // White, covering all; and a normal turned sixty degrees toward the
    // decal's right, (0.87, 0, 0.5) as glTF's normal textures hold it.
    const auto kTexel = [](std::array<std::uint8_t, 4> bytes, texture::Format format) {
        texture::Texture texel{.format = format};
        texel.levels.push_back(
            {.width = 1,
             .height = 1,
             .bytes = {std::byte{bytes[0]}, std::byte{bytes[1]}, std::byte{bytes[2]}, std::byte{bytes[3]}}});
        return std::make_shared<const texture::Texture>(std::move(texel));
    };
    const auto kWhite = kTexel({255, 255, 255, 255}, texture::Format::Rgba8Srgb);
    const auto kTurned = kTexel({238, 128, 191, 255}, texture::Format::Rgba8);
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        if (id == 0xde) {
            return kWhite;
        }
        return id == 0xdf ? kTurned : nullptr;
    };
    // A white box's face 2.5 meters ahead, lit by the sun alone, sixty
    // degrees to the right; a decal a meter square on the face's left
    // half.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.dither = false;
    frame.lights.sky = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sun = {10000, 10000, 10000};
    frame.lights.toSun = {0.866F, 0, 0.5F};
    frame.draws = {box(4, 1.5F, {1, 1, 1, 1})};
    frame.materials = {render_scene::noMaterial()};
    render_scene::SceneDecal decal{.color = {1, 1, 1, 1}, .texture = 0xde, .normal = 0xdf};
    decal.toBox = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 1, 0, 5, 1};
    frame.decals = {decal};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 0, 1, 0}, .indices = {0}};
    const auto kBent =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::decalsDrawn, kTextures);
    RAWFRAME_EXPECT(kBent.has_value());
    frame.decals[0].normal = 0;
    const auto kFlat =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::decalsDrawn, kTextures);
    RAWFRAME_EXPECT(kFlat.has_value());
    // A smooth white metal's face, the sun high behind the eye: its
    // highlight falls off the face, but where the decal lays a roughness
    // of one, it spreads there.
    frame.lights.toSun = {0, 0.7071F, 0.7071F};
    render_scene::MaterialBlob metal = render_scene::noMaterial();
    metal[3] = 1;
    metal[7] = 0.05F;
    frame.materials = {metal};
    frame.decals[0].roughness = 1;
    const auto kRough =
        drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::decalsDrawn, kTextures);
    RAWFRAME_EXPECT(kRough.has_value());
    if (!kBent.has_value() || !kFlat.has_value() || !kRough.has_value()) {
        return;
    }
    // The same texel, under the bent normals and without them: turned
    // toward the sun, it takes twice the light.
    const auto kBentLit = at(*kBent, 25, kSide / 2);
    const auto kFlatLit = at(*kFlat, 25, kSide / 2);
    const auto kSpread = at(*kRough, 25, kSide / 2);
    const auto kSmooth = at(*kRough, 45, kSide / 2);
    std::printf("bent %d, flat %d; rough %d, smooth %d\n", kBentLit[1], kFlatLit[1], kSpread[1], kSmooth[1]);
    RAWFRAME_EXPECT(kFlatLit[1] + 20 < kBentLit[1] && kSmooth[1] + 20 < kSpread[1]);
}

RAWFRAME_TEST(ADoubleSidedWallTakesTheDecalsOfTheSideSeen) {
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
    // A white wall whose front looks away from the eye, and a green decal
    // over all of it.
    const auto kWall = leaf(-1);
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t) {
        return kWall;
    };
    texture::Texture flat{.format = texture::Format::Rgba8Srgb};
    flat.levels.push_back({.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{255})});
    const auto kFlat = std::make_shared<const texture::Texture>(std::move(flat));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t) {
        return kFlat;
    };
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    render_scene::SceneDraw wall = box(2.5F, 1.5F, {1, 1, 1, 1}, 1);
    wall.material = 1;
    frame.draws = {wall};
    render_scene::MaterialBlob both = render_scene::noMaterial();
    // Unlit, and double-sided.
    both[render_scene::kFlagsAt] = 65;
    frame.materials = {render_scene::noMaterial(), both};
    frame.clusters = {.tilesX = 1, .tilesY = 1, .slices = 1, .ranges = {0, 0, 1, 0}, .indices = {0}};
    // Thrown at the side the eye sees, then at the wall's front.
    const auto kMiddle = [&](float front) {
        render_scene::SceneDecal decal{.color = {0, 1, 0, 1}, .texture = 0xde};
        decal.toBox = {front, 0, 0, 0, 0, 1, 0, 0, 0, 0, front, 0, 0, 0, front * 2.5F, 1};
        frame.decals = {decal};
        const auto kPixels = drawnWhole(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, kSide / 2, kSide / 2) : std::array<int, 3>{};
    };
    const std::array<int, 3> kSeen = kMiddle(1);
    const std::array<int, 3> kBeyond = kMiddle(-1);
    std::printf("thrown at the side seen %d %d %d, at the other %d %d %d\n",
                kSeen[0],
                kSeen[1],
                kSeen[2],
                kBeyond[0],
                kBeyond[1],
                kBeyond[2]);
    RAWFRAME_EXPECT(kSeen[1] > kSeen[0] + 50 && kBeyond[0] > 190 && kBeyond[2] > 190);
}
