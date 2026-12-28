#include "programs.h"

#include "generated/billows_container.h"
#include "generated/particle_container.h"
#include "rawframe/particles_gpu/errors.h"
#include "rawframe/render/pipelines.h"

#include <cstdint>
#include <maul-rhi/shader.h>
#include <span>
#include <string>
#include <string_view>

namespace rawframe::particles_gpu {

std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kParticlesGpuDomain, code(ParticlesGpuError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

Programs::~Programs() {
    if (native == nullptr) {
        return;
    }
    // Maul RHI retires what a frame still uses once the frame is done.
    for (const auto& kPipelines : {particles, ribbons}) {
        for (const mrhiGraphicsPipelineId kPipeline : kPipelines) {
            static_cast<void>(mrhiDestroyGraphicsPipeline(native, kPipeline));
        }
    }
    for (const mrhiGraphicsPipelineId kEach : {ends, thickness, weighing, putting, weighingHalf, puttingHalf}) {
        static_cast<void>(mrhiDestroyGraphicsPipeline(native, kEach));
    }
    for (const mrhiGraphicsPipelineId kEach : sun) {
        static_cast<void>(mrhiDestroyGraphicsPipeline(native, kEach));
    }
    static_cast<void>(mrhiDestroyComputePipeline(native, billowsPipeline));
    static_cast<void>(mrhiDestroyShader(native, billowsShader));
    static_cast<void>(mrhiDestroySampler(native, billowsSampler));
    static_cast<void>(mrhiDestroyTexture(native, billows));
    static_cast<void>(mrhiDestroyTexture(native, noBillows));
    static_cast<void>(mrhiDestroyShader(native, shader));
}

result::Status Programs::makeShader() {
    mrhiShaderDef def = mrhiDefaultShaderDef();
    const std::span<const std::uint8_t> kContainer{kParticleContainer};
    def.bytes = kContainer.data();
    def.byteCount = kContainer.size();
    if (const mrhiResult kMade = mrhiCreateShader(native, &def, &shader); kMade != mrhi_success) {
        return failed("the particles' shader could not be made", kMade);
    }
    mrhiSamplerDef samplerDef = mrhiDefaultSamplerDef();
    samplerDef.magFilter = mrhi_filterLinear;
    samplerDef.minFilter = mrhi_filterLinear;
    samplerDef.addressU = mrhi_addressRepeat;
    samplerDef.addressV = mrhi_addressRepeat;
    samplerDef.addressW = mrhi_addressRepeat;
    if (const mrhiResult kMade = mrhiCreateSampler(native, &samplerDef, &billowsSampler); kMade != mrhi_success) {
        return failed("the billows' sampler could not be made", kMade);
    }
    RAWFRAME_TRY(makeNoise(1, mrhi_textureSampled, noBillows));
    made = true;
    return {};
}

result::Status Programs::makeNoise(std::uint32_t side, mrhiTextureUsage usage, mrhiTextureId& noise) {
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.kind = mrhi_texture3d;
    def.format = mrhi_formatRgba8Unorm;
    def.width = side;
    def.height = side;
    def.depthOrLayers = side;
    def.usage = usage;
    if (const mrhiResult kMade = mrhiCreateTexture(native, &def, &noise); kMade != mrhi_success) {
        return failed("the billows could not be made", kMade);
    }
    return {};
}

result::Status Programs::makeBillows() {
    mrhiShaderDef shaderDef = mrhiDefaultShaderDef();
    const std::span<const std::uint8_t> kContainer{kBillowsContainer};
    shaderDef.bytes = kContainer.data();
    shaderDef.byteCount = kContainer.size();
    if (const mrhiResult kMade = mrhiCreateShader(native, &shaderDef, &billowsShader); kMade != mrhi_success) {
        return failed("the billows' shader could not be made", kMade);
    }
    mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
    constexpr std::string_view kEntry = "billows";
    def.shader = billowsShader;
    def.entry = kEntry.data();
    def.entryLength = kEntry.size();
    mrhiRequestId request{};
    if (const mrhiResult kMade = render::createPipeline(*device, def, billowsPipeline, request);
        kMade != mrhi_success) {
        return failed("the billows' pipeline could not be asked for", kMade);
    }
    RAWFRAME_TRY(makeNoise(kBillowsSide, mrhi_textureSampled | mrhi_textureStorage, billows));
    billowsAsked = Asked{.request = render::requestKey(request.index1, request.generation), .asked = true};
    return {};
}

result::Result<bool> Programs::wears() {
    if (!billowsAsked.asked) {
        RAWFRAME_TRY(makeBillows());
    }
    return answered(billowsAsked);
}

result::Status Programs::askDrawing(Blend blend, bool ribbon) {
    mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
    const std::string_view kLabel = target == Target::Light
                                        ? (ribbon ? "rawframe.scene.ribbons" : "rawframe.scene.particles")
                                        : (ribbon ? "rawframe.canvas.ribbons" : "rawframe.canvas.particles");
    def.label = kLabel.data();
    def.labelLength = kLabel.size();
    def.shader = shader;
    constexpr std::string_view kParticles = "vs";
    constexpr std::string_view kRibbons = "ribbon";
    constexpr std::string_view kFragments = "fs";
    def.vertexEntry = ribbon ? kRibbons.data() : kParticles.data();
    def.vertexEntryLength = ribbon ? kRibbons.size() : kParticles.size();
    def.fragmentEntry = kFragments.data();
    def.fragmentEntryLength = kFragments.size();
    def.cullMode = mrhi_cullNone;
    def.colorTargetCount = 1;
    def.colorTargets[0].format = format();
    def.colorTargets[0].blend = true;
    switch (blend) {
    case Blend::Over:
        def.colorTargets[0].color = {
            .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
        def.colorTargets[0].alpha = {
            .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
        break;
    case Blend::Add:
        def.colorTargets[0].color = {
            .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
        def.colorTargets[0].alpha = {
            .srcFactor = mrhi_blendZero, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
        break;
    case Blend::Multiply:
        def.colorTargets[0].color = {
            .srcFactor = mrhi_blendDst, .dstFactor = mrhi_blendZero, .operation = mrhi_blendAdd};
        def.colorTargets[0].alpha = {
            .srcFactor = mrhi_blendZero, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
        break;
    }
    const auto kAt = static_cast<std::size_t>(blend);
    Asked& asked = ribbon ? ribbonsAsked.at(kAt) : particlesAsked.at(kAt);
    mrhiRequestId request{};
    if (const mrhiResult kMade =
            render::createPipeline(*device, def, ribbon ? ribbons.at(kAt) : particles.at(kAt), request);
        kMade != mrhi_success) {
        return failed("a particles' pipeline could not be asked for", kMade);
    }
    asked = Asked{.request = render::requestKey(request.index1, request.generation), .asked = true};
    return {};
}

result::Status Programs::askInto(std::string_view label,
                                 std::string_view vertex,
                                 std::string_view fragment,
                                 mrhiBlendOperation blend,
                                 mrhiGraphicsPipelineId& into,
                                 Asked& asked) {
    mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
    def.label = label.data();
    def.labelLength = label.size();
    def.shader = shader;
    def.vertexEntry = vertex.data();
    def.vertexEntryLength = vertex.size();
    def.fragmentEntry = fragment.data();
    def.fragmentEntryLength = fragment.size();
    def.cullMode = mrhi_cullNone;
    def.colorTargetCount = 1;
    def.colorTargets[0].format = mrhi_formatRgba16Float;
    def.colorTargets[0].blend = true;
    def.colorTargets[0].color = {.srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOne, .operation = blend};
    def.colorTargets[0].alpha = def.colorTargets[0].color;
    if (&into == &weighing || &into == &weighingHalf || &into == &thickness) {
        // And how thick they are together; or how thick with their puffs whole.
        def.colorTargetCount = 2;
        def.colorTargets[1] = def.colorTargets[0];
        def.colorTargets[1].format = mrhi_formatR16Float;
    }
    if (&into == &putting || &into == &puttingHalf) {
        def.colorTargets[0].color.dstFactor = mrhi_blendOneMinusSrcAlpha;
        def.colorTargets[0].alpha.dstFactor = mrhi_blendOneMinusSrcAlpha;
    }
    mrhiRequestId request{};
    if (const mrhiResult kMade = render::createPipeline(*device, def, into, request); kMade != mrhi_success) {
        return failed("a pipeline of the particles' light could not be asked for", kMade);
    }
    asked = Asked{.request = render::requestKey(request.index1, request.generation), .asked = true};
    return {};
}

result::Status Programs::askLight() {
    RAWFRAME_TRY(askInto("rawframe.particles.ends", "endsVs", "ends", mrhi_blendMax, ends, endsAsked));
    RAWFRAME_TRY(askInto("rawframe.particles.weighed", "vs", "weigh", mrhi_blendAdd, weighing, weighingAsked));
    RAWFRAME_TRY(askInto("rawframe.particles.put", "putVs", "put", mrhi_blendAdd, putting, puttingAsked));
    RAWFRAME_TRY(
        askInto("rawframe.particles.weighed.half", "vs", "weighHalf", mrhi_blendAdd, weighingHalf, weighingHalfAsked));
    RAWFRAME_TRY(
        askInto("rawframe.particles.put.half", "putHalfVs", "putHalf", mrhi_blendAdd, puttingHalf, puttingHalfAsked));
    RAWFRAME_TRY(askInto("rawframe.particles.thickness", "thickVs", "thick", mrhi_blendAdd, thickness, thicknessAsked));
    RAWFRAME_TRY(askInto("rawframe.particles.sun.ends", "sunVs", "sunEnds", mrhi_blendMax, sun[0], sunAsked[0]));
    return askInto("rawframe.particles.sun.quarters", "sunVs", "sunQuarters", mrhi_blendAdd, sun[1], sunAsked[1]);
}

result::Result<bool> Programs::answered(Asked& asked) {
    if (asked.made || !asked.asked) {
        return asked.made;
    }
    if (const auto kAnswer = device->answer(asked.request)) {
        if (!kAnswer->has_value()) {
            return std::unexpected<result::Error>{kAnswer->error().clone()};
        }
        asked.made = true;
    }
    return asked.made;
}

result::Result<Programs::Made> Programs::ready(const std::array<bool, kBlends>& wanted) {
    if (!made) {
        RAWFRAME_TRY(makeShader());
    }
    Made now;
    if (target == Target::Light && !thicknessAsked.asked) {
        RAWFRAME_TRY(askLight());
    }
    RAWFRAME_TRY_ASSIGN(now.light, answered(thicknessAsked));
    for (Asked* const kAsked : {&sunAsked[0],
                                &sunAsked[1],
                                &endsAsked,
                                &weighingAsked,
                                &puttingAsked,
                                &weighingHalfAsked,
                                &puttingHalfAsked}) {
        RAWFRAME_TRY_ASSIGN(const bool kMade, answered(*kAsked));
        now.light = now.light && kMade;
    }
    for (std::size_t blend = 0; blend < kBlends; ++blend) {
        if (!wanted.at(blend)) {
            continue;
        }
        for (const bool kRibbon : {false, true}) {
            Asked& asked = (kRibbon ? ribbonsAsked : particlesAsked).at(blend);
            if (!asked.asked) {
                RAWFRAME_TRY(askDrawing(static_cast<Blend>(blend), kRibbon));
            }
            RAWFRAME_TRY_ASSIGN((kRibbon ? now.ribbons : now.particles).at(blend), answered(asked));
        }
    }
    return now;
}

} // namespace rawframe::particles_gpu
