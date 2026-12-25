#include "skies.h"

#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <array>
#include <maul-rhi/encoder.h>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

} // namespace

SkyMix::SkyMix(mrhiDevice* native) noexcept : native_(native) {
}

SkyMix::~SkyMix() {
    // Maul RHI retires what a frame still uses once the frame is done.
    if (native_ != nullptr && texture_.index1 != 0) {
        static_cast<void>(mrhiDestroyTexture(native_, texture_));
    }
}

result::Status SkyMix::declare(const SkyMixture* asked, mrhiResourceId from, mrhiResourceId to) {
    cube_ = {};
    draws_ = false;
    passes_.clear();
    if (asked == nullptr) {
        return {};
    }
    if (asked->side != side_ || asked->levels != levels_) {
        if (texture_.index1 != 0) {
            static_cast<void>(mrhiDestroyTexture(native_, texture_));
            texture_ = {};
        }
        held_ = {};
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kProbeFormat;
        def.width = asked->side;
        def.height = asked->side;
        def.kind = mrhi_textureCube;
        def.depthOrLayers = 6;
        def.mipLevels = asked->levels;
        def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, &texture_); kMade != mrhi_success) {
            side_ = 0;
            return failed("the sky between two pictures could not be made", kMade);
        }
        side_ = asked->side;
        levels_ = asked->levels;
    }
    if (const mrhiResult kImported = mrhiImportTexture(native_, texture_, &cube_); kImported != mrhi_success) {
        return failed("the sky between two pictures could not join the frame", kImported);
    }
    draws_ = *asked != held_;
    asked_ = *asked;
    from_ = from;
    to_ = to;
    return {};
}

mrhiResourceId SkyMix::cube() const noexcept {
    return cube_;
}

result::Status SkyMix::addPasses() {
    if (!draws_) {
        return {};
    }
    const std::array<mrhiAccess, 2> kSources = {wholeOf(from_, mrhi_accessSampled), wholeOf(to_, mrhi_accessSampled)};
    for (std::uint32_t level = 0; level < asked_.levels; ++level) {
        for (std::uint32_t face = 0; face < 6; ++face) {
            mrhiPassDef def = mrhiDefaultPassDef();
            def.colorTargets[0].resource = cube_;
            def.colorTargets[0].mip = level;
            def.colorTargets[0].layer = face;
            def.colorTargets[0].load = mrhi_loadDiscard;
            def.colorTargets[0].store = mrhi_storeKeep;
            def.colorTargetCount = 1;
            def.accesses = kSources.data();
            def.accessCount = static_cast<std::uint32_t>(kSources.size());
            if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &passes_.emplace_back()); kAdded != mrhi_success) {
                return failed("the sky between two pictures could not be drawn into", kAdded);
            }
        }
    }
    return {};
}

result::Status SkyMix::record(const Pipelines& pipelines) {
    const std::array<mrhiBinding, 3> kBindings = {
        cubeAt(0, from_),
        cubeAt(1, to_),
        samplerAt(2, pipelines.materialSamplers[samplerOf(material::Filter::Linear, material::Address::Clamp)])};
    for (std::uint32_t at = 0; at < passes_.size(); ++at) {
        const mrhiPassId kPass = passes_[at];
        // The share, the level and the face, as the shader reads its first
        // instance.
        const std::uint32_t kInstance = (asked_.share * 256) + (at / 6 * 8) + (at % 6);
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, kPass)) != mrhi_success ||
            (outcome = base::rfCall(base::RfCount::Pipelines,
                                    [&] {
                                        return mrhiPass_SetGraphicsPipeline(
                                            native_, kPass, pipelines.skyBlend.pipeline);
                                    })) != mrhi_success ||
            (outcome = base::rfCall(base::RfCount::Tables,
                                    [&] {
                                        return mrhiPass_SetBindings(
                                            native_, kPass, 0, kBindings.data(), kBindings.size());
                                    })) != mrhi_success ||
            (outcome = mrhiPass_Draw(native_, kPass, 3, 1, 0, kInstance)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, kPass)) != mrhi_success) {
            return failed("the sky between two pictures could not be drawn", outcome);
        }
    }
    return {};
}

void SkyMix::ended(bool submitted) noexcept {
    if (draws_) {
        held_ = submitted ? asked_ : SkyMixture{};
    }
    draws_ = false;
    passes_.clear();
}

} // namespace rawframe::render_scene_gpu
