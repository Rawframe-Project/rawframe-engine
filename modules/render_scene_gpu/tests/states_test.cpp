// A run's pipeline states: written in their one spelling and read back,
// every other text refused; and a renderer handed them asks for those
// effects' pipelines as it is made, before any frame wants them, leaving
// the multisampled ones to the first frame and counting none of them as
// wanted. The
// renderer's part skips where no adapter answers, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "fixture.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/render_scene_gpu/states.h"
#include "rawframe/test/test.h"

#include <string>
#include <string_view>

using namespace rawframe;
using namespace rawframe::render_scene_gpu;
using namespace rawframe::scene_fixture;

namespace {

constexpr std::uint32_t kOcclusion = 1U << 1U;
constexpr std::uint32_t kBloom = 1U << 5U;
constexpr std::uint32_t kFxaa = 1U << 6U;
constexpr std::uint32_t kMultisampled = 1U << 10U;

bool refused(std::string_view text) {
    const auto kRead = readPipelineStates(text);
    return !kRead.has_value() && kRead.error().domain() == kSceneGpuDomain &&
           kRead.error().code() == code(SceneGpuError::Format);
}

} // namespace

RAWFRAME_TEST(PipelineStatesAreWrittenInOneSpellingAndReadBack) {
    const PipelineStates kNone;
    RAWFRAME_EXPECT(writePipelineStates(kNone) == "pipeline_states 1\neffects\nsamples 0\n");
    const PipelineStates kSome{.effects = kOcclusion | kBloom | kFxaa | kMultisampled, .samples = 4};
    const std::string kText = writePipelineStates(kSome);
    RAWFRAME_EXPECT(kText == "pipeline_states 1\neffects occlusion bloom fxaa multisampled\nsamples 4\n");
    const auto kRead = readPipelineStates(kText);
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == kSome);
    const auto kReadNone = readPipelineStates(writePipelineStates(kNone));
    RAWFRAME_EXPECT(kReadNone.has_value() && *kReadNone == kNone);
}

RAWFRAME_TEST(PipelineStatesInAnyOtherSpellingAreRefused) {
    // Another version, an unknown effect, one twice or out of order, two
    // spaces, samples a pass never takes, multisampled without samples or
    // samples without it, a missing end or more after it, too long.
    RAWFRAME_EXPECT(refused("pipeline_states 2\neffects\nsamples 0\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects glow\nsamples 0\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects bloom bloom\nsamples 0\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects fxaa bloom\nsamples 0\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects  bloom\nsamples 0\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects multisampled\nsamples 3\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects multisampled\nsamples 0\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects\nsamples 4\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects\nsamples 0"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\neffects\nsamples 0\n\n"));
    RAWFRAME_EXPECT(refused("pipeline_states 1\r\neffects\r\nsamples 0\r\n"));
    RAWFRAME_EXPECT(refused(""));
    RAWFRAME_EXPECT(
        refused("pipeline_states 1\neffects bloom\nsamples 0\n" + std::string(kMostPipelineStatesBytes, ' ')));
}

RAWFRAME_TEST(ARendererHandedStatesAsksForTheirEffectsAsItIsMade) {
    auto device = opened();
    if (device == nullptr) {
        return;
    }
    auto renderer = SceneRenderer::create(*device);
    RAWFRAME_EXPECT(renderer.has_value());
    if (!renderer.has_value()) {
        return;
    }
    // Nothing wanted before a frame.
    RAWFRAME_EXPECT((*renderer)->pipelineStates() == PipelineStates{});
    RAWFRAME_EXPECT((*renderer)->prewarm({.effects = kOcclusion | kBloom | kFxaa}).has_value());
    RAWFRAME_EXPECT((*renderer)->statistics().effectsPrewarmed == 3);
    // What a prewarm asked for is not what this run's frames wanted, so an
    // effect a game stopped using drops out of the states it keeps.
    RAWFRAME_EXPECT((*renderer)->pipelineStates() == PipelineStates{});
    // Asked for once: a second prewarm of the same asks nothing more.
    RAWFRAME_EXPECT((*renderer)->prewarm({.effects = kBloom}).has_value());
    RAWFRAME_EXPECT((*renderer)->statistics().effectsPrewarmed == 3);
    // The multisampled passes are left to the first frame's count.
    RAWFRAME_EXPECT((*renderer)->prewarm({.effects = kMultisampled, .samples = 4}).has_value());
    RAWFRAME_EXPECT((*renderer)->statistics().effectsPrewarmed == 3);
}

// What a frame wants is what the states keep: a frame smoothed by FXAA
// names fxaa, and nothing the frame did not want.
RAWFRAME_TEST(AFramesEffectsAreWhatTheStatesKeep) {
    auto device = opened();
    if (device == nullptr) {
        return;
    }
    auto renderer = SceneRenderer::create(*device);
    auto framer = render::Framer::create(*device);
    RAWFRAME_EXPECT(renderer.has_value() && framer.has_value());
    if (!renderer.has_value() || !framer.has_value()) {
        return;
    }
    const MeshSource kMeshes = [](std::uint64_t id) {
        return render_scene::engineMesh(id);
    };
    render_scene::SceneFrame frame = looking();
    frame.draws = {box(8, 2, {0, 0, 0, 1})};
    frame.fxaa = true;
    static_cast<void>(drawnWith(**framer, **renderer, frame, kMeshes, &RendererStatistics::framesSmoothed));
    RAWFRAME_EXPECT((*renderer)->statistics().framesSmoothed > 0 &&
                    (*renderer)->pipelineStates() == PipelineStates{.effects = kFxaa});
}
