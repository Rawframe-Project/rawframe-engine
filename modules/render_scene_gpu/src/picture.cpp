#include "picture.h"

#include "bloom.h"
#include "rawframe/base/half.h"
#include "rawframe/texture/texture.h"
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

std::shared_ptr<const texture::Texture> plainTable() {
    texture::Texture made{.format = texture::Format::Rgba16Float, .depth = 2};
    texture::Level level{.width = 2, .height = 2};
    for (std::uint32_t blue = 0; blue < 2; ++blue) {
        for (std::uint32_t green = 0; green < 2; ++green) {
            for (std::uint32_t red = 0; red < 2; ++red) {
                for (const std::uint32_t kChannel : {red, green, blue, 1U}) {
                    const std::uint16_t kHalf = base::halfOf(static_cast<float>(kChannel));
                    level.bytes.push_back(static_cast<std::byte>(kHalf & 0xFFU));
                    level.bytes.push_back(static_cast<std::byte>(kHalf >> 8U));
                }
            }
        }
    }
    made.levels.push_back(std::move(level));
    return std::make_shared<const texture::Texture>(std::move(made));
}

PicturePass::PicturePass(mrhiDevice* native) noexcept : native_(native), colors_(native) {
}

void PicturePass::ended(bool submitted) noexcept {
    colors_.ended(submitted);
}

result::Status PicturePass::declare(const render_scene::SceneFrame& frame,
                                    bool made,
                                    std::uint32_t width,
                                    std::uint32_t height,
                                    bool blooms,
                                    mrhiResourceId table,
                                    std::shared_ptr<const texture::Texture> looked,
                                    bool gradedFirst,
                                    bool local,
                                    std::vector<mrhiAccess>& writes) {
    block_ = pictureOf(frame);
    table_ = table;
    width_ = width;
    height_ = height;
    gradedFirst_ = gradedFirst;
    if (!frame.grading.enabled) {
        looked = nullptr;
    }
    block_.display[1] = looked != nullptr ? 1.0F : 0.0F;
    if (blooms) {
        block_.bloom = {
            frame.bloom.intensity, 1.0F / static_cast<float>(kBloomLevels), frame.bloom.threshold > 0 ? 1.0F : 0.0F, 0};
    }
    block_.local[0] = local ? 1.0F : 0.0F;
    graded_ = {};
    if (gradedFirst_) {
        // The grade's pass does the local exposure, the bloom, the grade, and the table, and
        // the tonemapper's none of them.
        gradeBlock_ = block_;
        gradeBlock_.display[2] = 1;
        block_.power[3] = 0;
        block_.bloom = {};
        block_.local = {};
        block_.display[1] = 0;
        looked = nullptr;
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kSceneFormat;
        def.width = width;
        def.height = height;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &graded_); kDeclared != mrhi_success) {
            return failed("the graded light could not be declared", kDeclared);
        }
    }
    // A curve with a corner is not read from between texels: Khronos's, which is held
    // to its own numbers, and the clip for measuring are worked out at each pixel.
    using render_scene::Tonemapper;
    kept_ = frame.tonemapper != Tonemapper::PbrNeutral && frame.tonemapper != Tonemapper::Linear;
    block_.display[3] = kept_ ? 1.0F : 0.0F;
    for (const auto& [kMade, kWanted] : {std::pair{&blockResource_, true}, std::pair{&gradeResource_, gradedFirst_}}) {
        *kMade = {};
        if (!kWanted) {
            continue;
        }
        mrhiBufferDef blockDef = mrhiDefaultBufferDef();
        blockDef.size = sizeof(PictureBlock);
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &blockDef, kMade); kOutcome != mrhi_success) {
            return failed("the picture's grade could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(*kMade, mrhi_accessCopyDestination));
    }
    smoothed_ = frame.fxaa && made;
    return kept_ ? colors_.declare(block_, blockResource_, table_, std::move(looked)) : result::Status{};
}

bool PicturePass::smoothed() const noexcept {
    return smoothed_;
}

namespace {

/// A pass drawing every pixel of `into`, over whatever was there, reading
/// `reads`.
mrhiPassDef drawingInto(mrhiResourceId into, bool clears, const std::vector<mrhiAccess>& reads) {
    mrhiPassDef def = mrhiDefaultPassDef();
    def.colorTargets[0].resource = into;
    def.colorTargets[0].load = clears ? mrhi_loadClear : mrhi_loadKeep;
    def.colorTargets[0].store = mrhi_storeKeep;
    def.colorTargets[0].clear = mrhiColor{.red = 0, .green = 0, .blue = 0, .alpha = 1};
    def.colorTargetCount = 1;
    def.neverCull = true;
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    return def;
}

} // namespace

result::Result<mrhiResourceId>
PicturePass::addGrade(mrhiResourceId shown, mrhiResourceId spread, mrhiResourceId lifts) {
    shown_ = shown;
    gradeSpread_ = spread;
    gradeLifts_ = lifts;
    if (!gradedFirst_) {
        return shown;
    }
    std::vector<mrhiAccess> reads = {wholeOf(shown, mrhi_accessSampled),
                                     wholeOf(gradeResource_, mrhi_accessUniform),
                                     wholeOf(table_, mrhi_accessSampled)};
    for (const mrhiResourceId kAsked : {spread, lifts}) {
        if (kAsked.index1 != 0) {
            reads.push_back(wholeOf(kAsked, mrhi_accessSampled));
        }
    }
    mrhiPassDef def = drawingInto(graded_, false, reads);
    def.colorTargets[0].load = mrhi_loadDiscard;
    def.neverCull = false;
    if (timer_ != nullptr) {
        timer_->time(def, "grade");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &gradePass_); kAdded != mrhi_success) {
        return failed("the grade's pass could not be added", kAdded);
    }
    return graded_;
}

result::Status PicturePass::addTonemap(
    mrhiResourceId light, mrhiResourceId spread, mrhiResourceId lifts, mrhiResourceId into, bool clears) {
    if (kept_) {
        RAWFRAME_TRY(colors_.addPass());
    }
    light_ = light;
    spread_ = gradedFirst_ ? mrhiResourceId{} : spread;
    lifts_ = gradedFirst_ ? mrhiResourceId{} : lifts;
    std::vector<mrhiAccess> reads = {wholeOf(light_, mrhi_accessSampled),
                                     wholeOf(blockResource_, mrhi_accessUniform),
                                     wholeOf(table_, mrhi_accessSampled)};
    for (const mrhiResourceId kAsked : {spread_, lifts_}) {
        if (kAsked.index1 != 0) {
            reads.push_back(wholeOf(kAsked, mrhi_accessSampled));
        }
    }
    if (kept_) {
        reads.push_back(wholeOf(colors_.volume(), mrhi_accessSampled));
    }
    mrhiPassDef tonemapDef = drawingInto(into, clears, reads);
    if (timer_ != nullptr) {
        timer_->time(tonemapDef, "tonemap");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &tonemapDef, &tonemapPass_); kAdded != mrhi_success) {
        return failed("the picture's pass could not be added", kAdded);
    }
    return {};
}

result::Status PicturePass::addFxaa(mrhiResourceId display, mrhiResourceId into, bool clears) {
    display_ = display;
    const std::vector<mrhiAccess> kReads = {wholeOf(display_, mrhi_accessSampled)};
    mrhiPassDef fxaaDef = drawingInto(into, clears, kReads);
    if (timer_ != nullptr) {
        timer_->time(fxaaDef, "antialias");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &fxaaDef, &fxaaPass_); kAdded != mrhi_success) {
        return failed("the FXAA pass could not be added", kAdded);
    }
    return {};
}

result::Status PicturePass::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, &block_, sizeof(PictureBlock))) !=
            mrhi_success ||
        (gradedFirst_ &&
         (outcome = mrhiPass_WriteBuffer(native_, upload, gradeResource_, 0, &gradeBlock_, sizeof(PictureBlock))) !=
             mrhi_success)) {
        return failed("the picture's grade could not be written", outcome);
    }
    return {};
}

namespace {

/// The picture's shader drawn in `pass` with `pipeline`: the light
/// `light`, the grade `block`, the bloom's `spread` (the light where there
/// is none, which the shader does not read then), the grading
/// table, a volume, the local exposure's lifts, as the spread, and the
/// volume of colors (the table where there is none).
result::Status drawPicture(mrhiDevice* native,
                           mrhiPassId pass,
                           mrhiGraphicsPipelineId pipeline,
                           const Pipelines& pipelines,
                           std::array<mrhiResourceId, 6> bound) {
    const auto& [kLight, kBlock, kSpread, kTable, kLifts, kColors] = bound;
    std::array<mrhiBinding, 7> binding = {textureAt(0, kLight),
                                          bufferAt(1, kBlock, sizeof(PictureBlock)),
                                          textureAt(2, kSpread.index1 != 0 ? kSpread : kLight),
                                          samplerAt(3, pipelines.filteredSampler),
                                          textureAt(4, kTable),
                                          textureAt(5, kLifts.index1 != 0 ? kLifts : kLight),
                                          textureAt(6, kColors)};
    binding[4].viewKind = mrhi_texture3d;
    binding[6].viewKind = mrhi_texture3d;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native, pass)) != mrhi_success ||
        (outcome = mrhiPass_SetGraphicsPipeline(native, pass, pipeline)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native, pass, 0, binding.data(), binding.size())) != mrhi_success ||
        (outcome = mrhiPass_Draw(native, pass, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native, pass)) != mrhi_success) {
        return failed("the picture could not be drawn", outcome);
    }
    return {};
}

} // namespace

result::Status PicturePass::recordGrade(const Pipelines& pipelines) {
    if (!gradedFirst_) {
        return {};
    }
    return drawPicture(native_,
                       gradePass_,
                       pipelines.grade.pipeline,
                       pipelines,
                       {shown_, gradeResource_, gradeSpread_, table_, gradeLifts_, table_});
}

result::Status PicturePass::recordTonemap(const Pipelines& pipelines) {
    if (kept_) {
        RAWFRAME_TRY(colors_.record(pipelines));
    }
    return drawPicture(native_,
                       tonemapPass_,
                       pipelines.tonemap.pipeline,
                       pipelines,
                       {light_, blockResource_, spread_, table_, lifts_, kept_ ? colors_.volume() : table_});
}

result::Status PicturePass::recordFxaa(const Pipelines& pipelines) {
    if (!smoothed_) {
        return {};
    }
    const std::array<mrhiBinding, 2> kDisplayBinding = {textureAt(0, display_),
                                                        samplerAt(1, pipelines.filteredSampler)};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, fxaaPass_)) != mrhi_success ||
        (outcome = mrhiPass_SetGraphicsPipeline(native_, fxaaPass_, pipelines.fxaa.pipeline)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, fxaaPass_, 0, kDisplayBinding.data(), kDisplayBinding.size())) !=
            mrhi_success ||
        (outcome = mrhiPass_Draw(native_, fxaaPass_, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, fxaaPass_)) != mrhi_success) {
        return failed("the picture could not be antialiased", outcome);
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
