#include "bloom.h"

#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <algorithm>
#include <array>
#include <maul-rhi/encoder.h>

namespace rawframe::render_scene_gpu {

namespace {

/// How many lines the finest level that carries the glow has: a quarter of a
/// picture of some 1,080. The last has two.
constexpr std::uint32_t kBloomLines = 1U << kBloomLevels;
/// How many times finer the picture may be than the first level it is gathered
/// into: past that the thirteen taps, four texels apart, leave texels out.
constexpr float kMostAtOnce = 4.5F;
/// The widest a level gets, of a picture that is a mere strip.
constexpr std::uint32_t kWidest = 4096;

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
    const auto kLevel = [this](std::uint32_t across, std::uint32_t down) -> result::Status {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kSceneFormat;
        def.width = across;
        def.height = down;
        mrhiResourceId level{};
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &level); kDeclared != mrhi_success) {
            return failed("the bloom's levels could not be declared", kDeclared);
        }
        levels_.push_back(level);
        return {};
    };
    // The levels that carry the glow have as many lines in every picture, so it
    // is as wide in all of them, with no step from one size to the next. From a
    // picture too fine for one step to the first of them, a quarter of it and
    // halvings lead down.
    if (static_cast<float>(height) > static_cast<float>(kBloomLines) * kMostAtOnce) {
        std::uint32_t across = (width + 3) / 4;
        std::uint32_t down = (height + 3) / 4;
        RAWFRAME_TRY(kLevel(across, down));
        while (down > kBloomLines * 2) {
            across = (across + 1) / 2;
            down = (down + 1) / 2;
            RAWFRAME_TRY(kLevel(across, down));
        }
    }
    for (std::uint32_t lines = kBloomLines; lines >= 2; lines /= 2) {
        const std::uint32_t kAcross = ((width * lines) + (height / 2)) / height;
        RAWFRAME_TRY(kLevel(std::clamp<std::uint32_t>(kAcross, 1, kWidest), lines));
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
            (outcome = base::rfCall(base::RfCount::Pipelines,
                                    [&] {
                                        return mrhiPass_SetGraphicsPipeline(native_, pass, pipeline.pipeline);
                                    })) != mrhi_success ||
            (outcome = base::rfCall(base::RfCount::Tables,
                                    [&] {
                                        return mrhiPass_SetBindings(native_, pass, 0, kBindings.data(), kBound);
                                    })) != mrhi_success ||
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
