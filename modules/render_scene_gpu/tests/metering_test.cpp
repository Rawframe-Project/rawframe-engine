// Centered metering on lavapipe: a sunlit white box in the middle
// of a dim sky. Every pixel counted alike, the box's few bright ones fall
// in the brightest tenth left out and the sky sets the exposure; with the
// middle counting more, the box does, and the sky shows darker. A frame that
// is dropped leaves the exposure it had, and the picture kept of the frames
// before.

#include "fixture.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/test/test.h"

#include <array>
#include <cmath>
#include <cstdio>

using namespace rawframe;
using namespace rawframe::scene_fixture;
using render_scene::SceneFrame;

namespace {

/// Joins a frame and lets it fail.
class Fails final : public render::FrameRecorder {
public:
    void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
    }
    result::Status declare(render::Frame& /*frame*/) override {
        return {};
    }
    result::Status record(render::Frame& /*frame*/) override {
        return std::unexpected<result::Error>{
            result::fail(result::ErrorClass::Unavailable, render::kRenderDomain, result::ErrorCode{1}, "no room")
                .error()};
    }
    void ended(bool /*submitted*/) noexcept override {
    }
};

} // namespace

RAWFRAME_TEST(CenteredMeteringCountsTheMiddleMore) {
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
    SceneFrame frame = looking();
    frame.lights.sun = {100000, 100000, 100000};
    frame.lights.toSun = {0, 0, 1};
    frame.lights.ground = {0, 0, 0};
    frame.lights.sky = {50, 50, 50};
    frame.shadows.count = 0;
    frame.dither = false;
    frame.draws = {box(4, 1, {1, 1, 1, 1})};
    // The sky's corner as drawn with the exposure the first frame measured.
    const auto kCorner = [&](float centered) {
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value());
        if (!made.has_value()) {
            return -1;
        }
        frame.metering = {.enabled = true,
                          .settings = {.minimum = 0,
                                       .maximum = 20,
                                       .brighten = 10,
                                       .darken = 10,
                                       .compensation = 0,
                                       .low = 0.1F,
                                       .high = 0.9F,
                                       .centered = centered},
                          .elapsed = 0,
                          .snap = true};
        static_cast<void>(drawn(**framer, **made, frame, kMeshes));
        frame.metering.snap = false;
        frame.temporal.enabled = frame.temporal.history = true;
        const auto kPixels =
            drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::historyReused);
        RAWFRAME_EXPECT(kPixels.has_value());
        const int kShown = kPixels.has_value() ? at(*kPixels, 2, 2)[0] : -1;
        Fails fails;
        (*made)->prepare(&frame, kMeshes);
        RAWFRAME_EXPECT(!(*framer)
                             ->make(std::array<render::FrameRecorder*, 3>{made->get(), &(*made)->ahead(), &fails},
                                    {.width = kSide, .height = kSide})
                             .has_value());
        const std::uint64_t kReused = (*made)->statistics().historyReused;
        const auto kAfter = drawn(**framer, **made, frame, kMeshes);
        RAWFRAME_EXPECT(kAfter.has_value() && std::abs(at(*kAfter, 2, 2)[0] - kShown) <= 1 &&
                        (*made)->statistics().historyReused == kReused + 1);
        frame.temporal.enabled = false;
        return kShown;
    };
    const int kEvenly = kCorner(0);
    const int kCentered = kCorner(1);
    std::printf("the sky's corner: every pixel alike %d, the middle counting more %d\n", kEvenly, kCentered);
    RAWFRAME_EXPECT(kEvenly > 60 && kCentered + 20 < kEvenly);
}

RAWFRAME_TEST(ADarkSceneTakesTheCompensationOfTheDark) {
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
    // The linear light of a picture filled by a wall that meters at `ev`.
    const auto kShown =
        [&](float ev, float dark, float bright, float darkCompensation, bool flat = false, float more = 0) {
            auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
            RAWFRAME_EXPECT(made.has_value());
            if (!made.has_value()) {
                return -1.0F;
            }
            SceneFrame frame = looking();
            frame.shadows.count = 0;
            frame.lights.sun = frame.lights.sky = frame.lights.ground = {0, 0, 0};
            frame.tonemapper = render_scene::Tonemapper::Linear;
            frame.dither = false;
            render_scene::MaterialBlob lit = render_scene::noMaterial();
            lit[0] = lit[1] = lit[2] = 0;
            lit[8] = lit[9] = lit[10] = std::exp2(ev) / 8;
            frame.materials.push_back(lit);
            frame.draws = {box(40, 30, {1, 1, 1, 1})};
            frame.draws[0].material = static_cast<std::uint32_t>(frame.materials.size()) - 1;
            frame.metering = {.enabled = true,
                              .settings = {.minimum = -4,
                                           .maximum = 20,
                                           .brighten = 10,
                                           .darken = 10,
                                           .compensation = more,
                                           .low = 0,
                                           .high = 1,
                                           .dark = dark,
                                           .bright = bright,
                                           .darkCompensation = darkCompensation,
                                           .flat = flat},
                              .elapsed = 0,
                              .snap = true};
            static_cast<void>(drawn(**framer, **made, frame, kMeshes));
            frame.metering.snap = false;
            const auto kPixels = drawn(**framer, **made, frame, kMeshes);
            RAWFRAME_EXPECT(kPixels.has_value());
            const float kCode = kPixels.has_value() ? static_cast<float>(at(*kPixels, 8, 8)[0]) / 255 : 0;
            return std::pow((kCode + 0.055F) / 1.055F, 2.4F);
        };
    // A stop darker at EV 4 and under, as it was from EV 8, half a stop
    // between. Flat, and with the two ends out of order, there is the one.
    const float kPlain = kShown(2, 8, 4, -1, true);
    const std::array<float, 3> kDusk = {kShown(2, 4, 8, -1), kShown(6, 4, 8, -1), kShown(12, 4, 8, -1)};
    std::printf("a wall by a meter: %.4f; a stop less in the dark: %.4f at EV 2, %.4f at 6, %.4f at 12\n",
                static_cast<double>(kPlain),
                static_cast<double>(kDusk[0]),
                static_cast<double>(kDusk[1]),
                static_cast<double>(kDusk[2]));
    // Middle grey by a meter is an eighth over 1.2; the histogram's bins are a
    // quarter of an EV wide.
    RAWFRAME_EXPECT(std::abs((kPlain * 9.6F) - 1) < 0.1F && std::abs((kDusk[0] / kPlain) - 0.5F) < 0.04F &&
                    std::abs((kDusk[1] / kPlain) - 0.7071F) < 0.08F && std::abs((kDusk[2] / kPlain) - 1) < 0.1F);
    // Each hour has its own, in stops from the meter's gray: a noon, a lit room by
    // night, a dusk and a night. What a game asks for comes on top, and flat has none.
    for (const auto& [kEv, kStops] : {std::pair{15.0F, 1.5F}, {6.25F, 0.63F}, {3.0F, -0.57F}, {-1.0F, -2.47F}}) {
        const float kHour = std::log2(kShown(kEv, 0, 0, 0) * 9.6F);
        const float kMore = std::log2(kShown(kEv, 0, 0, 0, false, 0.5F) * 9.6F);
        const float kGray = std::log2(kShown(kEv, 0, 0, 0, true) * 9.6F);
        std::printf("EV %.2f: %.2f stops, %.2f with half a one asked for, flat %.2f\n", kEv, kHour, kMore, kGray);
        RAWFRAME_EXPECT(std::abs(kHour - kStops) < 0.25F && std::abs(kMore - kHour - 0.5F) < 0.1F &&
                        std::abs(kGray) < 0.15F);
    }
}

RAWFRAME_TEST(ADimRoomAndItsWindowShowTogether) {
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
    // A wall that fills the picture and a window before it, each so many
    // stops over middle grey, as the picture's linear light.
    const auto kShown = [&](float wall, float window, bool local, bool glow = false) {
        SceneFrame frame = looking();
        frame.shadows.count = 0;
        frame.lights.sun = frame.lights.sky = frame.lights.ground = {0, 0, 0};
        frame.tonemapper = render_scene::Tonemapper::Linear;
        frame.localExposure = {.enabled = local, .shadows = 0.6F, .highlights = 0.7F};
        frame.bloom = {.enabled = glow, .intensity = 0.5F, .threshold = 0.5F};
        for (const float kStops : {wall, window}) {
            render_scene::MaterialBlob lit = render_scene::noMaterial();
            lit[0] = lit[1] = lit[2] = 0;
            lit[8] = lit[9] = lit[10] = 0.18F * std::exp2(kStops) * 1.2F * std::exp2(15.0F);
            frame.materials.push_back(lit);
        }
        frame.draws = {box(40, 30, {1, 1, 1, 1}), box(4, 0.6F, {1, 1, 1, 1})};
        frame.draws[0].material = static_cast<std::uint32_t>(frame.materials.size()) - 2;
        frame.draws[1].material = static_cast<std::uint32_t>(frame.materials.size()) - 1;
        // Once each effect it asks is there.
        auto pixels = drawn(**framer, **made, frame, kMeshes);
        if (glow) {
            pixels = drawnWith(**framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesBloomed);
        }
        if (local) {
            pixels = drawnWith(
                **framer, **made, frame, kMeshes, &render_scene_gpu::RendererStatistics::framesLocallyExposed);
        }
        RAWFRAME_EXPECT(pixels.has_value());
        std::array<float, 3> light{};
        // The window, the wall a few texels beside it, and the wall's corner.
        for (std::size_t each = 0; pixels.has_value() && each < light.size(); ++each) {
            light.at(each) =
                lightAt(*pixels, kSide / 2 + std::array<std::uint32_t, 3>{0, 9, 29}.at(each), kSide / 2)[1];
        }
        std::printf("a wall at %.1f and a window at %.1f stops%s%s: %.4f, %.4f beside it, %.4f far off\n",
                    static_cast<double>(wall),
                    static_cast<double>(window),
                    local ? ", each place exposed" : "",
                    glow ? ", with its glow" : "",
                    static_cast<double>(light[0]),
                    static_cast<double>(light[1]),
                    static_cast<double>(light[2]));
        return light;
    };
    const std::array<float, 3> kPlain = kShown(-5, 2.7F, false);
    const std::array<float, 3> kLocal = kShown(-5, 2.7F, true);
    // The window is 0.89 on an RTX 5080.
    RAWFRAME_EXPECT(kPlain[0] > 0.99F && kLocal[0] < 0.92F && kLocal[2] > 4 * kPlain[2]);
    // No dark rim round the window, and no light one.
    RAWFRAME_EXPECT(std::abs(kLocal[1] - kLocal[2]) < 0.25F * kLocal[2]);
    // The window's glow on the wall is no stronger for the lifted wall.
    const float kGlow = kShown(-5, 2.7F, false, true)[1] - kPlain[1];
    const float kLiftedGlow = kShown(-5, 2.7F, true, true)[1] - kLocal[1];
    RAWFRAME_EXPECT(kGlow > 0.005F && std::abs(kLiftedGlow - kGlow) < 0.2F * kGlow);
    // A small difference keeps its contrast at every brightness, that of the
    // pictures the filter takes and those between two: a wall's grain does not
    // come and go in rings as a lamp's light falls off.
    for (const float kWall : {1.25F, 1.85F, 2.45F, 3.05F}) {
        const std::array<float, 3> kGrain = kShown(kWall, kWall + 0.3F, true);
        const float kKept = std::log2(kGrain[0] / kGrain[2]) / 0.3F;
        std::printf("a wall at %.2f stops keeps %.2f of a small contrast\n",
                    static_cast<double>(kWall),
                    static_cast<double>(kKept));
        RAWFRAME_EXPECT(kKept > 0.87F && kKept < 1.1F);
    }
    // And none of it is there once it is off again.
    RAWFRAME_EXPECT(kShown(-5, 2.7F, false) == kPlain);
    // An evenly lit picture stays as it is.
    const std::array<float, 3> kEven = kShown(0, 0.4F, false);
    const std::array<float, 3> kAsIs = kShown(0, 0.4F, true);
    for (std::size_t each = 0; each < kEven.size(); ++each) {
        RAWFRAME_EXPECT(std::abs(kEven.at(each) - kAsIs.at(each)) < 0.05F * kEven.at(each));
    }
}
