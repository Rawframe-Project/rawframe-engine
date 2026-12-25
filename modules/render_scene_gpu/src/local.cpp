#include "local.h"

#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <algorithm>
#include <iterator>
#include <maul-rhi/encoder.h>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// The levels of the pyramid at most: at a quarter of sixteen thousand
/// texels the last is a few texels wide.
constexpr std::size_t kMostLevels = 11;

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

} // namespace

LocalExposurePass::LocalExposurePass(mrhiDevice* native) noexcept : native_(native) {
}

result::Status LocalExposurePass::declare(const render_scene::SceneFrame& frame,
                                          bool made,
                                          std::uint32_t width,
                                          std::uint32_t height,
                                          std::vector<mrhiAccess>& writes) {
    levels_.clear();
    steps_.clear();
    lifts_ = {};
    if (!frame.localExposure.enabled || !made) {
        return {};
    }
    const auto kTexture = [this](mrhiFormat format, std::uint32_t across, std::uint32_t down, mrhiResourceId& into) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = format;
        def.width = across;
        def.height = down;
        const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &into);
        return kDeclared == mrhi_success
                   ? result::Status{}
                   : result::Status{failed("the local exposure's levels could not be declared", kDeclared)};
    };
    // A quarter of the target's sides, then halved while both stay at least
    // two texels, so the last tells the whole picture's light.
    std::uint32_t across = std::max((width + 3) / 4, 1U);
    std::uint32_t down = std::max((height + 3) / 4, 1U);
    RAWFRAME_TRY(kTexture(kLiftFormat, across, down, lifts_));
    while (true) {
        Level level;
        RAWFRAME_TRY(kTexture(kSceneFormat, across, down, level.stops));
        RAWFRAME_TRY(kTexture(kStopsFormat, across, down, level.built));
        for (mrhiResourceId& pictures : level.pictures) {
            RAWFRAME_TRY(kTexture(kSceneFormat, across, down, pictures));
        }
        levels_.push_back(level);
        if (levels_.size() == kMostLevels || std::min(across, down) < 4) {
            break;
        }
        across = (across + 1) / 2;
        down = (down + 1) / 2;
    }
    block_ = LocalBlock{.pressed = {frame.localExposure.shadows, frame.localExposure.highlights, 0, 0}};
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = sizeof(LocalBlock);
    if (const mrhiResult kDeclared = mrhiDeclareBuffer(native_, &def, &blockResource_); kDeclared != mrhi_success) {
        return failed("the local exposure's block could not be declared", kDeclared);
    }
    writes.push_back(wholeOf(blockResource_, mrhi_accessCopyDestination));
    return {};
}

result::Status LocalExposurePass::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        enabled() && (outcome = mrhiPass_WriteBuffer(
                          native_, upload, blockResource_, 0, &block_, sizeof(LocalBlock))) != mrhi_success) {
        return failed("the local exposure's block could not be written", outcome);
    }
    return {};
}

bool LocalExposurePass::enabled() const noexcept {
    return !levels_.empty();
}

mrhiResourceId LocalExposurePass::lifts() const noexcept {
    return lifts_;
}

result::Status LocalExposurePass::add(const Asked Pipelines::* pipeline,
                                      const std::vector<mrhiResourceId>& reads,
                                      const std::vector<mrhiResourceId>& into) {
    Step step{.pipeline = pipeline};
    // A slot the step does not read holds what its first does.
    step.reads.fill(reads.front());
    std::ranges::copy(reads, step.reads.begin());
    std::vector<mrhiAccess> accesses{wholeOf(blockResource_, mrhi_accessUniform)};
    for (const mrhiResourceId kRead : reads) {
        accesses.push_back(wholeOf(kRead, mrhi_accessSampled));
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    for (std::size_t at = 0; at < into.size(); ++at) {
        def.colorTargets[at].resource = into[at];
        def.colorTargets[at].load = mrhi_loadDiscard;
        def.colorTargets[at].store = mrhi_storeKeep;
    }
    def.colorTargetCount = static_cast<std::uint32_t>(into.size());
    def.accesses = accesses.data();
    def.accessCount = static_cast<std::uint32_t>(accesses.size());
    if (timer_ != nullptr) {
        timer_->time(def, "local exposure");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &step.pass); kAdded != mrhi_success) {
        return failed("the local exposure's passes could not be added", kAdded);
    }
    steps_.push_back(step);
    return {};
}

result::Status LocalExposurePass::addPasses(mrhiResourceId scene) {
    if (!enabled()) {
        return {};
    }
    const auto kAll = [](const Level& level) {
        return std::vector<mrhiResourceId>{level.stops, level.pictures[0], level.pictures[1], level.pictures[2]};
    };
    RAWFRAME_TRY(add(&Pipelines::localFirst, {scene}, kAll(levels_.front())));
    for (std::size_t at = 1; at < levels_.size(); ++at) {
        RAWFRAME_TRY(add(&Pipelines::localDown, kAll(levels_[at - 1]), kAll(levels_[at])));
    }
    RAWFRAME_TRY(add(&Pipelines::localLast, {levels_.back().stops}, {levels_.back().built}));
    for (std::size_t at = levels_.size() - 1; at-- > 0;) {
        const Level& kOwn = levels_[at];
        const Level& kNext = levels_[at + 1];
        std::vector<mrhiResourceId> reads = kAll(kOwn);
        std::ranges::copy(kAll(kNext), std::back_inserter(reads));
        reads.push_back(kNext.built);
        RAWFRAME_TRY(add(&Pipelines::localUp, reads, {kOwn.built}));
    }
    // The texels' own brightness, and in the last slot what was built of it.
    const Level& kFirst = levels_.front();
    std::vector<mrhiResourceId> reads(8, kFirst.stops);
    reads.push_back(kFirst.built);
    return add(&Pipelines::localEdges, reads, {lifts_});
}

result::Status LocalExposurePass::record(const Pipelines& pipelines) {
    for (const Step& kStep : steps_) {
        std::array<mrhiBinding, 11> bindings{};
        for (std::uint32_t slot = 0; slot < kStep.reads.size(); ++slot) {
            bindings.at(slot) = textureAt(slot, kStep.reads.at(slot));
        }
        bindings[9] = samplerAt(9, pipelines.filteredSampler);
        bindings[10] = bufferAt(10, blockResource_, sizeof(LocalBlock));
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, kStep.pass)) != mrhi_success ||
            (outcome = base::rfCall(base::RfCount::Pipelines,
                                    [&] {
                                        return mrhiPass_SetGraphicsPipeline(
                                            native_, kStep.pass, (pipelines.*kStep.pipeline).pipeline);
                                    })) != mrhi_success ||
            (outcome = base::rfCall(base::RfCount::Tables,
                                    [&] {
                                        return mrhiPass_SetBindings(
                                            native_, kStep.pass, 0, bindings.data(), bindings.size());
                                    })) != mrhi_success ||
            (outcome = mrhiPass_Draw(native_, kStep.pass, 3, 1, 0, 0)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, kStep.pass)) != mrhi_success) {
            return failed("the local exposure could not be drawn", outcome);
        }
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
