// The noise that wears particles away, written once: by the first frame that asks
// and is submitted.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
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
