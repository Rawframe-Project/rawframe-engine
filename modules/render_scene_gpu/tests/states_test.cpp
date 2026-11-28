// A run's pipeline states: written in their one spelling and read back,
// every other text refused; and a renderer handed them asks for those
// effects' pipelines as it is made, before any frame wants them. The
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
    const PipelineStates kAsked = (*renderer)->pipelineStates();
    RAWFRAME_EXPECT(kAsked.effects == (kOcclusion | kBloom | kFxaa) && kAsked.samples == 0);
    // Samples no pass takes are not asked for.
    RAWFRAME_EXPECT((*renderer)->prewarm({.effects = kMultisampled, .samples = 3}).has_value());
    RAWFRAME_EXPECT((*renderer)->pipelineStates() == kAsked);
    // A second view's renderer shares what the first asked for.
    auto second = SceneRenderer::create(*device, **renderer);
    RAWFRAME_EXPECT(second.has_value() && (*second)->pipelineStates() == kAsked);
}
