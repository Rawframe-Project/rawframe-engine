#include "mist.h"

#include "environment.h"
#include "tables.h"
#include "windows.h"

#include <maul-rhi/encoder.h>
#include <maul-rhi/resources.h>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind, mrhiTextureAspect aspect = {}) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = aspect}};
}

/// The volume's cells across, down and along, and how many a group gathers
/// (`mist.slang`).
constexpr std::array<std::uint32_t, 3> kCells = {128, 72, 32};
constexpr std::uint32_t kGroup = 8;

/// The light the air scatters where the sun does not reach it, every way alike, and how
/// much of the sun there is to miss.
std::array<float, 4> shadeOf(const render_scene::SceneFrame& frame, const FrameBlock& block) noexcept {
    const std::array<float, 3> kLight = lightInShade(block, underClouds(frame.lights, block).sky, frame.lights.ground);
    const std::array<float, 3>& kAlbedo = frame.air.albedo;
    return {kAlbedo[0] * kLight[0],
            kAlbedo[1] * kLight[1],
            kAlbedo[2] * kLight[2],
            LandShadow::discOf(frame) * frame.lights.sunThrough};
}

} // namespace

MistPass::MistPass(mrhiDevice* native) noexcept : native_(native) {
}

MistPass::~MistPass() {
    // Maul RHI retires what a frame still uses once the frame is done.
    for (const mrhiTextureId kVolume : volumes_) {
        if (native_ != nullptr && kVolume.index1 != 0) {
            static_cast<void>(mrhiDestroyTexture(native_, kVolume));
        }
    }
}

bool MistPass::wanted(const render_scene::SceneFrame& frame) noexcept {
    return frame.air.enabled && LandShadow::discOf(frame) > 0 && (frame.shadows.count > 0 || LandShadow::wanted(frame));
}

result::Status MistPass::declare(const render_scene::SceneFrame& frame,
                                 bool made,
                                 const LandShadow& land,
                                 FrameBlock& block,
                                 bool reused,
                                 std::vector<mrhiAccess>& writes) {
    enabled_ = wanted(frame) && made;
    if (!enabled_) {
        return {};
    }
    block.air.shade = shadeOf(frame, block);
    block_ = MistBlock{.toPoint = inverseOf(block.viewProjection),
                       .cascades = block.cascades,
                       .cascadeFar = block.cascadeFar,
                       .shadow = block.shadow,
                       .forward = block.forward,
                       .before = block.previous,
                       .asked = {frame.temporal.jitter[0] + 0.5F,
                                 frame.temporal.jitter[1] + 0.5F,
                                 frame.temporal.jitter[0] + 0.5F,
                                 reused && ready_ ? 1.0F : 0.0F},
                       .air = block.air};
    if (land.enabled()) {
        block_.eye = land.placeOf(frame.eye);
        block_.land = {frame.lights.sunWidth, land.cell(), 0, 0};
    }
    writing_ = ready_ ? 1 - last_ : 0;
    for (mrhiTextureId& volume : volumes_) {
        if (volume.index1 != 0) {
            continue;
        }
        mrhiTextureDef volumeDef = mrhiDefaultTextureDef();
        volumeDef.kind = mrhi_texture3d;
        volumeDef.format = mrhi_formatRgba16Float;
        volumeDef.width = kCells[0];
        volumeDef.height = kCells[1];
        volumeDef.depthOrLayers = kCells[2];
        volumeDef.usage = mrhi_textureSampled | mrhi_textureStorage;
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &volumeDef, &volume); kMade != mrhi_success) {
            return failed("the mist's volume could not be made", kMade);
        }
    }
    for (const auto& [kVolume, kInto] :
         {std::pair{volumes_.at(writing_), &gathered_}, std::pair{volumes_.at(1 - writing_), &before_}}) {
        if (const mrhiResult kImported = mrhiImportTexture(native_, kVolume, kInto); kImported != mrhi_success) {
            return failed("the mist's volume could not join the frame", kImported);
        }
    }
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = sizeof(MistBlock);
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, &blockResource_); kOutcome != mrhi_success) {
        return failed("the mist's view could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(blockResource_, mrhi_accessCopyDestination));
    return {};
}

bool MistPass::enabled() const noexcept {
    return enabled_;
}

mrhiResourceId MistPass::gathered() const noexcept {
    return gathered_;
}

result::Status MistPass::addPass(mrhiResourceId sunMap, const LandShadow& land, mrhiResourceId none) {
    if (!enabled_) {
        return {};
    }
    sunMap_ = sunMap;
    reaches_ = land.enabled() ? land.map() : none;
    const std::array<mrhiAccess, 5> kAccesses = {wholeOf(blockResource_, mrhi_accessUniform),
                                                 wholeOf(sunMap_, mrhi_accessSampled, mrhi_aspectDepthOnly),
                                                 wholeOf(reaches_, mrhi_accessSampled),
                                                 wholeOf(before_, mrhi_accessSampled),
                                                 wholeOf(gathered_, mrhi_accessStorageWrite)};
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = kAccesses.data();
    def.accessCount = static_cast<std::uint32_t>(kAccesses.size());
    if (timer_ != nullptr) {
        timer_->time(def, "mist");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass_); kAdded != mrhi_success) {
        return failed("the mist's pass could not be added", kAdded);
    }
    return {};
}

result::Status MistPass::write(mrhiPassId upload) {
    if (!enabled_) {
        return {};
    }
    if (const mrhiResult kWritten =
            mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, &block_, sizeof(MistBlock));
        kWritten != mrhi_success) {
        return failed("the mist's view could not be written", kWritten);
    }
    return {};
}

result::Status MistPass::record(const Pipelines& pipelines) {
    if (!enabled_) {
        return {};
    }
    std::array<mrhiBinding, 7> bindings = {bufferAt(0, blockResource_, sizeof(MistBlock)),
                                           depthAt(1, sunMap_),
                                           samplerAt(2, pipelines.shadowSampler),
                                           textureAt(3, reaches_),
                                           volumeAt(4, gathered_),
                                           volumeAt(5, before_),
                                           samplerAt(6, pipelines.filteredSampler)};
    bindings[4].range.mipCount = 1;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass_)) != mrhi_success ||
        (outcome = mrhiPass_SetComputePipeline(native_, pass_, pipelines.mist.compute)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, pass_, 0, bindings.data(), bindings.size())) != mrhi_success ||
        (outcome = mrhiPass_Dispatch(native_, pass_, kCells[0] / kGroup, (kCells[1] + kGroup - 1) / kGroup, 1)) !=
            mrhi_success ||
        (outcome = mrhiPass_End(native_, pass_)) != mrhi_success) {
        return failed("the mist could not be gathered", outcome);
    }
    return {};
}

void MistPass::ended(bool submitted) noexcept {
    // A frame that was dropped gathered nothing: the volume kept is still whole.
    if (!submitted) {
        return;
    }
    ready_ = enabled_;
    if (ready_) {
        last_ = writing_;
    }
}

} // namespace rawframe::render_scene_gpu
