#include "colors.h"

#include "tables.h"

#include <array>
#include <maul-rhi/encoder.h>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

/// Whether a volume that holds `held` is what `asked` shows too. A table may be
/// another under the same name, so what it has a part in is never held.
bool shows(const PictureBlock& held, const PictureBlock& asked) noexcept {
    return held.tonemapper == asked.tonemapper && held.display[1] == 0 && asked.display[1] == 0;
}

} // namespace

Colors::Colors(mrhiDevice* native) noexcept : native_(native) {
}

Colors::~Colors() {
    // Maul RHI retires what a frame still uses once the frame is done.
    if (native_ != nullptr && texture_.index1 != 0) {
        static_cast<void>(mrhiDestroyTexture(native_, texture_));
    }
}

result::Status Colors::declare(const PictureBlock& block, mrhiResourceId blockResource, mrhiResourceId table) {
    block_ = blockResource;
    table_ = table;
    pass_.reset();
    if (texture_.index1 == 0) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.kind = mrhi_texture3d;
        def.format = mrhi_formatRgba16Float;
        def.width = kSide;
        def.height = kSide;
        def.depthOrLayers = kSide;
        def.usage = mrhi_textureSampled | mrhi_textureStorage;
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, &texture_); kMade != mrhi_success) {
            return failed("the volume of colors could not be made", kMade);
        }
    }
    if (const mrhiResult kImported = mrhiImportTexture(native_, texture_, &volume_); kImported != mrhi_success) {
        return failed("the volume of colors could not join the frame", kImported);
    }
    fills_ = !held_.has_value() || !shows(*held_, block);
    if (fills_) {
        held_ = block;
    }
    return {};
}

mrhiResourceId Colors::volume() const noexcept {
    return volume_;
}

result::Status Colors::addPass() {
    if (!fills_) {
        return {};
    }
    const std::array<mrhiAccess, 3> kAccesses = {wholeOf(volume_, mrhi_accessStorageWrite),
                                                 wholeOf(block_, mrhi_accessUniform),
                                                 wholeOf(table_, mrhi_accessSampled)};
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = kAccesses.data();
    def.accessCount = static_cast<std::uint32_t>(kAccesses.size());
    if (timer_ != nullptr) {
        timer_->time(def, "colors");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass_.emplace()); kAdded != mrhi_success) {
        return failed("the volume of colors could not be worked out", kAdded);
    }
    return {};
}

result::Status Colors::record(const Pipelines& pipelines) {
    if (!pass_.has_value()) {
        return {};
    }
    std::array<mrhiBinding, 4> bindings = {textureAt(0, volume_),
                                           bufferAt(1, block_, sizeof(PictureBlock)),
                                           textureAt(2, table_),
                                           samplerAt(3, pipelines.filteredSampler)};
    bindings[0].viewKind = mrhi_texture3d;
    bindings[0].range.mipCount = 1;
    bindings[2].viewKind = mrhi_texture3d;
    constexpr std::uint32_t kGroups = kSide / kGroup;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, *pass_)) != mrhi_success ||
        (outcome = mrhiPass_SetComputePipeline(native_, *pass_, pipelines.colors.compute)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, *pass_, 0, bindings.data(), bindings.size())) != mrhi_success ||
        (outcome = mrhiPass_Dispatch(native_, *pass_, kGroups, kGroups, kGroups)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, *pass_)) != mrhi_success) {
        return failed("the volume of colors could not be recorded", outcome);
    }
    return {};
}

void Colors::ended(bool submitted) noexcept {
    if (fills_ && !submitted) {
        held_.reset();
    }
    fills_ = false;
    pass_.reset();
}

} // namespace rawframe::render_scene_gpu
