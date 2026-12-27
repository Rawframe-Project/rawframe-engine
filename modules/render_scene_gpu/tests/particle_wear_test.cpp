// Particles that wear away: their noise, written once by the first frame that asks
// and is submitted; and how softly one of them ends.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;

namespace {

/// One that fails once all before it are recorded.
struct Failing final : render::FrameRecorder {
    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
    }
    result::Status declare(render::Frame& /*frame*/) override {
        return {};
    }
    result::Status record(render::Frame& /*frame*/) override {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::Unavailable,
                                                           render::kRenderDomain,
                                                           render::code(render::RenderError::Device),
                                                           "it fails to record")
                                                  .error()};
    }
    void ended(bool /*submitted*/) noexcept override {
    }
};

} // namespace

RAWFRAME_TEST(AWornParticleTearsAfterFramesThatFailed) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    material::Material red{.shading = material::Shading::Unlit};
    red.surface.baseColor = {1, 0, 0};
    render_scene::SceneFrame frame = looking();
    frame.materials = {render_scene::sceneBlobOf(material::blobOf(red))};
    frame.textures = {render_scene::SceneTextures{}};
    frame.particles.records = {particles::ParticleRecord{.place = {0, 0, -5}, .size = 8, .through = 0.5F}};
    frame.particles.emitters = {particles::EmitterDraw{
        .first = 0,
        .count = 1,
        .lifetime = 2,
        .wear = particles::WearDraw{.wear = {.from = 0, .to = 1, .after = 0, .scale = 1}, .across = 4}}};
    // The noise it is torn by is written once, by the first frame that asks: first
    // by one of a renderer whose first frames fail, so no other's lies in its memory
    // yet, then by one of another that loses none.
    std::array<std::optional<std::vector<std::byte>>, 2> pictures;
    for (const bool kFails : {true, false}) {
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
        auto framer = render::Framer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value() && framer.has_value());
        if (!made.has_value() || !framer.has_value()) {
            return;
        }
        Failing failing;
        const std::array<render::FrameRecorder*, 2> kRecorders = {made->get(), &failing};
        // Once more after its pipelines are made, for that one draws it.
        for (int attempt = 0, last = 0; kFails && attempt < 1000 && last < 2; ++attempt) {
            last += attempt > 0 && kDevice->pipelinesOpen() == 0 ? 1 : 0;
            (*made)->prepare(&frame, kMeshes, {});
            RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value());
            RAWFRAME_EXPECT(!(*framer)->make(kRecorders, {.width = kSide, .height = kSide}).has_value());
        }
        pictures.at(kFails ? 1 : 0) = drawnWhole(**framer, **made, frame, kMeshes);
    }
    RAWFRAME_EXPECT(pictures[0].has_value() && pictures[0] == pictures[1]);
}

RAWFRAME_TEST(APuffEndsSoftlyAtItsTexturesOutline) {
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
    // A band that ends halfway to the puff's rim, to either side, and its smaller
    // pictures.
    texture::Texture band{.format = texture::Format::Rgba8};
    for (std::uint32_t wide = 256; wide > 0; wide /= 2) {
        texture::Level level{.width = wide, .height = wide};
        for (std::uint32_t at = 0; at < wide * wide; ++at) {
            const float kFrom = static_cast<float>(at % wide) / static_cast<float>(wide);
            const float kTo = kFrom + (1.0F / static_cast<float>(wide));
            const float kHeld = std::max(std::min(kTo, 0.75F) - std::max(kFrom, 0.25F), 0.0F) / (kTo - kFrom);
            level.bytes.insert(level.bytes.end(), 3, std::byte{255});
            level.bytes.push_back(static_cast<std::byte>((kHeld * 255) + 0.5F));
        }
        band.levels.push_back(std::move(level));
    }
    const auto kBand = std::make_shared<const texture::Texture>(std::move(band));
    const render_scene_gpu::TextureSource kTextures = [&](std::uint64_t id) {
        return id == 0xb2 ? kBand : nullptr;
    };
    material::Material white{.shading = material::Shading::Unlit};
    white.surface.baseColor = {1, 1, 1};
    white.textures.base.id = 0xb2;
    white.textures.opacity = true;
    render_scene::SceneFrame frame = looking();
    frame.tonemapper = render_scene::Tonemapper::Linear;
    frame.materials = {render_scene::sceneBlobOf(material::blobOf(white))};
    frame.textures = {render_scene::SceneTextures{}};
    frame.textures[0].base.id = 0xb2;
    const auto kSky = drawnWhole(**framer, **made, frame, kMeshes, kTextures);
    frame.particles.records = {particles::ParticleRecord{.place = {0, 0, -5}, .size = 8, .through = 0.5F}};
    frame.particles.emitters = {particles::EmitterDraw{
        .first = 0,
        .count = 1,
        .lifetime = 2,
        .wear = particles::WearDraw{.wear = {.from = 0.01F, .to = 0.01F, .after = 0, .scale = 1}, .across = 4}}};
    const auto kPuff = drawnWhole(**framer, **made, frame, kMeshes, kTextures);
    RAWFRAME_EXPECT(kSky.has_value() && kPuff.has_value());
    if (!kSky.has_value() || !kPuff.has_value()) {
        return;
    }
    // From its middle outward, how far it hides a tenth to nine tenths of the sky.
    const auto kHides = [&](std::uint32_t x) {
        const auto kWhole = static_cast<float>(at(*kPuff, 32, 32)[0] - at(*kSky, 32, 32)[0]);
        return static_cast<float>(at(*kPuff, x, 32)[0] - at(*kSky, x, 32)[0]) / kWhole;
    };
    const auto kWhere = [&](float share) {
        std::uint32_t x = 33;
        while (x < kSide - 1 && kHides(x) > share) {
            ++x;
        }
        const float kBefore = kHides(x - 1);
        return static_cast<float>(x - 1) + ((kBefore - share) / std::max(kBefore - kHides(x), 1e-3F));
    };
    // Its radius on the picture.
    const float kRadius = 4 * frame.projection[0] / 5 * (kSide / 2.0F);
    const float kWide = (kWhere(0.1F) - kWhere(0.9F)) / kRadius;
    std::printf("of a radius of %.1f pixels, it ends over %.3f\n", kRadius, kWide);
    RAWFRAME_EXPECT(kWide > 0.05F);
}
