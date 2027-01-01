#include "bloom.h"

#include "tables.h"

#include <algorithm>
#include <array>
#include <cmath>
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
/// How many heights of the picture beside it a sun's glare still reaches it from
/// (`glare.slang`).
constexpr float kGlareReach = 3;

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind, mrhiTextureAspect aspect = {}) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = aspect}};
}

/// Whether the sun of `glare` has some of its disc outside the picture, and near enough.
bool isBeside(const GlareBlock& glare) noexcept {
    const auto kAlong = [&](std::size_t row) {
        return (glare.view[row] * glare.toSun[0]) + (glare.view[row + 4] * glare.toSun[1]) +
               (glare.view[row + 8] * glare.toSun[2]);
    };
    const float kAhead = kAlong(3);
    const float kLight = glare.disc[0] + glare.disc[1] + glare.disc[2];
    if (kAhead <= 1e-3F || !(kLight > 0) || !(glare.toSun[3] > 0)) {
        return false;
    }
    // In heights of the picture from its middle.
    const float kAcross = std::abs(kAlong(0) / kAhead) * glare.shape[0] * 0.5F;
    const float kUp = std::abs(kAlong(1) / kAhead) * 0.5F;
    const float kRadius = glare.toSun[3] * glare.shape[2] / kAhead;
    const float kFar = std::max(kAcross - (glare.shape[0] * 0.5F), kUp - 0.5F);
    return kFar > -kRadius && kFar < kGlareReach;
}

} // namespace

BloomPass::BloomPass(mrhiDevice* native) noexcept : native_(native) {
}

result::Status BloomPass::declare(const render_scene::SceneFrame& frame,
                                  bool made,
                                  std::uint32_t width,
                                  std::uint32_t height,
                                  const SkyBlock& sky,
                                  const SunMapsBlock& maps,
                                  std::vector<mrhiAccess>& writes) {
    levels_.clear();
    down_.clear();
    up_.clear();
    glares_ = false;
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
    const Matrix4& kView = sky.unjittered;
    glare_ = GlareBlock{.view = kView,
                        .toSun = sky.toSun,
                        .disc = sky.disc,
                        .shape = {static_cast<float>(width) / static_cast<float>(height),
                                  static_cast<float>(height),
                                  std::hypot(kView[1], kView[5], kView[9]) * 0.5F,
                                  frame.bloom.threshold},
                        .sun = maps,
                        .clouds = sky.clouds,
                        .air = sky.air};
    // Of a sun that sets, what is left over the horizon.
    for (std::size_t channel = 0; channel < 3; ++channel) {
        glare_.disc[channel] *= LandShadow::discOf(frame);
    }
    glares_ = isBeside(glare_);
    if (!glares_) {
        return {};
    }
    def.size = sizeof(GlareBlock);
    if (const mrhiResult kDeclared = mrhiDeclareBuffer(native_, &def, &glareResource_); kDeclared != mrhi_success) {
        return failed("the sun's glare could not be declared", kDeclared);
    }
    writes.push_back(wholeOf(glareResource_, mrhi_accessCopyDestination));
    return {};
}

result::Status BloomPass::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        enabled_ && (outcome = mrhiPass_WriteBuffer(
                         native_, upload, blockResource_, 0, &block_, sizeof(GatherBlock))) != mrhi_success) {
        return failed("the bloom's threshold could not be written", outcome);
    }
    if (mrhiResult outcome = mrhi_success;
        glares_ && (outcome = mrhiPass_WriteBuffer(native_, upload, glareResource_, 0, &glare_, sizeof(GlareBlock))) !=
                       mrhi_success) {
        return failed("the sun's glare could not be written", outcome);
    }
    return {};
}

bool BloomPass::enabled() const noexcept {
    return enabled_;
}

mrhiResourceId BloomPass::spread() const noexcept {
    return levels_.empty() ? mrhiResourceId{} : levels_[finest()];
}

std::size_t BloomPass::finest() const noexcept {
    return levels_.size() > kBloomLevels ? levels_.size() - kBloomLevels : 0;
}

result::Status BloomPass::addPasses(
    mrhiResourceId scene, mrhiResourceId exposure, mrhiResourceId sunMap, const LandShadow& land, mrhiResourceId none) {
    if (!enabled_) {
        return {};
    }
    exposure_ = exposure;
    sunMap_ = sunMap;
    reaches_ = land.enabled() ? land.map() : none;
    const auto kAdd = [this](mrhiResourceId from,
                             mrhiResourceId into,
                             bool adding,
                             std::vector<mrhiPassId>& passes) -> result::Status {
        // The first level reads the threshold too, and the last what the sun's glare asks.
        std::vector<mrhiAccess> reads = {wholeOf(from, mrhi_accessSampled)};
        if (&passes == &down_ && down_.empty()) {
            reads.push_back(wholeOf(blockResource_, mrhi_accessUniform));
        }
        if (glares_ && adding && into.index1 == levels_[finest()].index1) {
            reads.insert(reads.end(),
                         {wholeOf(glareResource_, mrhi_accessUniform),
                          wholeOf(exposure_, mrhi_accessStorageRead),
                          wholeOf(sunMap_, mrhi_accessSampled, mrhi_aspectDepthOnly),
                          wholeOf(reaches_, mrhi_accessSampled)});
        }
        mrhiPassDef def = mrhiDefaultPassDef();
        def.colorTargets[0].resource = into;
        def.colorTargets[0].load = adding ? mrhi_loadKeep : mrhi_loadDiscard;
        def.colorTargets[0].store = mrhi_storeKeep;
        def.colorTargetCount = 1;
        def.accesses = reads.data();
        def.accessCount = static_cast<std::uint32_t>(reads.size());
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
            (outcome = mrhiPass_Draw(native_, pass, 3, 1, 0, 0)) != mrhi_success) {
            return failed("the bloom could not be drawn", outcome);
        }
        if (glares_ && pass.index1 == up_.back().index1) {
            const std::array<mrhiBinding, 5> kSun = {bufferAt(0, glareResource_, sizeof(GlareBlock)),
                                                     bufferAt(1, exposure_, sizeof(ExposureBlock)),
                                                     depthAt(2, sunMap_),
                                                     samplerAt(3, pipelines.shadowSampler),
                                                     textureAt(4, reaches_)};
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetGraphicsPipeline(native_, pass, pipelines.bloomGlare.pipeline)) !=
                    mrhi_success ||
                (outcome = mrhiPass_SetBindings(native_, pass, 0, kSun.data(), kSun.size())) != mrhi_success ||
                (outcome = mrhiPass_Draw(native_, pass, 3, 1, 0, 0)) != mrhi_success) {
                return failed("the sun's glare could not be drawn", outcome);
            }
        }
        if (const mrhiResult kEnded = mrhiPass_End(native_, pass); kEnded != mrhi_success) {
            return failed("the bloom could not be drawn", kEnded);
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
