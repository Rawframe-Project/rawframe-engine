#include "rawframe/render/pipelines.h"

#include "rawframe/render/builds.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <maul-rhi/pipeline.h>
#include <mutex>
#include <string_view>

namespace rawframe::render {

namespace {

/// What pipelines share that a driver compiles once: a shader's entry.
void told(const std::string& label, std::uint32_t shader, std::chrono::steady_clock::time_point began) {
    static std::mutex mutex;
    static const char* const kInto = std::getenv("RF_BUILDS");
    if (kInto == nullptr) {
        return;
    }
    const auto kMs = [](auto span) {
        return std::chrono::duration<double, std::milli>(span).count();
    };
    const auto kEnded = std::chrono::steady_clock::now();
    const std::lock_guard kLock{mutex};
    static std::FILE* const kFile = std::fopen(kInto, "w");
    static const auto kFirst = began;
    std::fprintf(kFile, "%.1f %.1f %u %s\n", kMs(began - kFirst), kMs(kEnded - began), shader, label.c_str());
    std::fflush(kFile);
}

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
    if (kBuilds == nullptr) {
        return mrhi_success;
    }
    const std::string_view kEntry = def.fragmentEntryLength > 0
                                        ? std::string_view{def.fragmentEntry, def.fragmentEntryLength}
                                        : std::string_view{def.vertexEntry, def.vertexEntryLength};
    // The outcome is the request's answer; one destroyed meanwhile has none.
    kBuilds->add(entryOf(def.shader, kEntry),
                 [kNative, id = pipeline, label = std::string{def.label, def.labelLength}, shader = def.shader.index1] {
                     const auto kBegan = std::chrono::steady_clock::now();
                     static_cast<void>(mrhiGraphicsPipeline_Build(kNative, id));
                     told(label, shader, kBegan);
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
    if (kBuilds == nullptr) {
        return mrhi_success;
    }
    kBuilds->add(entryOf(def.shader, {def.entry, def.entryLength}),
                 [kNative, id = pipeline, label = std::string{def.label, def.labelLength}, shader = def.shader.index1] {
                     const auto kBegan = std::chrono::steady_clock::now();
                     static_cast<void>(mrhiComputePipeline_Build(kNative, id));
                     told(label, shader, kBegan);
                 });
    return mrhi_success;
}

} // namespace rawframe::render
