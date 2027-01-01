#include "pipelines.h"

#include "blocks.h"
#include "generated/bloom_container.h"
#include "generated/clear_container.h"
#include "generated/colors_container.h"
#include "generated/contact_container.h"
#include "generated/decal_container.h"
#include "generated/focus_container.h"
#include "generated/fxaa_container.h"
#include "generated/gather_container.h"
#include "generated/glare_container.h"
#include "generated/kept_container.h"
#include "generated/land_container.h"
#include "generated/local_container.h"
#include "generated/meter_container.h"
#include "generated/mist_container.h"
#include "generated/motion_container.h"
#include "generated/occlusion_container.h"
#include "generated/overlaid_container.h"
#include "generated/overlay_container.h"
#include "generated/places_container.h"
#include "generated/post_container.h"
#include "generated/probe_container.h"
#include "generated/reexpose_container.h"
#include "generated/reflect_container.h"
#include "generated/resolve_container.h"
#include "generated/scene_container.h"
#include "generated/shades_container.h"
#include "generated/shadow_container.h"
#include "generated/sight_container.h"
#include "generated/skies_container.h"
#include "generated/skin_container.h"
#include "generated/sky_container.h"
#include "generated/temporal_container.h"
#include "generated/tonemap_container.h"
#include "rawframe/render/pipelines.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "rawframe/render_scene_gpu/renderer.h"

#include <array>
#include <string>
#include <tuple>

namespace rawframe::render_scene_gpu {

namespace {

/// The most samples along the longer side of what a pixel sees of a
/// material's texture, which the device takes fewer of where it must.
constexpr std::uint16_t kMaterialAnisotropy = 8;

} // namespace

/// Maul RHI's refusal, named.
std::unexpected<result::Error> failed(std::string_view why, mrhiResult outcome) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::Unavailable, kSceneGpuDomain, code(SceneGpuError::Device), why)
            .error()
            .withContext("outcome", std::string{mrhiGetResultName(outcome)})};
}

Pipelines::~Pipelines() {
    if (native == nullptr) {
        return;
    }
    // Maul RHI retires what a frame still uses once the frame is done.
    for (Asked* asked : {&casting,
                         &cutCasting,
                         &depth,
                         &cutout,
                         &surfaces,
                         &cutSurfaces,
                         &bentSurfaces,
                         &cutBentSurfaces,
                         &occlude,
                         &blurOcclusion,
                         &march,
                         &motionTiles,
                         &motionNeighbors,
                         &motionGather,
                         &focusPrefilter,
                         &focusBokeh,
                         &focusCombine,
                         &contactShade,
                         &mist,
                         &shadesFind,
                         &shadesEven,
                         &shadesJoin,
                         &shadesKeep,
                         &decalFill,
                         &litDecaled,
                         &maskedLitDecaled,
                         &glassDecaled,
                         &probeFill,
                         &skyBlend,
                         &skyClear,
                         &landSeed,
                         &landBegin,
                         &landReach,
                         &keptEmpty,
                         &keptRestore,
                         &decalNormalFill,
                         &lit,
                         &maskedLit,
                         &glass,
                         &sky,
                         &temporal,
                         &tonemap,
                         &fxaa,
                         &postLinear,
                         &postDisplay,
                         &grade,
                         &bloomFirst,
                         &bloomDown,
                         &mirrorDown,
                         &bloomUp,
                         &bloomGlare,
                         &localFirst,
                         &localDown,
                         &localLast,
                         &localUp,
                         &localEdges,
                         &overlay,
                         &overlaid,
                         &multisampled.depth,
                         &multisampled.cutout,
                         &multisampled.surfaces,
                         &multisampled.cutSurfaces,
                         &multisampled.bentSurfaces,
                         &multisampled.cutBentSurfaces,
                         &multisampled.lit,
                         &multisampled.maskedLit,
                         &multisampled.glass,
                         &multisampled.litDecaled,
                         &multisampled.maskedLitDecaled,
                         &multisampled.glassDecaled,
                         &multisampled.sky,
                         &multisampled.resolveDepth}) {
        static_cast<void>(mrhiDestroyGraphicsPipeline(native, asked->pipeline));
    }
    for (Asked* asked : {&histogram, &adapt, &colors, &skin, &places, &mirrorLook}) {
        static_cast<void>(mrhiDestroyComputePipeline(native, asked->compute));
    }
    static_cast<void>(mrhiDestroySampler(native, shadowSampler));
    static_cast<void>(mrhiDestroySampler(native, filteredSampler));
    for (const mrhiSamplerId kSampler : materialSamplers) {
        static_cast<void>(mrhiDestroySampler(native, kSampler));
    }
    for (const mrhiShaderId kShader :
         {sceneShader,  tonemapShader, colorsShader,  shadowShader,    temporalShader, skyShader,    clearShader,
          meterShader,  skinShader,    fxaaShader,    occlusionShader, bloomShader,    gatherShader, reflectShader,
          motionShader, focusShader,   contactShader, mistShader,      shadesShader,   decalShader,  probeShader,
          skiesShader,  resolveShader, postShader,    overlayShader,   overlaidShader, placesShader, reexposeShader,
          localShader,  landShader,    sightShader,   keptShader,      glareShader}) {
        static_cast<void>(mrhiDestroyShader(native, kShader));
    }
    const auto kDestroy = [this](const ProgramShading& shading) {
        for (std::size_t at = 0; at < shading.variants.size(); ++at) {
            if (shading.asked.at(at)) {
                static_cast<void>(mrhiDestroyGraphicsPipeline(native, shading.variants.at(at).pipeline));
            }
        }
    };
    kDestroy(sided);
    for (auto& [kProgram, shading] : programs) {
        kDestroy(shading);
        static_cast<void>(mrhiDestroyShader(native, shading.shader));
        static_cast<void>(mrhiDestroyShader(native, shading.shadowShader));
    }
}

result::Status Pipelines::makeShader(std::span<const std::uint8_t> container, mrhiShaderId& shader) {
    mrhiShaderDef def = mrhiDefaultShaderDef();
    def.bytes = container.data();
    def.byteCount = container.size();
    if (const mrhiResult kMade = mrhiCreateShader(native, &def, &shader); kMade != mrhi_success) {
        return failed("a scene shader could not be made", kMade);
    }
    return {};
}

result::Status Pipelines::refused(mrhiResult outcome, const char* label, std::size_t labelLength) {
    result::Error error = failed("a scene pipeline could not be asked for", outcome).error();
    if (labelLength > 0) {
        error = std::move(error).withContext("pipeline", std::string{label, labelLength});
    }
    // Maul RHI's own word on an input it refused.
    mrhiDiagnostic diagnostic{};
    if (mrhiDevice_TakeDiagnostic(native, &diagnostic) == mrhi_success) {
        error = std::move(error).withContext("diagnostic", mrhiGetDiagnosticText(diagnostic.code));
    }
    return std::unexpected<result::Error>{std::move(error)};
}

result::Status Pipelines::ask(const mrhiGraphicsPipelineDef& def, Asked& asked) {
    mrhiRequestId request{};
    if (const mrhiResult kMade = render::createPipeline(*device, def, asked.pipeline, request); kMade != mrhi_success) {
        return refused(kMade, def.label, def.labelLength);
    }
    asked.request = render::requestKey(request.index1, request.generation);
    return {};
}

result::Status Pipelines::ask(const mrhiComputePipelineDef& def, Asked& asked) {
    mrhiRequestId request{};
    if (const mrhiResult kMade = render::createPipeline(*device, def, asked.compute, request); kMade != mrhi_success) {
        return refused(kMade, def.label, def.labelLength);
    }
    asked.request = render::requestKey(request.index1, request.generation);
    return {};
}

result::Status Pipelines::make() {
    RAWFRAME_TRY(makeShader(kSceneContainer, sceneShader));
    RAWFRAME_TRY(makeShader(kTonemapContainer, tonemapShader));
    RAWFRAME_TRY(makeShader(kColorsContainer, colorsShader));
    RAWFRAME_TRY(makeShader(kShadowContainer, shadowShader));
    RAWFRAME_TRY(makeShader(kTemporalContainer, temporalShader));
    RAWFRAME_TRY(makeShader(kSkyContainer, skyShader));
    RAWFRAME_TRY(makeShader(kMeterContainer, meterShader));
    RAWFRAME_TRY(makeShader(kReexposeContainer, reexposeShader));
    // Each vertex's position, then each draw's placement, then the rest of
    // each vertex, then its position as it was the frame before.
    static constexpr std::array<mrhiVertexBufferLayout, 4> kBuffers = {
        mrhiVertexBufferLayout{.stride = kPositionBytes, .stepMode = mrhi_stepVertex},
        mrhiVertexBufferLayout{.stride = kInstanceBytes, .stepMode = mrhi_stepInstance},
        mrhiVertexBufferLayout{.stride = kShadingBytes, .stepMode = mrhi_stepVertex},
        mrhiVertexBufferLayout{.stride = kPositionBytes, .stepMode = mrhi_stepVertex}};
    // A caster reads all but the last four: where it was the frame before.
    static constexpr std::array<mrhiVertexAttribute, 13> kAttributes = {
        mrhiVertexAttribute{.buffer = 0, .location = 0, .format = mrhi_vertexFloat32x3, .offset = 0},
        mrhiVertexAttribute{.buffer = 2, .location = 1, .format = mrhi_vertexUint32x2, .offset = 0},
        mrhiVertexAttribute{.buffer = 2, .location = 13, .format = mrhi_vertexFloat32x2, .offset = 8},
        mrhiVertexAttribute{.buffer = 1, .location = 2, .format = mrhi_vertexFloat32x4, .offset = 0},
        mrhiVertexAttribute{.buffer = 1, .location = 3, .format = mrhi_vertexFloat32x4, .offset = 16},
        mrhiVertexAttribute{.buffer = 1, .location = 4, .format = mrhi_vertexFloat32x4, .offset = 32},
        mrhiVertexAttribute{.buffer = 1, .location = 8, .format = mrhi_vertexFloat32x4, .offset = 48},
        mrhiVertexAttribute{.buffer = 1, .location = 12, .format = mrhi_vertexFloat32, .offset = 112},
        mrhiVertexAttribute{.buffer = 1, .location = 14, .format = mrhi_vertexFloat32x4, .offset = 116},
        mrhiVertexAttribute{.buffer = 1, .location = 9, .format = mrhi_vertexFloat32x4, .offset = 64},
        mrhiVertexAttribute{.buffer = 1, .location = 10, .format = mrhi_vertexFloat32x4, .offset = 80},
        mrhiVertexAttribute{.buffer = 1, .location = 11, .format = mrhi_vertexFloat32x4, .offset = 96},
        mrhiVertexAttribute{.buffer = 3, .location = 15, .format = mrhi_vertexFloat32x3, .offset = 0}};
    mrhiGraphicsPipelineDef models = mrhiDefaultGraphicsPipelineDef();
    models.shader = sceneShader;
    models.vertexEntry = "vs";
    models.vertexEntryLength = 2;
    models.vertexBuffers = kBuffers.data();
    models.vertexBufferCount = static_cast<std::uint32_t>(kBuffers.size());
    models.vertexAttributes = kAttributes.data();
    models.vertexAttributeCount = static_cast<std::uint32_t>(kAttributes.size());
    // Backs are culled: a double-sided material's models and mirrored ones have
    // pipelines of their own (`Side`).
    models.cullMode = mrhi_cullBack;
    models.depthStencilFormat = kDepthFormat;
    // The depth prepass: nearer is greater (reversed-Z).
    mrhiGraphicsPipelineDef prepass = models;
    constexpr std::string_view kDepthLabel = "rawframe.scene.depth";
    prepass.label = kDepthLabel.data();
    prepass.labelLength = kDepthLabel.size();
    prepass.depthWrite = true;
    prepass.depthCompare = mrhi_compareGreater;
    prepass.colorTargetCount = 0;
    RAWFRAME_TRY(ask(prepass, depth));
    mrhiGraphicsPipelineDef cutDef = prepass;
    constexpr std::string_view kCutLabel = "rawframe.scene.depth.masked";
    cutDef.label = kCutLabel.data();
    cutDef.labelLength = kCutLabel.size();
    cutDef.fragmentEntry = "cut";
    cutDef.fragmentEntryLength = 3;
    RAWFRAME_TRY(ask(cutDef, cutout));
    // The casters into the sun's shadow map: the vertex's place, pushed
    // from the sun by its slope (the depth half of the bias; the
    // normal half is where the map is read); and its normal, color, and
    // coordinates, which a material moving its vertices reads, and
    // its material, which WGSL keeps in the caster's struct though only a
    // masked caster reads it.
    constexpr std::uint32_t kCasterAttributes = kAttributes.size() - 4;
    mrhiGraphicsPipelineDef casters = prepass;
    constexpr std::string_view kCastingLabel = "rawframe.scene.shadows";
    casters.label = kCastingLabel.data();
    casters.labelLength = kCastingLabel.size();
    casters.shader = shadowShader;
    casters.cullMode = mrhi_cullNone;
    casters.vertexBufferCount = 3;
    casters.vertexAttributeCount = kCasterAttributes;
    casters.depthStencilFormat = kShadowFormat;
    casters.depthBiasSlopeScale = -2.0F;
    RAWFRAME_TRY(ask(casters, casting));
    mrhiGraphicsPipelineDef cutCasters = casters;
    constexpr std::string_view kCutCastingLabel = "rawframe.scene.shadows.masked";
    cutCasters.label = kCutCastingLabel.data();
    cutCasters.labelLength = kCutCastingLabel.size();
    cutCasters.vertexEntry = "vsCut";
    cutCasters.vertexEntryLength = 5;
    cutCasters.fragmentEntry = "cut";
    cutCasters.fragmentEntryLength = 3;
    RAWFRAME_TRY(ask(cutCasters, cutCasting));
    mrhiSamplerDef samplerDef = mrhiDefaultSamplerDef();
    samplerDef.magFilter = mrhi_filterLinear;
    samplerDef.minFilter = mrhi_filterLinear;
    samplerDef.addressU = mrhi_addressClampToEdge;
    samplerDef.addressV = mrhi_addressClampToEdge;
    samplerDef.addressW = mrhi_addressClampToEdge;
    // Lit where the point is at least as near the sun as the nearest
    // caster (reversed-Z).
    samplerDef.compare = mrhi_compareGreaterEqual;
    if (const mrhiResult kMade = mrhiCreateSampler(native, &samplerDef, &shadowSampler); kMade != mrhi_success) {
        return failed("the shadow sampler could not be made", kMade);
    }
    // A material's texture's: across its levels as it is filtered,
    // repeated or clamped.
    for (const material::Filter kFilter : {material::Filter::Linear, material::Filter::Nearest}) {
        for (const material::Address kAddress : {material::Address::Repeat, material::Address::Clamp}) {
            mrhiSamplerDef def = mrhiDefaultSamplerDef();
            const mrhiFilter kHow = kFilter == material::Filter::Linear ? mrhi_filterLinear : mrhi_filterNearest;
            def.magFilter = kHow;
            def.minFilter = kHow;
            def.mipFilter = kHow;
            // Seen at a grazing angle, as a road is, it stays sharp along
            // it. Only linear filters take any.
            def.maxAnisotropy = kFilter == material::Filter::Linear ? kMaterialAnisotropy : 1;
            const mrhiAddressMode kAt =
                kAddress == material::Address::Repeat ? mrhi_addressRepeat : mrhi_addressClampToEdge;
            def.addressU = kAt;
            def.addressV = kAt;
            def.addressW = kAt;
            if (const mrhiResult kMade =
                    mrhiCreateSampler(native, &def, &materialSamplers[samplerOf(kFilter, kAddress)]);
                kMade != mrhi_success) {
                return failed("a material's sampler could not be made", kMade);
            }
        }
    }
    // The lit models, drawn where the prepass left their depth.
    constexpr std::string_view kLitLabel = "rawframe.scene.models";
    models.label = kLitLabel.data();
    models.labelLength = kLitLabel.size();
    models.fragmentEntry = "fs";
    models.fragmentEntryLength = 2;
    models.depthWrite = false;
    models.depthCompare = mrhi_compareGreaterEqual;
    models.colorTargetCount = 2;
    models.colorTargets[0].format = kSceneFormat;
    models.colorTargets[1].format = kMotionFormat;
    RAWFRAME_TRY(ask(models, lit));
    mrhiGraphicsPipelineDef maskedDef = models;
    constexpr std::string_view kMaskedLabel = "rawframe.scene.models.masked";
    maskedDef.label = kMaskedLabel.data();
    maskedDef.labelLength = kMaskedLabel.size();
    maskedDef.depthCompare = mrhi_compareEqual;
    RAWFRAME_TRY(ask(maskedDef, maskedLit));
    // The translucent models: over the opaque ones and the sky,
    // tested against their depth but writing none, blended by their
    // opacity, and leaving the motion to what is behind them.
    mrhiGraphicsPipelineDef glassDef = models;
    constexpr std::string_view kGlassLabel = "rawframe.scene.translucent";
    glassDef.label = kGlassLabel.data();
    glassDef.labelLength = kGlassLabel.size();
    glassDef.colorTargets[0].blend = true;
    glassDef.colorTargets[0].color = {
        .srcFactor = mrhi_blendSrcAlpha, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
    glassDef.colorTargets[0].alpha = {
        .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
    glassDef.colorTargets[1].writeMask = 0;
    RAWFRAME_TRY(ask(glassDef, glass));
    // The sky, where no model's depth lies: a triangle over the target at
    // reversed-Z's far end, into the models' targets.
    mrhiGraphicsPipelineDef behind = mrhiDefaultGraphicsPipelineDef();
    constexpr std::string_view kSkyLabel = "rawframe.scene.sky";
    behind.label = kSkyLabel.data();
    behind.labelLength = kSkyLabel.size();
    behind.shader = skyShader;
    behind.vertexEntry = "vs";
    behind.vertexEntryLength = 2;
    behind.fragmentEntry = "fs";
    behind.fragmentEntryLength = 2;
    behind.cullMode = mrhi_cullNone;
    behind.depthStencilFormat = kDepthFormat;
    behind.depthWrite = false;
    behind.depthCompare = mrhi_compareGreaterEqual;
    behind.colorTargetCount = 2;
    behind.colorTargets[0].format = kSceneFormat;
    behind.colorTargets[1].format = kMotionFormat;
    RAWFRAME_TRY(ask(behind, sky));
    // The metering: the frame's histogram, then the exposure moved.
    for (const auto& [kEntry, kAsked] :
         {std::pair{std::string_view{"histogram"}, &histogram}, std::pair{std::string_view{"adapt"}, &adapt}}) {
        mrhiComputePipelineDef metering = mrhiDefaultComputePipelineDef();
        metering.shader = meterShader;
        metering.entry = kEntry.data();
        metering.entryLength = kEntry.size();
        RAWFRAME_TRY(ask(metering, *kAsked));
    }
    mrhiComputePipelineDef coloring = mrhiDefaultComputePipelineDef();
    constexpr std::string_view kColorsEntry = "colors";
    coloring.shader = colorsShader;
    coloring.entry = kColorsEntry.data();
    coloring.entryLength = kColorsEntry.size();
    RAWFRAME_TRY(ask(coloring, colors));
    mrhiGraphicsPipelineDef exposing = mrhiDefaultGraphicsPipelineDef();
    constexpr std::string_view kExposeLabel = "rawframe.scene.reexpose";
    exposing.label = kExposeLabel.data();
    exposing.labelLength = kExposeLabel.size();
    exposing.shader = reexposeShader;
    exposing.vertexEntry = "vs";
    exposing.vertexEntryLength = 2;
    exposing.fragmentEntry = "fs";
    exposing.fragmentEntryLength = 2;
    exposing.colorTargetCount = 1;
    exposing.colorTargets[0].format = kSceneFormat;
    exposing.colorTargets[0].blend = true;
    exposing.colorTargets[0].color = {
        .srcFactor = mrhi_blendZero, .dstFactor = mrhi_blendSrc, .operation = mrhi_blendAdd};
    exposing.colorTargets[0].alpha = {
        .srcFactor = mrhi_blendZero, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
    RAWFRAME_TRY(ask(exposing, reexpose));
    // The temporal pass: the frame and the picture before, into the
    // picture kept for the next.
    mrhiGraphicsPipelineDef resolving = mrhiDefaultGraphicsPipelineDef();
    constexpr std::string_view kTemporalLabel = "rawframe.scene.temporal";
    resolving.label = kTemporalLabel.data();
    resolving.labelLength = kTemporalLabel.size();
    resolving.shader = temporalShader;
    resolving.vertexEntry = "vs";
    resolving.vertexEntryLength = 2;
    resolving.fragmentEntry = "fs";
    resolving.fragmentEntryLength = 2;
    resolving.colorTargetCount = 1;
    resolving.colorTargets[0].format = kSceneFormat;
    RAWFRAME_TRY(ask(resolving, temporal));
    mrhiSamplerDef blendingDef = mrhiDefaultSamplerDef();
    blendingDef.magFilter = mrhi_filterLinear;
    blendingDef.minFilter = mrhi_filterLinear;
    blendingDef.mipFilter = mrhi_filterLinear;
    blendingDef.addressU = mrhi_addressClampToEdge;
    blendingDef.addressV = mrhi_addressClampToEdge;
    blendingDef.addressW = mrhi_addressClampToEdge;
    if (const mrhiResult kMade = mrhiCreateSampler(native, &blendingDef, &filteredSampler); kMade != mrhi_success) {
        return failed("the filtering sampler could not be made", kMade);
    }
    mrhiGraphicsPipelineDef picture = mrhiDefaultGraphicsPipelineDef();
    constexpr std::string_view kPictureLabel = "rawframe.scene.tonemap";
    picture.label = kPictureLabel.data();
    picture.labelLength = kPictureLabel.size();
    picture.shader = tonemapShader;
    picture.vertexEntry = "vs";
    picture.vertexEntryLength = 2;
    picture.fragmentEntry = "fs";
    picture.fragmentEntryLength = 2;
    picture.colorTargetCount = 1;
    picture.colorTargets[0].format = kPictureFormat;
    RAWFRAME_TRY(ask(picture, tonemap));
    // What the effects' pipelines are made from when a view first wants
    // them.
    prepass_ = prepass;
    shading_ = {models, maskedDef, glassDef};
    cut_ = cutDef;
    casting_ = casters;
    cutCasting_ = cutCasters;
    sky_ = behind;
    picture_ = picture;
    return {};
}

std::array<mrhiGraphicsPipelineDef, 2> surfacing(const mrhiGraphicsPipelineDef& prepass) {
    mrhiGraphicsPipelineDef surfacesDef = prepass;
    constexpr std::string_view kSurfacesLabel = "rawframe.scene.depth.surfaces";
    surfacesDef.label = kSurfacesLabel.data();
    surfacesDef.labelLength = kSurfacesLabel.size();
    surfacesDef.fragmentEntry = "normal";
    surfacesDef.fragmentEntryLength = 6;
    surfacesDef.colorTargetCount = 1;
    surfacesDef.colorTargets[0].format = kSurfaceFormat;
    mrhiGraphicsPipelineDef cutSurfacesDef = surfacesDef;
    constexpr std::string_view kCutSurfacesLabel = "rawframe.scene.depth.surfaces.masked";
    cutSurfacesDef.label = kCutSurfacesLabel.data();
    cutSurfacesDef.labelLength = kCutSurfacesLabel.size();
    cutSurfacesDef.fragmentEntry = "cutNormal";
    cutSurfacesDef.fragmentEntryLength = 9;
    return {surfacesDef, cutSurfacesDef};
}

mrhiGraphicsPipelineDef bentOf(mrhiGraphicsPipelineDef def, std::string_view label) {
    def.label = label.data();
    def.labelLength = label.size();
    def.colorTargetCount = 2;
    def.colorTargets[1].format = kBentFormat;
    return def;
}

mrhiGraphicsPipelineDef decaledOf(mrhiGraphicsPipelineDef def, std::string_view label) {
    def.label = label.data();
    def.labelLength = label.size();
    def.fragmentEntry = "fsDecaled";
    def.fragmentEntryLength = 9;
    return def;
}

result::Status Pipelines::askFor(Effect effect) {
    switch (effect) {
    case Effect::Surfaces: {
        // The prepass also leaving each point's surface, for the ambient
        // occlusion: whole, and masked.
        const auto [kSurfacesDef, kCutSurfacesDef] = surfacing(prepass_);
        RAWFRAME_TRY(ask(kSurfacesDef, surfaces));
        return ask(kCutSurfacesDef, cutSurfaces);
    }
    case Effect::MultisampledMirror: {
        const auto [kSurfacesDef, kCutSurfacesDef] = surfacing(prepass_);
        for (const auto& [kDef, kAsked] :
             {std::pair{bentOf(kSurfacesDef, "rawframe.scene.depth.surfaces.bent"), &multisampled.bentSurfaces},
              std::pair{bentOf(kCutSurfacesDef, "rawframe.scene.depth.surfaces.bent.masked"),
                        &multisampled.cutBentSurfaces}}) {
            mrhiGraphicsPipelineDef sampled = kDef;
            sampled.sampleCount = samples;
            RAWFRAME_TRY(ask(sampled, *kAsked));
        }
        return {};
    }
    case Effect::Multisampled: {
        // The models' passes taking `samples` a pixel: every
        // pipeline drawing into their targets, the same but for that.
        const auto [kSurfacesDef, kCutSurfacesDef] = surfacing(prepass_);
        const std::array<std::pair<mrhiGraphicsPipelineDef, Asked*>, 11> kSampled = {
            std::pair{prepass_, &multisampled.depth},
            std::pair{cut_, &multisampled.cutout},
            std::pair{kSurfacesDef, &multisampled.surfaces},
            std::pair{kCutSurfacesDef, &multisampled.cutSurfaces},
            std::pair{shading_[0], &multisampled.lit},
            std::pair{shading_[1], &multisampled.maskedLit},
            std::pair{shading_[2], &multisampled.glass},
            std::pair{decaledOf(shading_[0], "rawframe.scene.lit.decaled"), &multisampled.litDecaled},
            std::pair{decaledOf(shading_[1], "rawframe.scene.lit.masked.decaled"), &multisampled.maskedLitDecaled},
            std::pair{decaledOf(shading_[2], "rawframe.scene.glass.decaled"), &multisampled.glassDecaled},
            std::pair{sky_, &multisampled.sky}};
        for (const auto& [kDef, kAsked] : kSampled) {
            mrhiGraphicsPipelineDef sampled = kDef;
            sampled.sampleCount = samples;
            RAWFRAME_TRY(ask(sampled, *kAsked));
        }
        // The prepass's depth, its first sample, to one sample.
        RAWFRAME_TRY(makeShader(kResolveContainer, resolveShader));
        mrhiGraphicsPipelineDef resolve = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.depth.resolve";
        resolve.label = kLabel.data();
        resolve.labelLength = kLabel.size();
        resolve.shader = resolveShader;
        resolve.vertexEntry = "vs";
        resolve.vertexEntryLength = 2;
        resolve.fragmentEntry = "depth";
        resolve.fragmentEntryLength = 5;
        resolve.cullMode = mrhi_cullNone;
        resolve.depthStencilFormat = kDepthFormat;
        resolve.depthWrite = true;
        resolve.depthCompare = mrhi_compareAlways;
        resolve.colorTargetCount = 0;
        return ask(resolve, multisampled.resolveDepth);
    }
    case Effect::Occlusion: {
        RAWFRAME_TRY(makeShader(kOcclusionContainer, occlusionShader));
        // The ambient occlusion from the prepass's depth and surfaces, then
        // blurred, each a triangle over the target.
        for (const auto& [kEntry, kLabel, kAsked] :
             {std::tuple{std::string_view{"occlude"}, std::string_view{"rawframe.scene.occlusion"}, &occlude},
              std::tuple{
                  std::string_view{"blur"}, std::string_view{"rawframe.scene.occlusion.blur"}, &blurOcclusion}}) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.shader = occlusionShader;
            def.vertexEntry = "vs";
            def.vertexEntryLength = 2;
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargetCount = 1;
            def.colorTargets[0].format = kAmbientFormat;
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::Reflections: {
        // The prepass leaving each point's surface and the normal its
        // material bends: whole, and masked.
        const auto [kSurfacesDef, kCutSurfacesDef] = surfacing(prepass_);
        RAWFRAME_TRY(ask(bentOf(kSurfacesDef, "rawframe.scene.depth.surfaces.bent"), bentSurfaces));
        RAWFRAME_TRY(ask(bentOf(kCutSurfacesDef, "rawframe.scene.depth.surfaces.bent.masked"), cutBentSurfaces));
        RAWFRAME_TRY(makeShader(kReflectContainer, reflectShader));
        // The screen-space reflections from the prepass's depth and surfaces
        // and the picture before, a triangle over the target.
        mrhiGraphicsPipelineDef marching = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kMarchLabel = "rawframe.scene.reflections";
        marching.label = kMarchLabel.data();
        marching.labelLength = kMarchLabel.size();
        marching.shader = reflectShader;
        marching.vertexEntry = "vs";
        marching.vertexEntryLength = 2;
        marching.fragmentEntry = "march";
        marching.fragmentEntryLength = 5;
        marching.colorTargetCount = 1;
        marching.colorTargets[0].format = kReflectionFormat;
        RAWFRAME_TRY(ask(marching, march));
        return {};
    }
    case Effect::MotionBlur: {
        RAWFRAME_TRY(makeShader(kMotionContainer, motionShader));
        // The motion blur's tiles and their neighbors, then its gathering, each
        // a triangle over its target.
        for (const auto& [kEntry, kLabel, kFormat, kAsked] :
             {std::tuple{std::string_view{"tile"},
                         std::string_view{"rawframe.scene.motion.tiles"},
                         kMotionFormat,
                         &motionTiles},
              std::tuple{std::string_view{"neighbor"},
                         std::string_view{"rawframe.scene.motion.neighbors"},
                         kMotionFormat,
                         &motionNeighbors},
              std::tuple{std::string_view{"gather"},
                         std::string_view{"rawframe.scene.motion.gather"},
                         kSceneFormat,
                         &motionGather}}) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.shader = motionShader;
            def.vertexEntry = "vs";
            def.vertexEntryLength = 2;
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargetCount = 1;
            def.colorTargets[0].format = kFormat;
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::DepthOfField: {
        RAWFRAME_TRY(makeShader(kFocusContainer, focusShader));
        // The depth of field's halving and bokeh at half size, then its blend,
        // each a triangle over its target.
        for (const auto& [kEntry, kLabel, kAsked] :
             {std::tuple{
                  std::string_view{"prefilter"}, std::string_view{"rawframe.scene.focus.halved"}, &focusPrefilter},
              std::tuple{std::string_view{"bokeh"}, std::string_view{"rawframe.scene.focus.bokeh"}, &focusBokeh},
              std::tuple{
                  std::string_view{"combine"}, std::string_view{"rawframe.scene.focus.combined"}, &focusCombine}}) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.shader = focusShader;
            def.vertexEntry = "vs";
            def.vertexEntryLength = 2;
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargetCount = 1;
            def.colorTargets[0].format = kSceneFormat;
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::Bloom: {
        RAWFRAME_TRY(makeShader(kBloomContainer, bloomShader));
        RAWFRAME_TRY(makeShader(kGatherContainer, gatherShader));
        RAWFRAME_TRY(makeShader(kGlareContainer, glareShader));
        // The bloom's chain: halvings, then doublings added to the
        // level above.
        for (const auto& [kEntry, kLabel, kAsked] :
             {std::tuple{std::string_view{"first"}, std::string_view{"rawframe.scene.bloom.first"}, &bloomFirst},
              std::tuple{std::string_view{"down"}, std::string_view{"rawframe.scene.bloom.down"}, &bloomDown},
              std::tuple{std::string_view{"downSeen"}, std::string_view{"rawframe.scene.mirror.down"}, &mirrorDown},
              std::tuple{std::string_view{"up"}, std::string_view{"rawframe.scene.bloom.up"}, &bloomUp},
              std::tuple{std::string_view{"fs"}, std::string_view{"rawframe.scene.bloom.glare"}, &bloomGlare}}) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.shader = kAsked == &bloomFirst ? gatherShader : kAsked == &bloomGlare ? glareShader : bloomShader;
            def.vertexEntry = "vs";
            def.vertexEntryLength = 2;
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargetCount = 1;
            def.colorTargets[0].format = kSceneFormat;
            if (kAsked == &bloomUp || kAsked == &bloomGlare) {
                def.colorTargets[0].blend = true;
                def.colorTargets[0].color = {
                    .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOne, .operation = mrhi_blendAdd};
                def.colorTargets[0].alpha = {
                    .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendZero, .operation = mrhi_blendAdd};
            }
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::LocalExposure: {
        RAWFRAME_TRY(makeShader(kLocalContainer, localShader));
        // The pyramid's levels are the light in stops and its fifteen pictures.
        for (const auto& [kEntry, kLabel, kFormat, kAsked] :
             {std::tuple{
                  std::string_view{"first"}, std::string_view{"rawframe.scene.local.first"}, kSceneFormat, &localFirst},
              std::tuple{
                  std::string_view{"down"}, std::string_view{"rawframe.scene.local.down"}, kSceneFormat, &localDown},
              std::tuple{
                  std::string_view{"last"}, std::string_view{"rawframe.scene.local.last"}, kStopsFormat, &localLast},
              std::tuple{std::string_view{"up"}, std::string_view{"rawframe.scene.local.up"}, kStopsFormat, &localUp},
              std::tuple{std::string_view{"edges"},
                         std::string_view{"rawframe.scene.local.edges"},
                         kLiftFormat,
                         &localEdges}}) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.shader = localShader;
            def.vertexEntry = "vs";
            def.vertexEntryLength = 2;
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargetCount = 1;
            def.colorTargets[0].format = kFormat;
            if (kAsked == &localFirst || kAsked == &localDown) {
                def.colorTargetCount = 4;
                for (std::uint32_t at = 0; at < def.colorTargetCount; ++at) {
                    def.colorTargets[at].format = kSceneFormat;
                }
            }
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::Skinning: {
        // Posed models' vertices, skinned into the frame's.
        RAWFRAME_TRY(makeShader(kSkinContainer, skinShader));
        mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
        constexpr std::string_view kEntry = "skin";
        def.shader = skinShader;
        def.entry = kEntry.data();
        def.entryLength = kEntry.size();
        return ask(def, skin);
    }
    case Effect::Places: {
        // The light at the places of a light volume.
        RAWFRAME_TRY(makeShader(kPlacesContainer, placesShader));
        mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
        constexpr std::string_view kEntry = "light";
        def.shader = placesShader;
        def.entry = kEntry.data();
        def.entryLength = kEntry.size();
        return ask(def, places);
    }
    case Effect::MirrorSight: {
        // Which mirrors the view sees.
        RAWFRAME_TRY(makeShader(kSightContainer, sightShader));
        mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
        constexpr std::string_view kEntry = "look";
        def.shader = sightShader;
        def.entry = kEntry.data();
        def.entryLength = kEntry.size();
        return ask(def, mirrorLook);
    }
    case Effect::ContactShadows: {
        // The contact shadows from the prepass's depth, a triangle
        // over the target.
        RAWFRAME_TRY(makeShader(kContactContainer, contactShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.contact";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = contactShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.fragmentEntry = "shade";
        def.fragmentEntryLength = 5;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = kContactFormat;
        return ask(def, contactShade);
    }
    case Effect::Mist: {
        // The shade in the air, a column of the view's volume at a time.
        RAWFRAME_TRY(makeShader(kMistContainer, mistShader));
        mrhiComputePipelineDef def = mrhiDefaultComputePipelineDef();
        constexpr std::string_view kEntry = "gather";
        def.shader = mistShader;
        def.entry = kEntry.data();
        def.entryLength = kEntry.size();
        return ask(def, mist);
    }
    case Effect::LampShades: {
        // The lamps' soft shades, each pass a triangle over its target.
        RAWFRAME_TRY(makeShader(kShadesContainer, shadesShader));
        using Pass = std::tuple<std::string_view, std::string_view, Asked*>;
        for (const auto& [kEntry, kLabel, kAsked] : {Pass{"find", "rawframe.scene.shades.find", &shadesFind},
                                                     Pass{"even", "rawframe.scene.shades.even", &shadesEven},
                                                     Pass{"join", "rawframe.scene.shades.join", &shadesJoin},
                                                     Pass{"keep", "rawframe.scene.shades.keep", &shadesKeep}}) {
            mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.shader = shadesShader;
            def.vertexEntry = "vs";
            def.vertexEntryLength = 2;
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargetCount = 1;
            def.colorTargets[0].format = kAsked == &shadesKeep ? kMotionFormat : kSceneFormat;
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::Decals: {
        // A decal's texture into one mip of its layer of the atlas.
        RAWFRAME_TRY(makeShader(kDecalContainer, decalShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.decals.fill";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = decalShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.fragmentEntry = "fill";
        def.fragmentEntryLength = 4;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = kPictureFormat;
        RAWFRAME_TRY(ask(def, decalFill));
        constexpr std::string_view kNormalLabel = "rawframe.scene.decals.fill.normal";
        def.label = kNormalLabel.data();
        def.labelLength = kNormalLabel.size();
        def.fragmentEntry = "lean";
        RAWFRAME_TRY(ask(def, decalNormalFill));
        // The lit, masked, and translucent models under the decals.
        constexpr std::array<std::string_view, 3> kLabels = {
            "rawframe.scene.lit.decaled", "rawframe.scene.lit.masked.decaled", "rawframe.scene.glass.decaled"};
        const std::array<Asked*, 3> kDecaled = {&litDecaled, &maskedLitDecaled, &glassDecaled};
        for (std::size_t at = 0; at < kDecaled.size(); ++at) {
            RAWFRAME_TRY(ask(decaledOf(shading_[at], kLabels[at]), *kDecaled[at]));
        }
        return {};
    }
    case Effect::Probes: {
        // A probe's picture into one face's mip of its cube of the atlas.
        RAWFRAME_TRY(makeShader(kProbeContainer, probeShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.probes.fill";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = probeShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.fragmentEntry = "fill";
        def.fragmentEntryLength = 4;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = kProbeFormat;
        return ask(def, probeFill);
    }
    case Effect::Skies: {
        // The sky between two pictures, one face of a level at a time.
        RAWFRAME_TRY(makeShader(kSkiesContainer, skiesShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.skies.blend";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = skiesShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.fragmentEntry = "blend";
        def.fragmentEntryLength = 5;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = kProbeFormat;
        return ask(def, skyBlend);
    }
    case Effect::ClearSky: {
        // A clear sky from its dome, one face of a level at a time.
        RAWFRAME_TRY(makeShader(kClearContainer, clearShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.skies.clear";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = clearShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.fragmentEntry = "draw";
        def.fragmentEntryLength = 4;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = kProbeFormat;
        return ask(def, skyClear);
    }
    case Effect::Land: {
        // The land's shadow: a map of heights, and the ways toward the sun
        // looked along over it.
        RAWFRAME_TRY(makeShader(kLandContainer, landShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        def.shader = landShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.colorTargetCount = 1;
        for (const auto& [kLabel, kEntry, kFormat, kAsked] :
             {std::tuple{
                  std::string_view{"rawframe.scene.land.seed"}, std::string_view{"seed"}, kLandHeightFormat, &landSeed},
              std::tuple{
                  std::string_view{"rawframe.scene.land.begin"}, std::string_view{"begin"}, kLandFormat, &landBegin},
              std::tuple{
                  std::string_view{"rawframe.scene.land.reach"}, std::string_view{"reach"}, kLandFormat, &landReach}}) {
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.fragmentEntry = kEntry.data();
            def.fragmentEntryLength = kEntry.size();
            def.colorTargets[0].format = kFormat;
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        return {};
    }
    case Effect::KeptShadows: {
        RAWFRAME_TRY(makeShader(kKeptContainer, keptShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kEmptyLabel = "rawframe.scene.shadows.empty";
        def.label = kEmptyLabel.data();
        def.labelLength = kEmptyLabel.size();
        def.shader = keptShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.cullMode = mrhi_cullNone;
        def.depthStencilFormat = kShadowFormat;
        def.depthWrite = true;
        def.depthCompare = mrhi_compareAlways;
        def.colorTargetCount = 0;
        RAWFRAME_TRY(ask(def, keptEmpty));
        constexpr std::string_view kRestoreLabel = "rawframe.scene.shadows.restore";
        def.label = kRestoreLabel.data();
        def.labelLength = kRestoreLabel.size();
        def.fragmentEntry = "restore";
        def.fragmentEntryLength = 7;
        return ask(def, keptRestore);
    }
    case Effect::PostProcess: {
        RAWFRAME_TRY(makeShader(kPostContainer, postShader));
        // A post process over the chain's light, or over the picture;
        // and the picture graded only, from the picture's shader.
        mrhiGraphicsPipelineDef def = picture_;
        def.shader = postShader;
        for (const auto& [kLabel, kFormat, kAsked] :
             {std::tuple{std::string_view{"rawframe.scene.post.linear"}, kSceneFormat, &postLinear},
              std::tuple{std::string_view{"rawframe.scene.post.display"}, kPictureFormat, &postDisplay}}) {
            def.label = kLabel.data();
            def.labelLength = kLabel.size();
            def.colorTargets[0].format = kFormat;
            RAWFRAME_TRY(ask(def, *kAsked));
        }
        mrhiGraphicsPipelineDef graded = picture_;
        constexpr std::string_view kGradeLabel = "rawframe.scene.grade";
        graded.label = kGradeLabel.data();
        graded.labelLength = kGradeLabel.size();
        graded.colorTargets[0].format = kSceneFormat;
        return ask(graded, grade);
    }
    case Effect::Overlay: {
        // The overlay's pieces, premultiplied, each blended over those
        // before into its target; then the target over the picture.
        RAWFRAME_TRY(makeShader(kOverlayContainer, overlayShader));
        mrhiGraphicsPipelineDef def = mrhiDefaultGraphicsPipelineDef();
        constexpr std::string_view kLabel = "rawframe.scene.overlay";
        def.label = kLabel.data();
        def.labelLength = kLabel.size();
        def.shader = overlayShader;
        def.vertexEntry = "vs";
        def.vertexEntryLength = 2;
        def.fragmentEntry = "fs";
        def.fragmentEntryLength = 2;
        def.cullMode = mrhi_cullNone;
        def.sampleCount = overlaySamples;
        def.colorTargetCount = 1;
        def.colorTargets[0].format = kPictureFormat;
        def.colorTargets[0].blend = true;
        def.colorTargets[0].color = {
            .srcFactor = mrhi_blendOne, .dstFactor = mrhi_blendOneMinusSrcAlpha, .operation = mrhi_blendAdd};
        def.colorTargets[0].alpha = def.colorTargets[0].color;
        RAWFRAME_TRY(ask(def, overlay));
        RAWFRAME_TRY(makeShader(kOverlaidContainer, overlaidShader));
        constexpr std::string_view kOverLabel = "rawframe.scene.overlay.over";
        def.label = kOverLabel.data();
        def.labelLength = kOverLabel.size();
        def.shader = overlaidShader;
        def.fragmentEntry = "over";
        def.fragmentEntryLength = 4;
        def.sampleCount = 1;
        return ask(def, overlaid);
    }
    case Effect::Fxaa: {
        RAWFRAME_TRY(makeShader(kFxaaContainer, fxaaShader));
        // FXAA: the tonemapped picture into the frame's.
        mrhiGraphicsPipelineDef smoothed = picture_;
        constexpr std::string_view kFxaaLabel = "rawframe.scene.fxaa";
        smoothed.label = kFxaaLabel.data();
        smoothed.labelLength = kFxaaLabel.size();
        smoothed.shader = fxaaShader;
        return ask(smoothed, fxaa);
    }
    }
    return {};
}

result::Result<bool> Pipelines::answered(std::initializer_list<Asked*> pipelines) {
    bool all = true;
    for (Asked* asked : pipelines) {
        if (!asked->ready) {
            if (const auto kAnswer = device->answer(asked->request)) {
                if (!kAnswer->has_value()) {
                    return std::unexpected<result::Error>{kAnswer->error().clone()};
                }
                asked->ready = true;
            }
        }
        all = all && asked->ready;
    }
    return all;
}

result::Result<bool> Pipelines::ready() {
    return answered({&casting,
                     &cutCasting,
                     &depth,
                     &cutout,
                     &lit,
                     &maskedLit,
                     &glass,
                     &sky,
                     &histogram,
                     &adapt,
                     &reexpose,
                     &temporal,
                     &colors,
                     &tonemap});
}

result::Result<bool> Pipelines::wanted(Effect effect) {
    std::optional<result::Error>& refusal = refusals_[static_cast<std::size_t>(effect)];
    if (!refusal.has_value()) {
        result::Result<bool> made = asked(effect);
        if (made.has_value()) {
            return made;
        }
        refusal = std::move(made).error();
    }
    return std::unexpected<result::Error>{refusal->clone()};
}

result::Result<bool> Pipelines::asked(Effect effect) {
    const auto kAt = static_cast<std::size_t>(effect);
    if (!asked_[kAt]) {
        asked_[kAt] = true;
        RAWFRAME_TRY(askFor(effect));
    }
    switch (effect) {
    case Effect::Surfaces:
        return answered({&surfaces, &cutSurfaces});
    case Effect::Occlusion:
        return answered({&occlude, &blurOcclusion});
    case Effect::Reflections:
        return answered({&march, &bentSurfaces, &cutBentSurfaces});
    case Effect::MotionBlur:
        return answered({&motionTiles, &motionNeighbors, &motionGather});
    case Effect::DepthOfField:
        return answered({&focusPrefilter, &focusBokeh, &focusCombine});
    case Effect::Bloom:
        return answered({&bloomFirst, &bloomDown, &mirrorDown, &bloomUp, &bloomGlare});
    case Effect::LocalExposure:
        return answered({&localFirst, &localDown, &localLast, &localUp, &localEdges});
    case Effect::Fxaa:
        return answered({&fxaa});
    case Effect::Overlay:
        return answered({&overlay, &overlaid});
    case Effect::PostProcess:
        return answered({&postLinear, &postDisplay, &grade});
    case Effect::ContactShadows:
        return answered({&contactShade});
    case Effect::Mist:
        return answered({&mist});
    case Effect::LampShades:
        return answered({&shadesFind, &shadesEven, &shadesJoin, &shadesKeep});
    case Effect::Skinning:
        return answered({&skin});
    case Effect::Places:
        return answered({&places});
    case Effect::Decals:
        return answered({&decalFill, &decalNormalFill, &litDecaled, &maskedLitDecaled, &glassDecaled});
    case Effect::Probes:
        return answered({&probeFill});
    case Effect::Skies:
        return answered({&skyBlend});
    case Effect::ClearSky:
        return answered({&skyClear});
    case Effect::MultisampledMirror:
        return answered({&multisampled.bentSurfaces, &multisampled.cutBentSurfaces});
    case Effect::MirrorSight:
        return answered({&mirrorLook});
    case Effect::Land:
        return answered({&landSeed, &landBegin, &landReach});
    case Effect::KeptShadows:
        return answered({&keptEmpty, &keptRestore});
    case Effect::Multisampled: {
        Multisampled& sampled = multisampled;
        return answered({&sampled.depth,
                         &sampled.cutout,
                         &sampled.surfaces,
                         &sampled.cutSurfaces,
                         &sampled.lit,
                         &sampled.maskedLit,
                         &sampled.glass,
                         &sampled.litDecaled,
                         &sampled.maskedLitDecaled,
                         &sampled.glassDecaled,
                         &sampled.sky,
                         &sampled.resolveDepth});
    }
    }
    return false;
}

} // namespace rawframe::render_scene_gpu
