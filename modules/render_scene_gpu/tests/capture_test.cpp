// A frame's light read back: a glowing box reads as its emission in
// candela per square meter, whatever the exposure it was drawn at, and the
// unlit sky around it as nought; a capture is given once, and one larger than
// is read back at once, or lost with the device, is refused once.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <maul-rhi/device.h>
#include <utility>

using namespace rawframe;
using namespace rawframe::scene_fixture;

RAWFRAME_TEST(AFramesLightIsReadBackInPhysicalUnits) {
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
    // A black box glowing 1000, 500, and 250 nits, four meters ahead, in
    // no other light.
    render_scene::MaterialBlob glowing = render_scene::noMaterial();
    glowing[0] = 0;
    glowing[1] = 0;
    glowing[2] = 0;
    // The last ten times past what a target holds, which keeps its color.
    constexpr float kMost = 65504 * 1.2F * 16384;
    for (const auto& [kExposure, kGlows] :
         {std::pair{9.0F, 1000.0F}, std::pair{14.0F, 1000.0F}, std::pair{14.0F, 10 * kMost}}) {
        glowing[8] = kGlows;
        glowing[9] = kGlows / 2;
        glowing[10] = kGlows / 4;
        const float kSeen = std::min(kGlows, kMost);
        render_scene::SceneFrame frame = looking();
        frame.exposure = kExposure;
        frame.shadows.count = 0;
        frame.lights.sun = {0, 0, 0};
        frame.lights.sky = {0, 0, 0};
        frame.lights.ground = {0, 0, 0};
        render_scene::SceneDraw glow = box(4, 1.5F, {1, 1, 1, 1});
        glow.material = 1;
        frame.materials = {render_scene::noMaterial(), glowing};
        frame.draws = {glow};
        (*made)->capture();
        RAWFRAME_EXPECT(drawn(**framer, **made, frame, kMeshes).has_value());
        const auto kLight = (*made)->captured().value_or(std::nullopt);
        RAWFRAME_EXPECT(kLight.has_value() && kLight->width == kSide && kLight->height == kSide &&
                        kLight->light.size() == std::size_t{kSide} * kSide * 3);
        if (!kLight.has_value() || kLight->light.size() != std::size_t{kSide} * kSide * 3) {
            return;
        }
        const std::size_t kCenter = ((std::size_t{kSide} / 2 * kSide) + (kSide / 2)) * 3;
        std::printf("EV %.0f: center %.1f %.1f %.1f, corner %.3f\n",
                    kExposure,
                    kLight->light[kCenter],
                    kLight->light[kCenter + 1],
                    kLight->light[kCenter + 2],
                    kLight->light[0]);
        RAWFRAME_EXPECT(std::abs((kLight->light[kCenter] / kSeen) - 1) < 0.01F &&
                        std::abs((kLight->light[kCenter + 1] / kSeen) - 0.5F) < 0.005F &&
                        std::abs((kLight->light[kCenter + 2] / kSeen) - 0.25F) < 0.0025F && kLight->light[0] < 0.01F);
        // The box's near side, and nothing beside it.
        RAWFRAME_EXPECT(kLight->ahead.size() * 3 == kLight->light.size() &&
                        std::abs(kLight->ahead[kCenter / 3] - 2.5F) < 0.01F && std::isinf(kLight->ahead[0]));
        const auto kAgain = (*made)->captured();
        RAWFRAME_EXPECT(kAgain.has_value() && !kAgain->has_value());
    }
    // One larger than is read back at once is refused, once, and the next
    // is read as ever.
    for (const std::uint32_t kWide : {1500U, kSide}) {
        (*made)->capture();
        RAWFRAME_EXPECT(drawn(**framer, **made, looking(), kMeshes, {}, kWide).has_value());
        const auto kLight = (*made)->captured();
        RAWFRAME_EXPECT(kLight.has_value() == (kWide == kSide) &&
                        kLight.value_or(std::nullopt).has_value() == (kWide == kSide));
        const auto kAgain = (*made)->captured();
        RAWFRAME_EXPECT(kAgain.has_value() && !kAgain->has_value());
    }
}

// A device lost with the frame still on it answers the capture with an
// error, once, and no later call waits for it.
RAWFRAME_TEST(ALightLostWithTheDeviceIsRefusedOnce) {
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
    const render_scene::SceneFrame kFrame = looking();
    RAWFRAME_EXPECT(drawn(**framer, **made, kFrame, kMeshes).has_value());
    (*made)->capture();
    (*made)->prepare(&kFrame, kMeshes, {});
    const std::array<render::FrameRecorder*, 2> kRecorders = {made->get(), &(*made)->ahead()};
    RAWFRAME_EXPECT((*framer)->make(kRecorders, {.width = kSide, .height = kSide, .readBack = true}).has_value());
    RAWFRAME_EXPECT(mrhiDevice_SimulateLoss(kDevice->native()) == mrhi_success);
    RAWFRAME_EXPECT(!(*made)->captured().has_value());
    const auto kAgain = (*made)->captured();
    RAWFRAME_EXPECT(kAgain.has_value() && !kAgain->has_value());
}
