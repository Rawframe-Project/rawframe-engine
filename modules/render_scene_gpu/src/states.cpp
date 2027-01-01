#include "rawframe/render_scene_gpu/states.h"

#include "pipelines.h"
#include "rawframe/render_scene_gpu/errors.h"

#include <array>

namespace rawframe::render_scene_gpu {

namespace {

/// Each effect's name, in `Effect`'s order.
constexpr std::array<std::string_view, kEffects> kNames{"surfaces",
                                                        "occlusion",
                                                        "reflections",
                                                        "motion_blur",
                                                        "depth_of_field",
                                                        "bloom",
                                                        "fxaa",
                                                        "contact_shadows",
                                                        "decals",
                                                        "probes",
                                                        "multisampled",
                                                        "post_process",
                                                        "skinning",
                                                        "overlay",
                                                        "skies",
                                                        "places",
                                                        "multisampled_mirror",
                                                        "local_exposure",
                                                        "land",
                                                        "lamp_shades",
                                                        "mirror_sight",
                                                        "kept_shadows",
                                                        "clear_sky"};
static_assert(static_cast<std::size_t>(Effect::ClearSky) + 1 == kEffects);

constexpr std::uint32_t kMultisampled = 1U << static_cast<std::uint32_t>(Effect::Multisampled);

std::unexpected<result::Error> malformed(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kSceneGpuDomain, code(SceneGpuError::Format), why).error()};
}

} // namespace

std::string writePipelineStates(const PipelineStates& states) {
    std::string text = "pipeline_states 1\neffects";
    for (std::size_t at = 0; at < kEffects; ++at) {
        if ((states.effects & (1U << at)) != 0) {
            text += ' ';
            text += kNames.at(at);
        }
    }
    text += "\nsamples " + std::to_string(states.samples) + "\n";
    return text;
}

result::Result<PipelineStates> readPipelineStates(std::string_view text) {
    if (text.size() > kMostPipelineStatesBytes) {
        return malformed("the pipeline states are too long");
    }
    constexpr std::string_view kHead = "pipeline_states 1\neffects";
    if (!text.starts_with(kHead)) {
        return malformed("the pipeline states start with pipeline_states 1 and effects");
    }
    text.remove_prefix(kHead.size());
    PipelineStates states;
    // Each name after one space, in the renderer's order, so each at most
    // once.
    std::size_t next = 0;
    while (text.starts_with(' ')) {
        text.remove_prefix(1);
        const std::size_t kEnd = text.find_first_of(" \n");
        const std::string_view kName = text.substr(0, kEnd);
        std::size_t at = next;
        while (at < kEffects && kNames.at(at) != kName) {
            ++at;
        }
        if (at == kEffects) {
            return malformed("an effect is unknown, named twice, or out of order");
        }
        states.effects |= 1U << at;
        next = at + 1;
        text.remove_prefix(kName.size());
    }
    constexpr std::string_view kSamples = "\nsamples ";
    if (!text.starts_with(kSamples)) {
        return malformed("the effects are followed by samples");
    }
    text.remove_prefix(kSamples.size());
    if (text == "0\n" || text == "2\n" || text == "4\n" || text == "8\n") {
        states.samples = static_cast<std::uint32_t>(text.front() - '0');
    } else {
        return malformed("the samples are 0, 2, 4 or 8, and the states end there");
    }
    if (((states.effects & kMultisampled) != 0) != (states.samples != 0)) {
        return malformed("multisampled is named exactly when the samples are not 0");
    }
    return states;
}

} // namespace rawframe::render_scene_gpu
