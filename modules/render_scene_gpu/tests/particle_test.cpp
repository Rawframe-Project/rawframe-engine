// Particles on lavapipe: a frame's particles are drawn where they are, in
// their colors, and those a frame does not hold are not; a streak is drawn
// back through where drag let its particle come from; one behind a model is
// hidden; an emitting material with no opacity adds its light over what is
// behind; a ribbon is drawn across its points, its width about them; and
// light that adds up past what the scene's target holds is drawn white, not
// black.

#include "fixture.h"
#include "rawframe/material/material.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// An unlit red material, or one that only emits green light.
render_scene::MaterialBlob red() {
    material::Material made{.shading = material::Shading::Unlit};
    made.surface.baseColor = {1, 0, 0};
    return render_scene::sceneBlobOf(material::blobOf(made));
}

render_scene::MaterialBlob glowing() {
    material::Material made;
    made.surface.geometryOpacity = 0;
    made.surface.emissionColor = {0, 1, 0};
    // About one, times the exposure at EV 15.
    made.surface.emissionLuminance = 20000;
    return render_scene::sceneBlobOf(material::blobOf(made));
}

/// A white particle of the first material five meters ahead, `right` of the
/// middle, `size` across.
SceneFrame seen(render_scene::MaterialBlob material, float right, float size) {
    SceneFrame made = looking();
    made.tonemapper = render_scene::Tonemapper::Linear;
    made.materials = {material};
    made.textures = {render_scene::SceneTextures{}};
    made.particles.records = {particles::ParticleRecord{.place = {right, 0, -5}, .size = size}};
    made.particles.emitters = {particles::EmitterDraw{.first = 0, .count = 1, .lifetime = 2}};
    return made;
}

/// The view with no particles.
SceneFrame empty(render_scene::MaterialBlob material) {
    SceneFrame made = seen(material, 0, 1);
    made.particles = {};
    return made;
}

} // namespace

RAWFRAME_TEST(ParticlesAreDrawnWhereTheyAre) {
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
    const auto kSky = drawn(**framer, **made, empty(red()), kMeshes);
    RAWFRAME_EXPECT(kSky.has_value());
    if (!kSky.has_value()) {
        return;
    }
    const auto kBlue = at(*kSky, 32, 32);
    std::printf("sky: %d %d %d\n", kBlue[0], kBlue[1], kBlue[2]);

    // Red in the middle, the sky beside it.
    const auto kMiddle =
        drawnWith(**framer, **made, seen(red(), 0, 1), kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
    RAWFRAME_EXPECT(kMiddle.has_value() && (*made)->statistics().particlesDrawn >= 1);
    if (kMiddle.has_value()) {
        const auto kThere = at(*kMiddle, 32, 32);
        std::printf("middle: %d %d %d, beside %d\n", kThere[0], kThere[1], kThere[2], at(*kMiddle, 50, 32)[0]);
        RAWFRAME_EXPECT(kThere[0] == 255 && kThere[1] == 0 && kThere[2] == 0);
        RAWFRAME_EXPECT(at(*kMiddle, 50, 32) == at(*kSky, 50, 32));
    }
    // Two emitters' particles, the second's 1.26 meters right: eight
    // pixels at five meters ahead (a quarter turn high over 64 pixels).
    // An emitter naming particles the frame does not hold draws none.
    SceneFrame two = seen(red(), -1.26F, 0.6F);
    two.particles.records.push_back(particles::ParticleRecord{.place = {1.26F, 0, -5}, .size = 0.6F});
    two.particles.emitters.push_back(particles::EmitterDraw{.first = 1, .count = 1});
    two.particles.emitters.push_back(particles::EmitterDraw{.first = 1, .count = 5});
    const std::uint64_t kBefore = (*made)->statistics().particlesDrawn;
    const auto kTwo = drawn(**framer, **made, two, kMeshes);
    RAWFRAME_EXPECT(kTwo.has_value() && ((*made)->statistics().particlesDrawn - kBefore) % 2 == 0);
    if (kTwo.has_value()) {
        RAWFRAME_EXPECT(at(*kTwo, 24, 31)[0] == 255 && at(*kTwo, 40, 31)[0] == 255);
        RAWFRAME_EXPECT(at(*kTwo, 32, 31) == at(*kSky, 32, 31));
    }

    // Behind a grey box between it and the eye: hidden.
    SceneFrame hidden = seen(red(), 0, 1);
    hidden.draws = {box(3, 0.5F, {0.5F, 0.5F, 0.5F, 1})};
    const auto kHidden = drawn(**framer, **made, hidden, kMeshes);
    hidden.particles = {};
    const auto kBox = drawn(**framer, **made, hidden, kMeshes);
    RAWFRAME_EXPECT(kHidden.has_value() && kBox.has_value());
    if (kHidden.has_value() && kBox.has_value()) {
        RAWFRAME_EXPECT(at(*kHidden, 32, 32) == at(*kBox, 32, 32));
    }

    // Emitting with no opacity: its green added over the sky, the sky's
    // red and blue kept.
    const auto kGlow = drawn(**framer, **made, seen(glowing(), 0, 1), kMeshes);
    RAWFRAME_EXPECT(kGlow.has_value());
    if (kGlow.has_value()) {
        const auto kAdded = at(*kGlow, 32, 32);
        std::printf("glow: %d %d %d\n", kAdded[0], kAdded[1], kAdded[2]);
        RAWFRAME_EXPECT(kAdded[1] > kBlue[1] + 40 && std::abs(kAdded[0] - kBlue[0]) <= 2 &&
                        std::abs(kAdded[2] - kBlue[2]) <= 2);
    }
}

RAWFRAME_TEST(AStreakGoesBackAsDragLetItsParticleCome) {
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
    const auto kSky = drawn(**framer, **made, empty(red()), kMeshes);
    // Two meters right of the middle, going right, slowed to a third by a
    // drag of one over its second: at 1.1 meters a second now, it came
    // 1.89 meters. A streak of the whole second starts by the middle; one
    // whose particle is half as old, halfway through a life half as long,
    // goes no farther back than its birth: 0.71 meters.
    SceneFrame streaked = seen(red(), 2, 1.5F);
    streaked.particles.records[0].velocity = {1.1F, 0, 0};
    streaked.particles.records[0].through = 0.5F;
    streaked.particles.emitters[0].streak = 1;
    streaked.particles.emitters[0].drag = 1;
    // The first, once its pipeline is made.
    const auto kLong =
        drawnWith(**framer, **made, streaked, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
    streaked.particles.emitters[0].lifetime = 1;
    const auto kShort = drawn(**framer, **made, streaked, kMeshes);
    RAWFRAME_EXPECT(kSky.has_value() && kLong.has_value() && kShort.has_value());
    if (kSky.has_value() && kLong.has_value() && kShort.has_value()) {
        // 0.8 meters right, past the short one's end; and behind both.
        std::printf(
            "streak: long %d, short %d, sky %d\n", at(*kLong, 37, 31)[0], at(*kShort, 37, 31)[0], at(*kSky, 37, 31)[0]);
        RAWFRAME_EXPECT(at(*kLong, 37, 31)[0] > at(*kSky, 37, 31)[0] + 40);
        RAWFRAME_EXPECT(at(*kShort, 37, 31) == at(*kSky, 37, 31) && at(*kLong, 28, 31) == at(*kSky, 28, 31));
        RAWFRAME_EXPECT(at(*kShort, 43, 31)[0] > at(*kSky, 43, 31)[0] + 40);
    }
}

RAWFRAME_TEST(ARibbonIsDrawnAcrossItsPoints) {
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
    const auto kSky = drawn(**framer, **made, empty(red()), kMeshes);
    // Across the view five meters ahead, bending down at its right, red
    // and a meter wide: three pixels either side of its line, joined where
    // it bends.
    SceneFrame crossing = empty(red());
    crossing.particles.ribbonPoints = {
        {.place = {-3, 0, -5}, .width = 1}, {.place = {0, 0, -5}, .width = 1}, {.place = {3, -1, -5}, .width = 1}};
    crossing.particles.ribbons = {{.material = 0, .first = 0, .count = 3}};
    const auto kCrossed =
        drawnWith(**framer, **made, crossing, kMeshes, &render_scene_gpu::RendererStatistics::ribbonsDrawn);
    RAWFRAME_EXPECT(kSky.has_value() && kCrossed.has_value());
    if (kSky.has_value() && kCrossed.has_value()) {
        const auto kMiddle = at(*kCrossed, 32, 31);
        std::printf("ribbon: middle %d %d %d, left %d, above %d, right below %d\n",
                    kMiddle[0],
                    kMiddle[1],
                    kMiddle[2],
                    at(*kCrossed, 16, 31)[0],
                    at(*kCrossed, 32, 20)[0],
                    at(*kCrossed, 40, 34)[0]);
        // Within a step of red: Metal on Apple's GPU rounds green to 1.
        RAWFRAME_EXPECT(kMiddle[0] == 255 && kMiddle[1] <= 1 && kMiddle[2] <= 1);
        RAWFRAME_EXPECT(at(*kCrossed, 16, 31)[0] == 255 && at(*kCrossed, 40, 34)[0] == 255);
        RAWFRAME_EXPECT(at(*kCrossed, 32, 20) == at(*kSky, 32, 20));
    }
}

RAWFRAME_TEST(ALineIsDrawnInItsOwnColor) {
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
    // A line across the view five meters ahead, green, on the
    // material after the frame's one, which the renderer makes: its color
    // stands as it is.
    SceneFrame lined = empty(red());
    lined.particles.ribbonPoints = {{.place = {-3, 0, -5}, .width = 0.5F, .color = {0, 1, 0, 1}},
                                    {.place = {3, 0, -5}, .width = 0.5F, .color = {0, 1, 0, 1}, .along = 1}};
    lined.particles.ribbons = {{.material = 1, .first = 0, .count = 2}};
    const auto kLined =
        drawnWith(**framer, **made, lined, kMeshes, &render_scene_gpu::RendererStatistics::ribbonsDrawn);
    RAWFRAME_EXPECT(kLined.has_value());
    if (kLined.has_value()) {
        const auto kMiddle = at(*kLined, 32, 31);
        std::printf("line: middle %d %d %d\n", kMiddle[0], kMiddle[1], kMiddle[2]);
        RAWFRAME_EXPECT(kMiddle[0] <= 1 && kMiddle[1] == 255 && kMiddle[2] <= 1);
    }
    // Behind a grey box between it and the eye: hidden on the first of
    // the lines' materials, and drawn over the box on the second.
    lined.draws = {box(3, 0.5F, {0.5F, 0.5F, 0.5F, 1})};
    const auto kHidden = drawn(**framer, **made, lined, kMeshes);
    lined.particles.ribbons[0].material = 2;
    const auto kOver = drawn(**framer, **made, lined, kMeshes);
    lined.particles.ribbons.clear();
    const auto kBox = drawn(**framer, **made, lined, kMeshes);
    RAWFRAME_EXPECT(kHidden.has_value() && kOver.has_value() && kBox.has_value());
    if (kHidden.has_value() && kOver.has_value() && kBox.has_value()) {
        const auto kOverMiddle = at(*kOver, 32, 31);
        std::printf("line over a box: %d %d %d\n", kOverMiddle[0], kOverMiddle[1], kOverMiddle[2]);
        RAWFRAME_EXPECT(at(*kHidden, 32, 31) == at(*kBox, 32, 31));
        RAWFRAME_EXPECT(kOverMiddle[0] <= 1 && kOverMiddle[1] == 255 && kOverMiddle[2] <= 1);
    }
}

RAWFRAME_TEST(LightAddedPastWhatTheTargetHoldsIsWhite) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto framer = render::Framer::create(*kDevice);
    RAWFRAME_EXPECT(framer.has_value());
    if (!framer.has_value()) {
        return;
    }
    const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    // Ten particles over one another, each at the most the target holds, so
    // their sum is past it; without the temporal pass, which bounds what it
    // writes. By each tonemapper, and through each pass that reads the
    // light before it.
    material::Material bright;
    bright.surface.geometryOpacity = 0;
    bright.surface.emissionColor = {1, 1, 1};
    bright.surface.emissionLuminance = 1e12F;
    const render_scene::MaterialBlob kBright = render_scene::sceneBlobOf(material::blobOf(bright));
    using render_scene::Tonemapper;
    for (const Tonemapper kTonemapper :
         {Tonemapper::Agx, Tonemapper::PbrNeutral, Tonemapper::Linear, Tonemapper::Aces}) {
        for (const int kPass : {0, 1, 2}) {
            auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
            RAWFRAME_EXPECT(made.has_value());
            if (!made.has_value()) {
                return;
            }
            SceneFrame frame = seen(kBright, 0, 100);
            frame.particles.records.resize(10, frame.particles.records[0]);
            frame.particles.emitters[0].count = 10;
            frame.tonemapper = kTonemapper;
            frame.shadows.count = 0;
            if (kPass == 1) {
                frame.depthOfField = {.enabled = true, .focus = 2, .aperture = 0.5F};
            }
            // The sky turns past the eye, so every texel blurs.
            if (kPass == 2) {
                frame.motionBlur = {.enabled = true, .shutter = 1};
                frame.temporal.previousViewProjection[12] += 0.2F;
            }
            const auto kBorn =
                drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::emittersDrawn);
            RAWFRAME_EXPECT(kBorn.has_value());
            // Drawn again once the pass's pipelines are there.
            const std::array kCounted = {&render_scene_gpu::RendererStatistics::frames,
                                         &render_scene_gpu::RendererStatistics::framesFocused,
                                         &render_scene_gpu::RendererStatistics::framesMotionBlurred};
            const auto pixels =
                drawnWith(**framer, **made, frame, kMeshes, kCounted.at(static_cast<std::size_t>(kPass)));
            RAWFRAME_EXPECT(pixels.has_value());
            if (!pixels.has_value()) {
                return;
            }
            int black = 0;
            for (std::uint32_t y = 0; y < kSide; ++y) {
                for (std::uint32_t x = 0; x < kSide; ++x) {
                    const std::array<int, 3> kAt = at(*pixels, x, y);
                    black += kAt[0] + kAt[1] + kAt[2] < 6 ? 1 : 0;
                }
            }
            const std::array<int, 3> kMiddle = at(*pixels, kSide / 2, kSide / 2);
            std::printf("tonemapper %d, pass %d: %d %d %d, %d black\n",
                        static_cast<int>(kTonemapper),
                        kPass,
                        kMiddle[0],
                        kMiddle[1],
                        kMiddle[2],
                        black);
            RAWFRAME_EXPECT(kMiddle[0] > 240 && kMiddle[1] > 240 && kMiddle[2] > 240 && black == 0);
        }
    }
}
