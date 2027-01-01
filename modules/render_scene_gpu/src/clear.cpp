#include "clear.h"

#include "environment.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <maul-rhi/encoder.h>
#include <memory>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

/// From what turn of the sun on the cube is drawn again, as the chord between two ways,
/// for a sun whose height has the sine `high`: a twentieth of a degree by day, a seventh
/// of a texel, over which no place of the sky changes by more than half a hundredth
/// beside the rest. In a dusk that is up to three hundredths, which shows as steps, so
/// from two degrees up down to fourteen under it is an eighth of it, and between on the
/// way from eight. Eighteen under, where nothing of the sun's light is left, it is the
/// day's again.
float turnFor(float high) noexcept {
    constexpr float kDay = 8.7e-4F;
    const float kDusk = std::clamp(std::min((0.139F - high) / 0.104F, (high + 0.309F) / 0.067F), 0.0F, 1.0F);
    return kDay * std::lerp(1.0F, 0.125F, kDusk);
}

/// From what change of the ground's or the night's light beside the sky's.
constexpr float kOther = 1.0F / 64;

bool near(const std::array<float, 3>& first, const std::array<float, 3>& second) noexcept {
    for (std::size_t channel = 0; channel < 3; ++channel) {
        if (std::abs(first[channel] - second[channel]) > kOther * std::max({first[channel], second[channel], 1.0F})) {
            return false;
        }
    }
    return true;
}

/// Whether a cube that shows `held` shows `asked` as well.
bool shows(const render_scene::SceneSky& held, const render_scene::SceneSky& asked) noexcept {
    const float kApart =
        std::hypot(held.toSun[0] - asked.toSun[0], held.toSun[1] - asked.toSun[1], held.toSun[2] - asked.toSun[2]);
    return held.haze == asked.haze && kApart <= turnFor(asked.toSun[1]) && near(held.night, asked.night) &&
           near(held.ground, asked.ground);
}

DomeBlock blockOf(const render_scene::SceneSky& sky) {
    DomeBlock made{.toSun = {sky.toSun[0], sky.toSun[1], sky.toSun[2], 1.0F / (ClearSkyCube::kLevels - 1)},
                   .night = {sky.night[0], sky.night[1], sky.night[2], 0},
                   .ground = {sky.ground[0], sky.ground[1], sky.ground[2], 0}};
    for (std::size_t dome = 0; dome < sky.domes.size(); ++dome) {
        const float kShare = dome == 0 ? 1 - sky.share : sky.share;
        for (std::size_t at = 0; sky.domes[dome] != nullptr && at < made.even.size(); ++at) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const float kBy = kShare * sky.by[channel];
                made.even[at][channel] += kBy * sky.domes[dome]->even[at][channel];
                made.haze[at][channel] += kBy * sky.domes[dome]->haze[at][channel];
            }
        }
    }
    return made;
}

} // namespace

ClearSkyCube::ClearSkyCube(mrhiDevice* native) noexcept : native_(native) {
}

ClearSkyCube::~ClearSkyCube() {
    // Maul RHI retires what a frame still uses once the frame is done.
    if (native_ != nullptr && texture_.index1 != 0) {
        static_cast<void>(mrhiDestroyTexture(native_, texture_));
    }
}

result::Status ClearSkyCube::declare(const render_scene::SceneSky* asked, std::vector<mrhiAccess>& writes) {
    cube_ = {};
    draws_ = false;
    passes_.clear();
    if (asked == nullptr) {
        return {};
    }
    if (texture_.index1 == 0) {
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kProbeFormat;
        def.width = kSide;
        def.height = kSide;
        def.kind = mrhi_textureCube;
        def.depthOrLayers = 6;
        def.mipLevels = kLevels;
        def.usage = mrhi_textureSampled | mrhi_textureRenderTarget;
        if (const mrhiResult kMade = mrhiCreateTexture(native_, &def, &texture_); kMade != mrhi_success) {
            return failed("the clear sky could not be made", kMade);
        }
    }
    if (const mrhiResult kImported = mrhiImportTexture(native_, texture_, &cube_); kImported != mrhi_success) {
        return failed("the clear sky could not join the frame", kImported);
    }
    draws_ = !held_.has_value() || !shows(*held_, *asked);
    if (draws_) {
        held_ = *asked;
        irradiance_ = irradianceOf(*asked);
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = sizeof(DomeBlock);
        if (const mrhiResult kDeclared = mrhiDeclareBuffer(native_, &def, &block_); kDeclared != mrhi_success) {
            return failed("the clear sky's dome could not be declared", kDeclared);
        }
        writes.push_back(wholeOf(block_, mrhi_accessCopyDestination));
    }
    return {};
}

mrhiResourceId ClearSkyCube::cube() const noexcept {
    return cube_;
}

const render_scene::SceneSky& ClearSkyCube::shown() const noexcept {
    return *held_;
}

const texture::Irradiance& ClearSkyCube::irradiance() const noexcept {
    return irradiance_;
}

result::Status ClearSkyCube::addPasses() {
    const mrhiAccess kSource = wholeOf(block_, mrhi_accessStorageRead);
    for (std::uint32_t at = 0; draws_ && at < kLevels * 6; ++at) {
        mrhiPassDef def = mrhiDefaultPassDef();
        def.colorTargets[0].resource = cube_;
        def.colorTargets[0].mip = at / 6;
        def.colorTargets[0].layer = at % 6;
        def.colorTargets[0].load = mrhi_loadDiscard;
        def.colorTargets[0].store = mrhi_storeKeep;
        def.colorTargetCount = 1;
        def.accesses = &kSource;
        def.accessCount = 1;
        if (timer_ != nullptr) {
            timer_->time(def, "clear sky");
        }
        if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &passes_.emplace_back()); kAdded != mrhi_success) {
            return failed("the clear sky could not be drawn into", kAdded);
        }
    }
    return {};
}

result::Status ClearSkyCube::write(mrhiPassId upload) {
    if (draws_) {
        const auto kBlock = std::make_unique<const DomeBlock>(blockOf(*held_));
        if (const mrhiResult kWritten =
                mrhiPass_WriteBuffer(native_, upload, block_, 0, kBlock.get(), sizeof(DomeBlock));
            kWritten != mrhi_success) {
            return failed("the clear sky's dome could not be written", kWritten);
        }
    }
    return {};
}

result::Status ClearSkyCube::record(const Pipelines& pipelines) {
    const mrhiBinding kBinding = bufferAt(0, block_, sizeof(DomeBlock));
    for (std::uint32_t at = 0; at < passes_.size(); ++at) {
        const mrhiPassId kPass = passes_[at];
        // The level and the face, as the shader reads its first instance.
        const std::uint32_t kInstance = (at / 6 * 8) + (at % 6);
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, kPass)) != mrhi_success ||
            (outcome = mrhiPass_SetGraphicsPipeline(native_, kPass, pipelines.skyClear.pipeline)) != mrhi_success ||
            (outcome = mrhiPass_SetBindings(native_, kPass, 0, &kBinding, 1)) != mrhi_success ||
            (outcome = mrhiPass_Draw(native_, kPass, 3, 1, 0, kInstance)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, kPass)) != mrhi_success) {
            return failed("the clear sky could not be drawn", outcome);
        }
    }
    return {};
}

void ClearSkyCube::ended(bool submitted) noexcept {
    if (draws_ && !submitted) {
        held_.reset();
    }
    draws_ = false;
    passes_.clear();
}

} // namespace rawframe::render_scene_gpu
