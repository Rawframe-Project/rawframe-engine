#include "bloom.h"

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

} // namespace

BloomPass::BloomPass(mrhiDevice* native) noexcept : native_(native) {
}

result::Status BloomPass::declare(const render_scene::SceneFrame& frame,
                                  bool made,
                                  std::uint32_t width,
                                  std::uint32_t height,
                                  std::vector<mrhiAccess>& writes) {
    levels_.clear();
    down_.clear();
    up_.clear();
    enabled_ = frame.bloom.enabled && made;
    if (!enabled_) {
        return {};
    }
    // The first level a quarter of the target's sides, then halved while
    // both sides stay at least two texels, so that the glow goes on as far as
    // the picture does.
    std::uint32_t across = (width + 1) / 2;
    std::uint32_t down = (height + 1) / 2;
    while (across >= 4 && down >= 4) {
        across = (across + 1) / 2;
        down = (down + 1) / 2;
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kSceneFormat;
        def.width = across;
        def.height = down;
        mrhiResourceId level{};
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &level); kDeclared != mrhi_success) {
            return failed("the bloom's levels could not be declared", kDeclared);
        }
        levels_.push_back(level);
    }
    enabled_ = !levels_.empty();
    if (!enabled_) {
        return {};
    }
    block_ = GatherBlock{.threshold = {frame.bloom.threshold, 0, 0, 0}};
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = sizeof(GatherBlock);
    if (const mrhiResult kDeclared = mrhiDeclareBuffer(native_, &def, &blockResource_); kDeclared != mrhi_success) {
        return failed("the bloom's threshold could not be declared", kDeclared);
    }
    writes.push_back(wholeOf(blockResource_, mrhi_accessCopyDestination));
    return {};
}

result::Status BloomPass::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        enabled_ && (outcome = mrhiPass_WriteBuffer(
                         native_, upload, blockResource_, 0, &block_, sizeof(GatherBlock))) != mrhi_success) {
        return failed("the bloom's threshold could not be written", outcome);
    }
    return {};
}

bool BloomPass::enabled() const noexcept {
    return enabled_;
}

mrhiResourceId BloomPass::spread() const noexcept {
    return levels_.empty() ? mrhiResourceId{} : levels_[finest()];
}

std::size_t BloomPass::levels() const noexcept {
    return levels_.size() - finest();
}

std::size_t BloomPass::finest() const noexcept {
    return levels_.size() > kBloomLevels ? levels_.size() - kBloomLevels : 0;
}

result::Status BloomPass::addPasses(mrhiResourceId scene) {
    if (!enabled_) {
        return {};
    }
    const auto kAdd = [this](mrhiResourceId from,
                             mrhiResourceId into,
                             bool adding,
                             std::vector<mrhiPassId>& passes) -> result::Status {
        // The first level reads the threshold too.
        const std::array<mrhiAccess, 2> kReads = {wholeOf(from, mrhi_accessSampled),
                                                  wholeOf(blockResource_, mrhi_accessUniform)};
        mrhiPassDef def = mrhiDefaultPassDef();
        def.colorTargets[0].resource = into;
        def.colorTargets[0].load = adding ? mrhi_loadKeep : mrhi_loadDiscard;
        def.colorTargets[0].store = mrhi_storeKeep;
        def.colorTargetCount = 1;
        def.accesses = kReads.data();
        def.accessCount = &passes == &down_ && down_.empty() ? 2 : 1;
        mrhiPassId made{};
        if (timer_ != nullptr) {
            timer_->time(def, "bloom");
        }
        if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &made); kAdded != mrhi_success) {
            return failed("the bloom's passes could not be added", kAdded);
        }
        passes.push_back(made);
        return {};
    };
    for (std::size_t at = 0; at < levels_.size(); ++at) {
        RAWFRAME_TRY(kAdd(at == 0 ? scene : levels_[at - 1], levels_[at], false, down_));
    }
    for (std::size_t at = levels_.size() - 1; at > finest(); --at) {
        RAWFRAME_TRY(kAdd(levels_[at], levels_[at - 1], true, up_));
    }
    return {};
}

result::Status BloomPass::record(const Pipelines& pipelines, mrhiResourceId scene) {
    if (!enabled_) {
        return {};
    }
    const auto kDraw = [this,
                        &pipelines](mrhiPassId pass, const Asked& pipeline, mrhiResourceId from) -> result::Status {
        const std::array<mrhiBinding, 3> kBindings = {textureAt(0, from),
                                                      samplerAt(1, pipelines.filteredSampler),
                                                      bufferAt(2, blockResource_, sizeof(GatherBlock))};
        const std::uint32_t kBound = &pipeline == &pipelines.bloomFirst ? 3 : 2;
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, pass)) != mrhi_success ||
            (outcome = mrhiPass_SetGraphicsPipeline(native_, pass, pipeline.pipeline)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native_, pass, 0, kBindings.data(), kBound)) != mrhi_success ||
            (outcome = mrhiPass_Draw(native_, pass, 3, 1, 0, 0)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, pass)) != mrhi_success) {
            return failed("the bloom could not be drawn", outcome);
        }
        return {};
    };
    for (std::size_t at = 0; at < down_.size(); ++at) {
        RAWFRAME_TRY(
            kDraw(down_[at], at == 0 ? pipelines.bloomFirst : pipelines.bloomDown, at == 0 ? scene : levels_[at - 1]));
    }
    for (std::size_t at = 0; at < up_.size(); ++at) {
        RAWFRAME_TRY(kDraw(up_[at], pipelines.bloomUp, levels_[levels_.size() - 1 - at]));
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
