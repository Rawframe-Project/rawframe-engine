#include "rawframe/render/pipelines.h"

#include "rawframe/base/rf_start.h"
#include "rawframe/render/builds.h"

#include <cstdint>
#include <functional>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/pipeline_trace.h>
#include <string>
#include <string_view>

namespace rawframe::render {

namespace {

/// What pipelines share that a driver compiles once: a shader's entry.
std::uint64_t entryOf(mrhiShaderId shader, std::string_view entry) noexcept {
    return requestKey(shader.index1, shader.generation) ^ (std::hash<std::string_view>{}(entry) << 1U);
}

} // namespace

std::int32_t createPipeline(Device& device,
                            const mrhiGraphicsPipelineDef& def,
                            mrhiGraphicsPipelineId& pipeline,
                            mrhiRequestId& request) {
    mrhiDevice* const kNative = device.native();
    Builds* const kBuilds = device.builds();
    mrhiGraphicsPipelineDef asked = def;
    asked.build = kBuilds != nullptr ? mrhi_buildByProgram : mrhi_buildAtCreation;
    if (const mrhiResult kMade = mrhiCreateGraphicsPipeline(kNative, &asked, &pipeline, &request);
        kMade != mrhi_success) {
        return kMade;
    }
    device.compiles(requestKey(request.index1, request.generation));
    mrhiTraceGraphics(&asked);
    if (kBuilds == nullptr) {
        return mrhi_success;
    }
    const std::string_view kEntry = def.fragmentEntryLength > 0
                                        ? std::string_view{def.fragmentEntry, def.fragmentEntryLength}
                                        : std::string_view{def.vertexEntry, def.vertexEntryLength};
    // The outcome is the request's answer; one destroyed meanwhile has none.
    kBuilds->add(entryOf(def.shader, kEntry),
                 [kNative,
                  id = pipeline,
                  label = std::string{def.label != nullptr ? def.label : "", def.labelLength} + " shader " +
                          std::to_string(def.shader.index1)] {
                     const base::RfStart kRf{"pipeline: " + label};
                     static_cast<void>(mrhiGraphicsPipeline_Build(kNative, id));
                 });
    return mrhi_success;
}

std::int32_t createPipeline(Device& device,
                            const mrhiComputePipelineDef& def,
                            mrhiComputePipelineId& pipeline,
                            mrhiRequestId& request) {
    mrhiDevice* const kNative = device.native();
    Builds* const kBuilds = device.builds();
    mrhiComputePipelineDef asked = def;
    asked.build = kBuilds != nullptr ? mrhi_buildByProgram : mrhi_buildAtCreation;
    if (const mrhiResult kMade = mrhiCreateComputePipeline(kNative, &asked, &pipeline, &request);
        kMade != mrhi_success) {
        return kMade;
    }
    device.compiles(requestKey(request.index1, request.generation));
    mrhiTraceCompute(&asked);
    if (kBuilds == nullptr) {
        return mrhi_success;
    }
    kBuilds->add(entryOf(def.shader, {def.entry, def.entryLength}),
                 [kNative,
                  id = pipeline,
                  label = std::string{def.label != nullptr ? def.label : "", def.labelLength} + " shader " +
                          std::to_string(def.shader.index1)] {
                     const base::RfStart kRf{"pipeline: " + label};
                     static_cast<void>(mrhiComputePipeline_Build(kNative, id));
                 });
    return mrhi_success;
}

} // namespace rawframe::render
