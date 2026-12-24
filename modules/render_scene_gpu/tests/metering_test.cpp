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
