#include "reflection.h"

#include "environment.h"
#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <maul-rhi/encoder.h>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

} // namespace

ReflectionPass::ReflectionPass(mrhiDevice* native) noexcept : native_(native) {
}

result::Status ReflectionPass::declare(const render_scene::SceneFrame& frame,
                                       bool made,
                                       const FrameBlock& block,
                                       mrhiResourceId before,
                                       const MirrorSeen* mirror,
                                       mrhiResourceId white,
                                       std::uint32_t width,
                                       std::uint32_t height,
                                       std::vector<mrhiAccess>& writes) {
    const bool kFollows = frame.reflections.enabled && before.index1 != 0;
    enabled_ = made && (kFollows || mirror != nullptr);
    if (!enabled_) {
        return {};
    }
    before_ = kFollows ? before : white;
    mirrored_ = mirror != nullptr ? mirror->picture : white;
    mirroredDepth_ = mirror != nullptr ? mirror->depth : mrhiResourceId{};
    // The near plane, where the projection keeps it (reversed-Z).
    block_ = ReflectionBlock{.toPoint = inverseOf(block.viewProjection),
                             .viewProjection = block.viewProjection,
                             .previous = block.previous,
                             .settings = {frame.reflections.distance,
                                          frame.projection[14],
                                          kFollows ? 1.0F : 0.0F,
                                          mirror != nullptr ? 1.0F + mirror->waves : 0.0F},
                             .air = block.air};
    if (mirror != nullptr) {
        block_.mirror = mirror->viewProjection;
        block_.mirrorToPoint = mirror->toPoint;
        block_.surface = mirror->surface;
        block_.shift = {mirror->shift[0], mirror->shift[1], mirror->shift[2], static_cast<float>(mirror->levels)};
        block_.window = mirror->window;
        // Another each frame, where a later pass smooths over the frames.
        if (frame.temporal.enabled) {
            block_.turned = {frame.temporal.jitter[0] + 0.5F, 1, 0, 0};
        }
        block_.turned[2] = mirror->share;
    }
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.format = kReflectionFormat;
    def.width = width;
    def.height = height;
    if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &reflected_); kDeclared != mrhi_success) {
        return failed("the reflections' target could not be declared", kDeclared);
    }
    mrhiBufferDef blockDef = mrhiDefaultBufferDef();
    blockDef.size = sizeof(ReflectionBlock);
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &blockDef, &blockResource_); kOutcome != mrhi_success) {
        return failed("the reflections' view could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(blockResource_, mrhi_accessCopyDestination));
    return {};
}

bool ReflectionPass::enabled() const noexcept {
    return enabled_;
}

mrhiResourceId ReflectionPass::reflected() const noexcept {
    return reflected_;
}

result::Status ReflectionPass::addPasses(
    mrhiResourceId depth, mrhiResourceId solid, mrhiResourceId surfaces, mrhiResourceId bent, mrhiResourceId exposure) {
    if (!enabled_) {
        return {};
    }
    depth_ = depth;
    solid_ = solid;
    surfaces_ = surfaces;
    bent_ = bent;
    exposure_ = exposure;
    if (mirroredDepth_.index1 == 0) {
        mirroredDepth_ = depth;
    }
    const auto kDepth = [](mrhiResourceId resource) {
        return mrhiAccess{.resource = resource,
                          .kind = mrhi_accessSampled,
                          .range = {.baseMip = 0,
                                    .mipCount = MRHI_REMAINING,
                                    .baseLayer = 0,
                                    .layerCount = 1,
                                    .aspect = mrhi_aspectDepthOnly}};
    };
    // One picture is named once, whatever it stands for.
    std::vector<mrhiAccess> reads = {kDepth(depth_),
                                     wholeOf(surfaces_, mrhi_accessSampled),
                                     wholeOf(bent_, mrhi_accessSampled),
                                     wholeOf(before_, mrhi_accessSampled),
                                     wholeOf(exposure_, mrhi_accessStorageRead),
                                     wholeOf(blockResource_, mrhi_accessUniform)};
    if (mirrored_.index1 != before_.index1) {
        reads.push_back(wholeOf(mirrored_, mrhi_accessSampled));
    }
    if (mirroredDepth_.index1 != depth_.index1) {
        reads.push_back(kDepth(mirroredDepth_));
    }
    if (solid_.index1 != depth_.index1) {
        reads.push_back(kDepth(solid_));
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    def.colorTargets[0].resource = reflected_;
    def.colorTargets[0].load = mrhi_loadDiscard;
    def.colorTargets[0].store = mrhi_storeKeep;
    def.colorTargetCount = 1;
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    if (timer_ != nullptr) {
        timer_->time(def, "reflection");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass_); kAdded != mrhi_success) {
        return failed("the reflections' pass could not be added", kAdded);
    }
    return {};
}

result::Status ReflectionPass::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        enabled_ && (outcome = mrhiPass_WriteBuffer(
                         native_, upload, blockResource_, 0, &block_, sizeof(ReflectionBlock))) != mrhi_success) {
        return failed("the reflections' view could not be written", outcome);
    }
    return {};
}

result::Status ReflectionPass::record(const Pipelines& pipelines) {
    if (!enabled_) {
        return {};
    }
    const std::array<mrhiBinding, 10> kBindings = {depthAt(0, depth_),
                                                   textureAt(1, surfaces_),
                                                   textureAt(2, before_),
                                                   samplerAt(3, pipelines.filteredSampler),
                                                   bufferAt(4, blockResource_, sizeof(ReflectionBlock)),
                                                   textureAt(5, bent_),
                                                   textureAt(6, mirrored_),
                                                   depthAt(7, mirroredDepth_),
                                                   bufferAt(8, exposure_, sizeof(ExposureBlock)),
                                                   depthAt(9, solid_)};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass_)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Pipelines,
                                [&] {
                                    return mrhiPass_SetGraphicsPipeline(native_, pass_, pipelines.march.pipeline);
                                })) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(native_, pass_, 0, kBindings.data(), kBindings.size());
                                })) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, pass_, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, pass_)) != mrhi_success) {
        return failed("the reflections could not be drawn", outcome);
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
