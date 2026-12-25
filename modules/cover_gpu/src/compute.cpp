#include "compute.h"

#include "rawframe/cover_gpu/errors.h"
#include "rawframe/render/pipelines.h"
#include "rawframe/render/timing.h"

#include <maul-rhi/pipeline_trace.h>
#include <string>

namespace rawframe::cover_gpu {

std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kCoverGpuDomain, code(CoverGpuError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

mrhiResourceId resourceOf(std::uint64_t key) noexcept {
    return mrhiResourceId{.index1 = static_cast<std::uint32_t>(key >> 32U),
                          .generation = static_cast<std::uint32_t>(key)};
}

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

mrhiBinding bufferAt(std::uint32_t slot, mrhiResourceId resource, std::uint64_t offset, std::uint64_t bytes) noexcept {
    return mrhiBinding{.slot = slot,
                       .resource = resource,
                       .offset = offset,
                       .size = bytes,
                       .viewKind = mrhi_texture2d,
                       .viewFormat = mrhi_formatNone,
                       .range = {},
                       .sampler = {}};
}

result::Status declareBuffer(mrhiDevice* native, std::uint64_t bytes, mrhiResourceId& made) {
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = bytes;
    if (const mrhiResult kDeclared = mrhiDeclareBuffer(native, &def, &made); kDeclared != mrhi_success) {
        return failed("the plants' buffers could not be declared", kDeclared);
    }
    return {};
}

result::Status addPass(mrhiDevice* native,
                       render::Frame& frame,
                       std::string_view name,
                       std::span<const mrhiAccess> accesses,
                       bool transfer,
                       mrhiPassId& made) {
    mrhiPassDef def = mrhiDefaultPassDef();
    render::timePass(frame, def, name);
    if (transfer) {
        def.passClass = mrhi_passTransfer;
    }
    def.accesses = accesses.data();
    def.accessCount = static_cast<std::uint32_t>(accesses.size());
    if (const mrhiResult kAdded = mrhiAddPass(native, &def, &made); kAdded != mrhi_success) {
        return failed("a pass that places plants could not be added", kAdded);
    }
    return {};
}

Pipelines::Pipelines(render::Device& device,
                     std::span<const std::uint8_t> container,
                     std::span<const std::string_view> entries) noexcept
    : device_(&device), container_(container), entries_(entries) {
}

Pipelines::~Pipelines() {
    // Maul RHI retires what a frame still uses once the frame is done.
    for (const Asked& each : asked_) {
        static_cast<void>(mrhiDestroyComputePipeline(device_->native(), each.pipeline));
    }
    if (shader_.index1 != 0) {
        static_cast<void>(mrhiDestroyShader(device_->native(), shader_));
    }
}

result::Status Pipelines::ask() {
    mrhiDevice* const kNative = device_->native();
    if (shader_.index1 == 0) {
        mrhiShaderDef shaderDef = mrhiDefaultShaderDef();
        shaderDef.bytes = container_.data();
        shaderDef.byteCount = container_.size();
        if (const mrhiResult kMade = mrhiTracedShader(kNative, &shaderDef, &shader_); kMade != mrhi_success) {
            return failed("the plants' shader could not be made", kMade);
        }
    }
    while (asked_.size() < entries_.size()) {
        const std::string_view kEntry = entries_[asked_.size()];
        mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
        def.shader = shader_;
        def.entry = kEntry.data();
        def.entryLength = kEntry.size();
        Asked made;
        mrhiRequestId request{};
        if (const mrhiResult kMade = render::createPipeline(*device_, def, made.pipeline, request);
            kMade != mrhi_success) {
            return failed("a pipeline that places plants could not be asked for", kMade);
        }
        made.request = render::requestKey(request.index1, request.generation);
        asked_.push_back(made);
    }
    return {};
}

result::Result<bool> Pipelines::ready() {
    RAWFRAME_TRY(ask());
    bool all = true;
    for (Asked& each : asked_) {
        if (!each.made) {
            const auto kAnswer = device_->answer(each.request);
            if (kAnswer.has_value() && !kAnswer->has_value()) {
                return std::unexpected<result::Error>{kAnswer->error().clone()};
            }
            each.made = kAnswer.has_value();
        }
        all = all && each.made;
    }
    return all;
}

mrhiComputePipelineId Pipelines::of(std::size_t entry) const noexcept {
    return asked_[entry].pipeline;
}

} // namespace rawframe::cover_gpu
