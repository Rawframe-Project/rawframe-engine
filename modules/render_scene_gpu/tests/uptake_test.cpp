// What a renderer does while its pipelines are still being compiled: it takes
// up what the first frame that can draw will draw with, so that frame draws it
// and is not held up by it.

#include "fixture.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>

#if RAWFRAME_THREADS

using namespace rawframe;
using namespace rawframe::scene_fixture;

RAWFRAME_TEST(AFrameThatWaitsForItsPipelinesTakesUpItsMeshes) {
    constexpr execution::OwnerId kOwner{1};
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 2}};
    RAWFRAME_EXPECT(workers.admitOwner(kOwner, {.maximumPendingTasks = 4}).has_value());
    const auto kDevice = opened({.adapters = render::Adapters::Any, .builders = &workers, .builder = kOwner});
    if (kDevice == nullptr) {
        return;
    }
    // Nothing is compiled while both workers wait here.
    std::atomic<bool> released = false;
    for (int worker = 0; worker < 2; ++worker) {
        RAWFRAME_EXPECT(workers
                            .submit(kOwner,
                                    execution::Priority::Normal,
                                    [&released]() noexcept {
                                        while (!released) {
                                            std::this_thread::yield();
                                        }
                                    })
                            .has_value());
    }
    {
        auto made = render_scene_gpu::SceneRenderer::create(*kDevice);
        auto framer = render::Framer::create(*kDevice);
        RAWFRAME_EXPECT(made.has_value() && framer.has_value());
        const render_scene_gpu::MeshSource kMeshes = [](std::uint64_t id) {
            return render_scene::engineMesh(id);
        };
        render_scene::SceneFrame frame = looking();
        frame.draws = {box(4, 1, {1, 0, 0, 1})};
        frame.occlusion.enabled = true;
        const std::array<render::FrameRecorder*, 1> kRecorders = {&**made};
        for (int index = 0; index < 3; ++index) {
            (*made)->prepare(&frame, kMeshes, {});
            RAWFRAME_EXPECT((*framer)->finish(kFrameWait).has_value() &&
                            (*framer)->make(kRecorders, {.width = kSide, .height = kSide}).has_value());
        }
        const render_scene_gpu::RendererStatistics& kCounts = (*made)->statistics();
        RAWFRAME_EXPECT(kCounts.framesWaiting == 3 && kCounts.frames == 0 && kCounts.meshesUploaded == 1);
        released = true;
        // The first frame drawn has the box, uploads it no second time, and has
        // the effect its settings ask for.
        std::optional<std::vector<std::byte>> pixels;
        while (kCounts.frames == 0) {
            pixels = drawn(**framer, **made, frame, kMeshes);
        }
        RAWFRAME_EXPECT(kCounts.meshesUploaded == 1 && kCounts.modelsLeftOut == 0 && kCounts.framesOccluded == 1 &&
                        pixels.has_value() && at(*pixels, kSide / 2, kSide / 2)[0] > 100);
    }
}

#endif
