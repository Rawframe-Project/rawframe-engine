// A material shapes its model's surface on the device on
// lavapipe: its parameters, translucency blending over what is behind, its
// textures coloring and cutting it, and its packed, emission, and normal
// textures; its texture stays sharp at a grazing angle; and what is larger
// than a frame's uploads is drawn once whole, as it would have been in one,
// also where two views take from the same frame.
// Skips where no adapter answers, unless RAWFRAME_REQUIRE_GPU is set.

#include "fixture.h"
#include "rawframe/base/half.h"
#include "rawframe/render/device.h"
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
#include <memory>
#include <numbers>
#include <optional>
#include <string>

using namespace rawframe;
using render_scene::SceneDraw;
using render_scene::SceneFrame;
using namespace rawframe::scene_fixture;

RAWFRAME_TEST(AMaterialShapesItsModelsSurface) {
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
    // A box four meters ahead in the dark, exposed so fifty nits are
    // middle grey, with its material second in the frame's.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sun = {0, 0, 0};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {0, 0, 0};
    frame.exposure = std::log2(50.0F / (1.2F * 0.18F));
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    const auto kCenter = [&](const render_scene::MaterialBlob& blob) {
        frame.materials = {render_scene::noMaterial(), blob};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, 32, 32) : std::array<int, 3>{};
    };
    const std::array<int, 3> kDark = kCenter(render_scene::noMaterial());
    // Unlit, its color stands whatever the light; emitting fifty nits, it
    // shows middle grey in the dark.
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[0] = 0.05F;
    unlit[1] = 0.5F;
    unlit[2] = 0.05F;
    unlit[15] = 1;
    const std::array<int, 3> kUnlit = kCenter(unlit);
    render_scene::MaterialBlob glowing = render_scene::noMaterial();
    glowing[8] = 50;
    glowing[9] = 50;
    glowing[10] = 50;
    const std::array<int, 3> kGlowing = kCenter(glowing);
    // A black ball under the default sun: a rougher one spreads the sun's
    // highlight thinner.
    SceneFrame lit = looking();
    lit.shadows.count = 0;
    SceneDraw ball = box(4, 1.5F, {0, 0, 0, 1}, render_scene::kSphere);
    ball.material = 1;
    lit.draws = {ball};
    const auto kHighlight = [&](float roughness) {
        render_scene::MaterialBlob rough = render_scene::noMaterial();
        rough[7] = roughness;
        lit.materials = {render_scene::noMaterial(), rough};
        const auto kPixels = drawn(**framer, **made, lit, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, 35, 22)[0] : -1;
    };
    const int kSmooth = kHighlight(0.3F);
    const int kRough = kHighlight(0.9F);
    std::printf("dark %d, unlit %d %d %d, glowing %d %d %d, highlight smooth %d rough %d\n",
                kDark[0],
                kUnlit[0],
                kUnlit[1],
                kUnlit[2],
                kGlowing[0],
                kGlowing[1],
                kGlowing[2],
                kSmooth,
                kRough);
    RAWFRAME_EXPECT(kDark[0] == 0 && kUnlit[1] > kUnlit[0] + 60 && std::abs(kGlowing[0] - 120) <= 3 &&
                    kSmooth > kRough + 30);
}

namespace {

/// A texture whose every texel and slice differs from its neighbors, so a
/// row written out of its place shows.
std::shared_ptr<const texture::Texture>
varied(texture::Format format, std::uint32_t side, std::uint8_t faces, std::uint32_t depth) {
    texture::Texture made{.format = format, .faces = faces, .depth = depth};
    std::uint32_t mixed = 1;
    for (std::uint32_t each = side; each > 0; each = depth > 1 ? 0 : each / 2) {
        texture::Level level{.width = each, .height = each};
        if (format == texture::Format::Rgba16Float) {
            for (std::uint32_t at = 0; at < each * each * faces * depth * 4; ++at) {
                mixed = (mixed * 1664525U) + 1013904223U;
                const std::uint16_t kHalf = base::halfOf(static_cast<float>(mixed >> 24U) / 255);
                level.bytes.push_back(static_cast<std::byte>(kHalf & 0xFFU));
                level.bytes.push_back(static_cast<std::byte>(kHalf >> 8U));
            }
        } else {
            // BC7's blocks in its sixth mode, one color each.
            const std::uint32_t kBlocks = (each + 3) / 4;
            for (std::uint32_t block = 0; block < kBlocks * kBlocks; ++block) {
                mixed = (mixed * 1664525U) + 1013904223U;
                level.bytes.push_back(std::byte{0x40});
                for (std::uint32_t at = 1; at < 16; ++at) {
                    level.bytes.push_back(at < 8 ? static_cast<std::byte>(mixed >> (at * 3)) : std::byte{0});
                }
            }
        }
        made.levels.push_back(std::move(level));
    }
    return std::make_shared<const texture::Texture>(std::move(made));
}

} // namespace

RAWFRAME_TEST(WhatIsLargerThanAFramesUploadsIsDrawnOnceWhole) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    const std::shared_ptr<const mesh::Mesh> kBall = render_scene::engineMesh(render_scene::kSphere);
    // The ball once more, as the level of one with a triangle twice.
    constexpr std::uint64_t kLeveled = 0x1e7;
    auto leveled = std::make_shared<mesh::Mesh>(*kBall);
    leveled->levels = {{.error = 0.1F, .indices = kBall->indices, .parts = kBall->parts}};
    leveled->indices.insert(leveled->indices.end(), {0, 1, 2});
    leveled->parts.back().indexCount += 3;
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t id) -> std::shared_ptr<const mesh::Mesh> {
        return id == kLeveled ? leveled : kBall;
    };
    // A textured ball before the sky's picture, graded by a table: a mesh,
    // a texture of blocks and its levels, a cube and its levels, and a
    // volume.
    const auto kColor =
        varied(render::samples(*kDevice->adapter(), texture::Format::Bc7Srgb) ? texture::Format::Bc7Srgb
                                                                              : texture::Format::Rgba16Float,
               128,
               1,
               1);
    const auto kSky = varied(texture::Format::Rgba16Float, 32, 6, 1);
    const auto kTable = varied(texture::Format::Rgba16Float, 16, 1, 16);
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == 0x77 ? kColor : id == 0x51 ? kSky : id == 0x7a ? kTable : nullptr;
    };
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.dither = false;
    SceneDraw ball = box(4, 2, {1, 1, 1, 1}, render_scene::kSphere);
    ball.material = 1;
    frame.draws = {ball};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    frame.materials[1][15] = 2;
    frame.textures = {{}, {.base = {.id = 0x77, .filter = material::Filter::Linear}}};
    frame.lights.sky = {20000, 20000, 20000};
    frame.lights.environment = 0x51;
    frame.grading = render_scene::gradingOf(render_scene::Grading{});
    frame.grading.table = 0x7a;
    // Drawn within `budget` until it has settled, and the frames that took.
    const auto kDrawn = [&](std::uint64_t budget) -> std::pair<std::vector<std::byte>, int> {
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice, {.uploadBytesPerFrame = budget});
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return {};
        }
        for (int frames = 1; frames < 400; ++frames) {
            const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
            RAWFRAME_EXPECT(kPixels.has_value());
            if (!kPixels.has_value()) {
                return {};
            }
            if ((**made).settled()) {
                RAWFRAME_EXPECT((**made).statistics().meshesUploaded == 1);
                return {*kPixels, frames};
            }
        }
        return {};
    };
    const auto [kAtOnce, kOne] = kDrawn(render::kFrameUploadBytes / 4 * 3);
    // Some thousand bytes past what the frame itself writes: its clusters
    // most of all, and eighteen thousand of its blocks.
    const auto [kInParts, kMany] = kDrawn((frame.clusters.ranges.size() * sizeof(std::uint32_t)) + 24000);
    std::printf("whole in %d frame, in parts in %d\n", kOne, kMany);
    RAWFRAME_EXPECT(!kAtOnce.empty() && kOne == 1 && kMany > 10);
    RAWFRAME_EXPECT(kInParts == kAtOnce);
    // The same ball as the level of a mesh: its indices come behind the
    // mesh's own, in parts too.
    frame.draws[0].mesh = kLeveled;
    frame.draws[0].firstIndex = static_cast<std::uint32_t>(leveled->indices.size());
    frame.draws[0].indexCount = static_cast<std::uint32_t>(leveled->levels[0].indices.size());
    RAWFRAME_EXPECT(kDrawn((frame.clusters.ranges.size() * sizeof(std::uint32_t)) + 24000).first == kAtOnce);
}

RAWFRAME_TEST(AFrameHasNotSettledWhereSomethingItDrawsArrives) {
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
    // A box and its texture, neither there at first.
    std::shared_ptr<const mesh::Mesh> mesh;
    std::shared_ptr<const texture::Texture> color;
    const render_scene_gpu::MeshSource kMeshes = [&](std::uint64_t) {
        return mesh;
    };
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0x77 ? color : nullptr;
    };
    SceneFrame frame = looking();
    SceneDraw one = box(3, 1, {1, 1, 1, 1});
    one.material = 1;
    frame.draws = {one};
    frame.materials = {render_scene::noMaterial(), render_scene::noMaterial()};
    frame.materials[1][15] = 2;
    frame.textures = {{}, {.base = {.id = 0x77, .filter = material::Filter::Linear}}};
    RAWFRAME_EXPECT(!(**made).settled());
    const auto kSettles = [&] {
        for (int frames = 0; frames < 200; ++frames) {
            RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes, kTextures).has_value());
            if ((**made).settled()) {
                return true;
            }
        }
        return false;
    };
    // All it can have is drawn; then each thing that comes, or is another,
    // has it drawn again.
    RAWFRAME_EXPECT(kSettles());
    mesh = render_scene::engineMesh(render_scene::kBox);
    RAWFRAME_EXPECT(!(**made).settled() && kSettles());
    color = varied(texture::Format::Rgba16Float, 16, 1, 1);
    RAWFRAME_EXPECT(!(**made).settled() && kSettles());
    color = varied(texture::Format::Rgba16Float, 16, 1, 1);
    RAWFRAME_EXPECT(!(**made).settled() && kSettles());
    RAWFRAME_EXPECT((**made).statistics().meshesUploaded == 1);
}

RAWFRAME_TEST(AFrameWhosePlacementsTakeItsWholeBudgetIsStillDrawn) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto made = render_scene_gpu::SceneRenderer::create(*kDevice, {.uploadBytesPerFrame = 1});
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(made.has_value() && framer.has_value());
    if (!made.has_value() || !framer.has_value()) {
        return;
    }
    // Its mesh waits, and what every frame samples is there.
    SceneFrame frame = looking();
    frame.draws = {box(4, 1, {1, 1, 1, 1})};
    const auto kPixels = drawn(**framer, **made, frame, [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    });
    RAWFRAME_EXPECT(kPixels.has_value() && (**made).statistics().meshesUploaded == 0);
}

RAWFRAME_TEST(ViewsOfOneFrameShareItsUploads) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    auto left = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto right = render_scene_gpu::SceneRenderer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value() && left.has_value() && right.has_value());
    if (!framer.has_value() || !left.has_value() || !right.has_value()) {
        return;
    }
    // A texture four times what a frame uploads, and six hundred small
    // ones, whose rows take more of a frame than they hold: each view's own.
    constexpr std::size_t kSmall = 600;
    const auto kPicture = [](std::uint32_t side) {
        texture::Texture made{.format = texture::Format::Rgba8Srgb};
        for (std::uint32_t at = side; at > 0; at /= 2) {
            made.levels.push_back(
                {.width = at, .height = at, .bytes = std::vector<std::byte>(std::size_t{at} * at * 4, std::byte{200})});
        }
        return std::make_shared<const texture::Texture>(std::move(made));
    };
    const std::shared_ptr<const texture::Texture> kLargeOne = kPicture(4096);
    const std::shared_ptr<const texture::Texture> kSmallOne = kPicture(64);
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 1 ? kLargeOne : kSmallOne;
    };
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    SceneFrame frame = looking();
    frame.materials.assign(kSmall + 1, render_scene::noMaterial());
    frame.textures.assign(kSmall + 1, {});
    for (std::size_t at = 0; at <= kSmall; ++at) {
        frame.materials[at][15] = 2;
        frame.textures[at] = {.base = {.id = at + 1, .filter = material::Filter::Linear}};
        SceneDraw one = box(6, 1, {1, 1, 1, 1});
        one.material = static_cast<std::uint32_t>(at);
        frame.draws.push_back(one);
    }
    const std::array<render::FrameRecorder*, 2> kViews = {left->get(), right->get()};
    int frames = 0;
    while (frames < 200 && !((*left)->settled() && (*right)->settled())) {
        (*left)->prepare(&frame, kMeshes, kTextures);
        (*right)->prepare(&frame, kMeshes, kTextures);
        const auto kMade = (*framer)->make(kViews, {.width = kSide, .height = kSide});
        RAWFRAME_EXPECT(kMade.has_value());
        if (!kMade.has_value()) {
            for (const auto& each : kMade.error().context()) {
                std::printf("%s: %s\n", std::string{each.key}.c_str(), std::string{each.value}.c_str());
            }
            return;
        }
        RAWFRAME_EXPECT((*framer)->finish(5'000'000'000).has_value());
        ++frames;
    }
    const render::FramerStatistics& kUsed = (*framer)->statistics();
    std::printf("both whole after %d frames, at most %u of %u bytes in one, %u resources, %u accesses, %u barriers\n",
                frames,
                kUsed.mostUsed.uploadBytes,
                kUsed.limits.uploadBytes,
                kUsed.mostUsed.resources,
                kUsed.mostUsed.accesses,
                kUsed.mostUsed.barriers);
    RAWFRAME_EXPECT((*left)->settled() && (*right)->settled());
    RAWFRAME_EXPECT(kUsed.mostUsed.uploadBytes <= kUsed.limits.uploadBytes && kUsed.mostUnnamedBytes == 0);
}

RAWFRAME_TEST(CastersThatComeAllAtOnceFindTheirRoomWhileTexturesLoad) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    auto left = render_scene_gpu::SceneRenderer::create(*kDevice);
    auto right = render_scene_gpu::SceneRenderer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value() && left.has_value() && right.has_value());
    if (!framer.has_value() || !left.has_value() || !right.has_value()) {
        return;
    }
    // A texture that takes whatever it is given for some frames.
    texture::Texture large{.format = texture::Format::Rgba8};
    large.levels.push_back(
        {.width = 8192, .height = 4096, .bytes = std::vector<std::byte>(std::size_t{8192} * 4096 * 4)});
    const auto kLarge = std::make_shared<const texture::Texture>(std::move(large));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t) {
        return kLarge;
    };
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    SceneFrame frame = looking();
    frame.materials = {render_scene::noMaterial()};
    frame.materials[0][15] = 2;
    frame.textures = {{.base = {.id = 1, .filter = material::Filter::Linear}}};
    frame.draws = {box(6, 1, {1, 1, 1, 1})};
    const std::array<render::FrameRecorder*, 2> kViews = {left->get(), right->get()};
    const auto kDraw = [&](int frames) {
        for (int at = 0; at < frames; ++at) {
            (*left)->prepare(&frame, kMeshes, kTextures);
            (*right)->prepare(&frame, kMeshes, kTextures);
            const auto kMade = (*framer)->make(kViews, {.width = kSide, .height = kSide});
            RAWFRAME_EXPECT(kMade.has_value());
            RAWFRAME_EXPECT((*framer)->finish(5'000'000'000).has_value());
        }
        return (*left)->statistics().models;
    };
    // Until the views draw, with the texture on its way.
    int waited = 0;
    while (kDraw(1) == 0 && waited < 1000) {
        ++waited;
    }
    // Then fourteen thousand casters in each view, from one frame to the
    // next: two megabytes of placements a view, which the views name before
    // either texture takes its share.
    frame.shadows.casters.assign(14000, box(6, 1, {1, 1, 1, 1}));
    for (std::size_t at = 0; at < frame.shadows.count; ++at) {
        frame.shadows.cascades[at].firstCaster = 0;
        frame.shadows.cascades[at].casterCount = at == 0 ? 14000 : 0;
    }
    static_cast<void>(kDraw(3));
    const render::FramerStatistics& kUsed = (*framer)->statistics();
    std::printf("%d frames waited, at most %u of %u bytes, %llu of them unnamed\n",
                waited,
                kUsed.mostUsed.uploadBytes,
                kUsed.limits.uploadBytes,
                static_cast<unsigned long long>(kUsed.mostUnnamedBytes));
    RAWFRAME_EXPECT(waited < 1000 && !(*left)->settled() && kUsed.mostUnnamedBytes == 0);
    RAWFRAME_EXPECT(kUsed.mostUsed.uploadBytes > 8'000'000 && kUsed.mostUsed.uploadBytes <= kUsed.limits.uploadBytes);
}

RAWFRAME_TEST(AFloorsStripesStaySharpAtAGrazingAngle) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    // Lavapipe takes the sampler and filters none by it where a texture is
    // sampled by its gradients, as materials are: 127 with it and without.
    if (kDevice->adapter()->software) {
        std::puts("skip: a software adapter, which has no anisotropy here");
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
    // Stripes eight texels wide, black and white, across the texture or
    // down it, with every level.
    const auto kStriped = [](bool across) {
        texture::Texture striped{.format = texture::Format::Rgba8};
        for (std::uint32_t side = 256; side > 0; side /= 2) {
            const std::uint32_t kTexel = 256 / side;
            texture::Level level{.width = side, .height = side};
            for (std::uint32_t at = 0; at < side * side; ++at) {
                const std::uint32_t kPlace = across ? at % side : at / side;
                const bool kWhite = (kPlace * kTexel / 8) % 2 == 1;
                const std::byte kValue{static_cast<unsigned char>(kTexel >= 16 ? 128 : kWhite ? 255 : 0)};
                level.bytes.insert(level.bytes.end(), {kValue, kValue, kValue, std::byte{255}});
            }
            striped.levels.push_back(std::move(level));
        }
        return std::make_shared<const texture::Texture>(std::move(striped));
    };
    const std::array kStripes = {kStriped(true), kStriped(false)};
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) -> std::shared_ptr<const texture::Texture> {
        return id == 1 || id == 2 ? kStripes[id - 1] : nullptr;
    };
    // A floor twenty meters a side, two below the eye, seen along its
    // stripes: eight meters off, a pixel covers four times as much along
    // the floor as across it.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.dither = false;
    frame.tonemapper = render_scene::Tonemapper::Linear;
    SceneDraw floor = box(8, 1, {1, 1, 1, 1});
    floor.model[0] = 10;
    floor.model[5] = 0.1F;
    floor.model[10] = 10;
    floor.model[13] = -2;
    floor.material = 1;
    frame.draws = {floor};
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1 + 2;
    frame.materials = {render_scene::noMaterial(), unlit};
    // Whichever texture's stripes run away from the eye on the floor.
    int contrast = 0;
    for (const std::uint64_t kTexture : {1U, 2U}) {
        frame.textures = {{}, {.base = {.id = kTexture, .filter = material::Filter::Linear}}};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        if (!kPixels.has_value()) {
            return;
        }
        int least = 255;
        int most = 0;
        for (std::uint32_t x = 16; x < 48; ++x) {
            const int kValue = at(*kPixels, x, 40)[1];
            least = std::min(least, kValue);
            most = std::max(most, kValue);
        }
        contrast = std::max(contrast, most - least);
    }
    std::printf("stripes eight meters off differ by %d\n", contrast);
    // Direct3D 12 on an RTX 5080: 255, and 124 without anisotropy.
    RAWFRAME_EXPECT(contrast > 200);
}

RAWFRAME_TEST(TranslucentModelsBlendOverWhatIsBehindThem) {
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
    // A red box eight meters ahead, and before it a blue pane of glass
    // half opaque, wide enough to cover the box and the sky beside.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw pane = box(4, 1, {0, 0, 1, 1});
    pane.model[0] = 3;
    pane.model[10] = 0.05F;
    pane.material = 1;
    render_scene::MaterialBlob glass = render_scene::noMaterial();
    glass[12] = 0.5F;
    const auto kDrawn = [&](bool paned) {
        frame.draws = {box(8, 1, {1, 0, 0, 1})};
        if (paned) {
            frame.draws.push_back(pane);
        }
        frame.translucent = paned ? 1 : 0;
        frame.materials = {render_scene::noMaterial(), glass};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? *kPixels : std::vector<std::byte>{};
    };
    const std::vector<std::byte> kBare = kDrawn(false);
    const std::vector<std::byte> kPaned = kDrawn(true);
    if (kBare.empty() || kPaned.empty()) {
        return;
    }
    const std::array<int, 3> kBox = at(kBare, 32, 32);
    const std::array<int, 3> kBoxBehind = at(kPaned, 32, 32);
    const std::array<int, 3> kSky = at(kBare, 52, 32);
    const std::array<int, 3> kSkyBehind = at(kPaned, 52, 32);
    std::printf("box %d %d %d, behind glass %d %d %d; sky %d %d %d, behind glass %d %d %d\n",
                kBox[0],
                kBox[1],
                kBox[2],
                kBoxBehind[0],
                kBoxBehind[1],
                kBoxBehind[2],
                kSky[0],
                kSky[1],
                kSky[2],
                kSkyBehind[0],
                kSkyBehind[1],
                kSkyBehind[2]);
    // The red shows through, less of it, and the glass's blue joins it.
    RAWFRAME_EXPECT(kBoxBehind[0] > 40 && kBoxBehind[0] < kBox[0] - 20 && kBoxBehind[2] > kBox[2] + 20);
    RAWFRAME_EXPECT(kSkyBehind != kSky && kSkyBehind[2] > 20);
}

RAWFRAME_TEST(AMaterialsTextureColorsItsModel) {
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
    // Two by two texels, red and green above, blue and white below.
    texture::Texture quarters{.format = texture::Format::Rgba8Srgb};
    quarters.levels.push_back({.width = 2,
                               .height = 2,
                               .bytes = {std::byte{255},
                                         std::byte{0},
                                         std::byte{0},
                                         std::byte{255},
                                         std::byte{0},
                                         std::byte{255},
                                         std::byte{0},
                                         std::byte{255},
                                         std::byte{0},
                                         std::byte{0},
                                         std::byte{255},
                                         std::byte{255},
                                         std::byte{255},
                                         std::byte{255},
                                         std::byte{255},
                                         std::byte{255}}});
    const auto kQuarters = std::make_shared<const texture::Texture>(std::move(quarters));
    std::uint64_t asked = 0;
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        ++asked;
        return id == 0x77 ? kQuarters : nullptr;
    };
    // An unlit box whose material's color is the texture's, sampled
    // nearest: its face toward the eye shows each texel in its quarter,
    // the first row at the top.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    // Pixels compared exactly: undithered.
    frame.dither = false;
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    frame.draws = {shown};
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1 + 2;
    frame.materials = {render_scene::noMaterial(), unlit};
    const auto kQuartersOf = [&](std::uint64_t texture) {
        frame.textures = {
            {}, {.base = {.id = texture, .filter = material::Filter::Nearest, .address = material::Address::Clamp}}};
        (**made).prepare(&frame, kMeshes, kTextures);
        const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
        std::optional<std::vector<std::byte>> pixels;
        const std::uint64_t kBefore = (**made).statistics().frames;
        for (int attempt = 0; attempt < 1000 && (**made).statistics().frames == kBefore; ++attempt) {
            RAWFRAME_EXPECT((**framer).finish(kFrameWait).has_value());
            RAWFRAME_EXPECT(
                (**framer).make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
        }
        RAWFRAME_EXPECT((**framer).finish(kFrameWait).has_value());
        pixels = (**framer).pixels();
        RAWFRAME_EXPECT(pixels.has_value());
        return pixels.has_value()
                   ? std::array{at(*pixels, 24, 24), at(*pixels, 40, 24), at(*pixels, 24, 40), at(*pixels, 40, 40)}
                   : std::array<std::array<int, 3>, 4>{};
    };
    const auto [kRed, kGreen, kBlue, kWhite] = kQuartersOf(0x77);
    // Moved half a texture left, clamped: the green column fills
    // the face's left half as well as its right.
    unlit[18] = 0.5F;
    frame.materials = {render_scene::noMaterial(), unlit};
    const std::array<int, 3> kMoved = kQuartersOf(0x77)[0];
    unlit[18] = 0;
    frame.materials = {render_scene::noMaterial(), unlit};
    // A texture that is not there is sampled as white.
    const auto kNone = kQuartersOf(0x55);
    std::printf("red %d %d %d, green %d %d %d, blue %d %d %d, white %d %d %d, none %d %d %d, uploaded %llu\n",
                kRed[0],
                kRed[1],
                kRed[2],
                kGreen[0],
                kGreen[1],
                kGreen[2],
                kBlue[0],
                kBlue[1],
                kBlue[2],
                kWhite[0],
                kWhite[1],
                kWhite[2],
                kNone[0][0],
                kNone[0][1],
                kNone[0][2],
                static_cast<unsigned long long>((**made).statistics().texturesUploaded));
    RAWFRAME_EXPECT(kRed[0] > kRed[1] + 60 && kRed[0] > kRed[2] + 60);
    RAWFRAME_EXPECT(kGreen[1] > kGreen[0] + 60 && kGreen[1] > kGreen[2] + 60);
    RAWFRAME_EXPECT(kBlue[2] > kBlue[0] + 60 && kBlue[2] > kBlue[1] + 60);
    RAWFRAME_EXPECT(kWhite[0] > 150 && std::abs(kWhite[0] - kWhite[2]) < 10);
    RAWFRAME_EXPECT(kMoved == kGreen);
    for (const std::array<int, 3>& kQuarter : kNone) {
        RAWFRAME_EXPECT(kQuarter == kWhite);
    }
    // The texture, white, the dark cube bound for no sky's picture,
    // and the plain grading table for none, each uploaded once.
    RAWFRAME_EXPECT(asked > 0 && (**made).statistics().texturesUploaded == 4);
}

RAWFRAME_TEST(AMaskedMaterialIsCutWhereItsTextureIsClear) {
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
    // White texels, the top row opaque, the bottom row clear.
    texture::Texture stencil{.format = texture::Format::Rgba8Srgb};
    stencil.levels.push_back({.width = 2, .height = 2, .bytes = std::vector<std::byte>(16, std::byte{255})});
    for (const std::size_t kClear : {11U, 15U}) {
        stencil.levels[0].bytes[kClear] = std::byte{0};
    }
    const auto kStencil = std::make_shared<const texture::Texture>(std::move(stencil));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0x77 ? kStencil : nullptr;
    };
    // An unlit red box masked by the texture's alpha at half, before an
    // unlit green one: the red above, the green seen through below.
    SceneFrame frame = looking();
    frame.shadows.count = 0;
    SceneDraw cut = box(4, 1.5F, {1, 0, 0, 1});
    cut.material = 1;
    SceneDraw behind = box(10, 5, {0, 1, 0, 1});
    behind.material = 2;
    frame.draws = {cut, behind};
    render_scene::MaterialBlob masked = render_scene::noMaterial();
    masked[14] = 0.5F;
    masked[15] = 1 + 4;
    render_scene::MaterialBlob unlit = render_scene::noMaterial();
    unlit[15] = 1;
    frame.materials = {render_scene::noMaterial(), masked, unlit};
    frame.textures = {
        {}, {.base = {.id = 0x77, .filter = material::Filter::Nearest, .address = material::Address::Clamp}}, {}};
    (**made).prepare(&frame, kMeshes, kTextures);
    const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
    const std::uint64_t kBefore = (**made).statistics().frames;
    for (int attempt = 0; attempt < 1000 && (**made).statistics().frames == kBefore; ++attempt) {
        RAWFRAME_EXPECT((**framer).finish(kFrameWait).has_value());
        RAWFRAME_EXPECT((**framer).make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    }
    RAWFRAME_EXPECT((**framer).finish(kFrameWait).has_value());
    const auto kPixels = (**framer).pixels();
    RAWFRAME_EXPECT(kPixels.has_value());
    if (!kPixels.has_value()) {
        return;
    }
    const std::array<int, 3> kAbove = at(*kPixels, 32, 24);
    const std::array<int, 3> kBelow = at(*kPixels, 32, 40);
    std::printf("above %d %d %d, below %d %d %d\n", kAbove[0], kAbove[1], kAbove[2], kBelow[0], kBelow[1], kBelow[2]);
    RAWFRAME_EXPECT(kAbove[0] > kAbove[1] + 60 && kBelow[1] > kBelow[0] + 60);
}

RAWFRAME_TEST(PackedAndEmissionTexturesShapeTheSurface) {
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
    // One texture, white above and black below, linear in its texels.
    texture::Texture halves{.format = texture::Format::Rgba8};
    halves.levels.push_back({.width = 1, .height = 2, .bytes = std::vector<std::byte>(8, std::byte{255})});
    for (const std::size_t kBelow : {4U, 5U, 6U}) {
        halves.levels[0].bytes[kBelow] = std::byte{0};
    }
    const auto kHalves = std::make_shared<const texture::Texture>(std::move(halves));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0x77 ? kHalves : nullptr;
    };
    const render_scene::SceneTexture kSampled{
        .id = 0x77, .filter = material::Filter::Nearest, .address = material::Address::Clamp};
    SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
    shown.material = 1;
    const auto kHalvesOf = [&](SceneFrame& frame, const material::Material& surface) {
        frame.shadows.count = 0;
        frame.draws = {shown};
        frame.materials = {render_scene::noMaterial(), render_scene::sceneBlobOf(material::blobOf(surface))};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? std::pair{at(*kPixels, 32, 24)[0], at(*kPixels, 32, 40)[0]} : std::pair{-1, -1};
    };
    // Glowing fifty nits in the dark where the emission texture is white,
    // exposed so that is middle grey.
    SceneFrame dark = looking();
    dark.lights.sun = {0, 0, 0};
    dark.lights.sky = {0, 0, 0};
    dark.lights.ground = {0, 0, 0};
    dark.exposure = std::log2(50.0F / (1.2F * 0.18F));
    material::Material glowing;
    glowing.surface.emissionLuminance = 50;
    glowing.textures.emission.id = 0x77;
    dark.textures = {{}, {.emission = kSampled}};
    const auto [kGlowAbove, kGlowBelow] = kHalvesOf(dark, glowing);
    // Under the sky alone, occluded where the packed texture's red is
    // nought.
    SceneFrame sky = looking();
    sky.lights.sun = {0, 0, 0};
    material::Material occluded;
    occluded.textures.packed.id = 0x77;
    occluded.textures.occlusion = material::Channel::Red;
    sky.textures = {{}, {.packed = kSampled}};
    const auto [kSkyAbove, kSkyBelow] = kHalvesOf(sky, occluded);
    std::printf(
        "glowing %d above, %d below; under the sky %d above, %d below\n", kGlowAbove, kGlowBelow, kSkyAbove, kSkyBelow);
    RAWFRAME_EXPECT(std::abs(kGlowAbove - 120) <= 3 && kGlowBelow == 0 && kSkyAbove > 60 && kSkyBelow < 5);
}

RAWFRAME_TEST(ANormalTextureBendsTheLight) {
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
    // A tangent-space normal leaning 45 degrees one way, as glTF encodes
    // it: toward rising u (red), or up the image (green).
    const auto kLeaning = [](std::byte red, std::byte green) {
        texture::Texture leaning{.format = texture::Format::Rgba8};
        leaning.levels.push_back({.width = 1, .height = 1, .bytes = {red, green, std::byte{219}, std::byte{255}}});
        return std::make_shared<const texture::Texture>(std::move(leaning));
    };
    const auto kRight = kLeaning(std::byte{218}, std::byte{128});
    const auto kUp = kLeaning(std::byte{128}, std::byte{218});
    std::shared_ptr<const texture::Texture> given;
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0x77 ? given : nullptr;
    };
    // A rough white box facing the eye, lit by the sun alone from a side
    // at 45 degrees; the middle of its face read.
    material::Material rough;
    rough.surface.baseColor = {1, 1, 1};
    rough.surface.specularRoughness = 1;
    const auto kLit = [&](std::array<float, 3> toSun, bool bent) {
        SceneFrame frame = looking();
        frame.shadows.count = 0;
        frame.lights.sky = {0, 0, 0};
        frame.lights.ground = {0, 0, 0};
        frame.lights.toSun = toSun;
        SceneDraw shown = box(4, 1.5F, {1, 1, 1, 1});
        shown.material = 1;
        frame.draws = {shown};
        material::Material surface = rough;
        if (bent) {
            surface.textures.normal.id = 0x77;
        }
        frame.materials = {render_scene::noMaterial(), render_scene::sceneBlobOf(material::blobOf(surface))};
        frame.textures = {{}, {.normal = {.id = bent ? 0x77ULL : 0ULL}}};
        const auto kPixels = drawn(**framer, **made, frame, kMeshes, kTextures);
        RAWFRAME_EXPECT(kPixels.has_value());
        return kPixels.has_value() ? at(*kPixels, 32, 32)[0] : -1;
    };
    const float kSlant = std::sqrt(0.5F);
    const int kFlatRight = kLit({kSlant, 0, kSlant}, false);
    const int kFlatLeft = kLit({-kSlant, 0, kSlant}, false);
    given = kRight;
    const int kBentTowardRight = kLit({kSlant, 0, kSlant}, true);
    const int kBentAwayLeft = kLit({-kSlant, 0, kSlant}, true);
    given = kUp;
    const int kBentTowardAbove = kLit({0, kSlant, kSlant}, true);
    const int kBentAwayBelow = kLit({0, -kSlant, kSlant}, true);
    std::printf("flat %d right, %d left; leaning right: sun right %d, left %d; leaning up: sun above %d, below %d\n",
                kFlatRight,
                kFlatLeft,
                kBentTowardRight,
                kBentAwayLeft,
                kBentTowardAbove,
                kBentAwayBelow);
    RAWFRAME_EXPECT(std::abs(kFlatRight - kFlatLeft) <= 2 && kBentTowardRight > kFlatRight + 10 &&
                    kBentAwayLeft + 60 < kFlatLeft && kBentTowardAbove > kFlatRight + 10 &&
                    kBentAwayBelow + 60 < kFlatLeft);
}
