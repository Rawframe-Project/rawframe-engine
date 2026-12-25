#include "metering.h"

#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <algorithm>
#include <array>
#include <maul-rhi/encoder.h>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

/// The histogram's bins zeroed, as the upload pass writes them.
constexpr std::array<std::uint32_t, kHistogramBins> kEmpty{};

} // namespace

Metering::Metering(mrhiDevice* native) noexcept : native_(native) {
}

Metering::~Metering() {
    if (native_ != nullptr && buffer_.index1 != 0) {
        // Maul RHI retires what a frame still uses once the frame is done.
        static_cast<void>(mrhiDestroyBuffer(native_, buffer_));
    }
}

result::Status Metering::make() {
    mrhiBufferDef def = mrhiDefaultBufferDef();
    def.size = sizeof(ExposureBlock);
    def.usage = mrhi_bufferStorage | mrhi_bufferCopyDestination;
    if (const mrhiResult kMade = mrhiCreateBuffer(native_, &def, &buffer_); kMade != mrhi_success) {
        return failed("the exposure's buffer could not be made", kMade);
    }
    return {};
}

result::Status Metering::declare(const render_scene::SceneFrame& frame, std::vector<mrhiAccess>& writes) {
    metered_ = frame.metering.enabled;
    writes_ = !metered_ || !carried_;
    // A metered exposure starts within its bounds: a camera's not yet set
    // (nought) would draw the day past what the target holds.
    start_ = exposureOf(
        metered_ ? std::clamp(frame.exposure, frame.metering.settings.minimum, frame.metering.settings.maximum)
                 : frame.exposure);
    meter_ = meterOf(frame);
    if (const mrhiResult kImported = mrhiImportBuffer(native_, buffer_, &exposure_); kImported != mrhi_success) {
        return failed("the exposure could not join the frame", kImported);
    }
    if (writes_) {
        writes.push_back(wholeOf(exposure_, mrhi_accessCopyDestination));
    }
    if (!metered_) {
        return {};
    }
    for (const auto& [kBytes, kMade] :
         {std::pair{sizeof(kEmpty), &histogram_}, std::pair{sizeof(MeterBlock), &meterResource_}}) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = kBytes;
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, kMade); kOutcome != mrhi_success) {
            return failed("the metering could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(*kMade, mrhi_accessCopyDestination));
    }
    return {};
}

mrhiResourceId Metering::exposure() const noexcept {
    return exposure_;
}

result::Status Metering::addPasses(mrhiResourceId scene) {
    if (!metered_) {
        return {};
    }
    // The histogram counts the frame; the adaptation reads it and moves the
    // exposure the next frame draws with, which nothing in this frame need
    // read after it: never culled. Both bind the container's whole table, so
    // both name all it holds.
    const std::array<mrhiAccess, 4> kCounting = {wholeOf(scene, mrhi_accessSampled),
                                                 wholeOf(exposure_, mrhi_accessStorageReadWrite),
                                                 wholeOf(histogram_, mrhi_accessStorageReadWrite),
                                                 wholeOf(meterResource_, mrhi_accessUniform)};
    mrhiPassDef countingDef = mrhiDefaultPassDef();
    countingDef.accesses = kCounting.data();
    countingDef.accessCount = static_cast<std::uint32_t>(kCounting.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &countingDef, &histogramPass_); kAdded != mrhi_success) {
        return failed("the metering's histogram could not be added", kAdded);
    }
    const std::array<mrhiAccess, 4> kAdapting = {wholeOf(scene, mrhi_accessSampled),
                                                 wholeOf(exposure_, mrhi_accessStorageReadWrite),
                                                 wholeOf(histogram_, mrhi_accessStorageReadWrite),
                                                 wholeOf(meterResource_, mrhi_accessUniform)};
    mrhiPassDef adaptingDef = mrhiDefaultPassDef();
    adaptingDef.accesses = kAdapting.data();
    adaptingDef.accessCount = static_cast<std::uint32_t>(kAdapting.size());
    adaptingDef.neverCull = true;
    if (const mrhiResult kAdded = mrhiAddPass(native_, &adaptingDef, &adaptPass_); kAdded != mrhi_success) {
        return failed("the metering's adaptation could not be added", kAdded);
    }
    if (!atOnce()) {
        return {};
    }
    const mrhiAccess kReads = wholeOf(exposure_, mrhi_accessStorageRead);
    mrhiPassDef exposingDef = mrhiDefaultPassDef();
    exposingDef.colorTargets[0].resource = scene;
    exposingDef.colorTargets[0].load = mrhi_loadKeep;
    exposingDef.colorTargets[0].store = mrhi_storeKeep;
    exposingDef.colorTargetCount = 1;
    exposingDef.accesses = &kReads;
    exposingDef.accessCount = 1;
    if (const mrhiResult kAdded = mrhiAddPass(native_, &exposingDef, &reexposePass_); kAdded != mrhi_success) {
        return failed("a cut's exposure could not be added", kAdded);
    }
    return {};
}

result::Status Metering::write(mrhiPassId upload) {
    if (mrhiResult outcome = mrhi_success;
        writes_ && (outcome = mrhiPass_WriteBuffer(native_, upload, exposure_, 0, &start_, sizeof(ExposureBlock))) !=
                       mrhi_success) {
        return failed("the exposure could not be written", outcome);
    }
    if (mrhiResult outcome = mrhi_success;
        metered_ && ((outcome = mrhiPass_WriteBuffer(native_, upload, histogram_, 0, kEmpty.data(), sizeof(kEmpty))) !=
                         mrhi_success ||
                     (outcome = mrhiPass_WriteBuffer(
                          native_, upload, meterResource_, 0, &meter_, sizeof(MeterBlock))) != mrhi_success)) {
        return failed("the metering could not be written", outcome);
    }
    return {};
}

result::Status
Metering::record(const Pipelines& pipelines, mrhiResourceId scene, std::uint32_t width, std::uint32_t height) {
    if (!metered_) {
        return {};
    }
    const std::array<mrhiBinding, 4> kBindings = {textureAt(0, scene),
                                                  bufferAt(1, exposure_, sizeof(ExposureBlock)),
                                                  bufferAt(2, histogram_, sizeof(kEmpty)),
                                                  bufferAt(3, meterResource_, sizeof(MeterBlock))};
    // Every fourth texel each way: a workgroup of 16 by 16 covers 64 by 64.
    const std::uint32_t kAcross = (width + 63) / 64;
    const std::uint32_t kDown = (height + 63) / 64;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, histogramPass_)) != mrhi_success ||
        (outcome = mrhiPass_SetComputePipeline(native_, histogramPass_, pipelines.histogram.compute)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(
                                        native_, histogramPass_, 0, kBindings.data(), kBindings.size());
                                })) != mrhi_success ||
        (outcome = mrhiPass_Dispatch(native_, histogramPass_, kAcross, kDown, 1)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, histogramPass_)) != mrhi_success) {
        return failed("the metering's histogram could not be recorded", outcome);
    }
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, adaptPass_)) != mrhi_success ||
        (outcome = mrhiPass_SetComputePipeline(native_, adaptPass_, pipelines.adapt.compute)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(
                                        native_, adaptPass_, 0, kBindings.data(), kBindings.size());
                                })) != mrhi_success ||
        (outcome = mrhiPass_Dispatch(native_, adaptPass_, 1, 1, 1)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, adaptPass_)) != mrhi_success) {
        return failed("the metering's adaptation could not be recorded", outcome);
    }
    if (!atOnce()) {
        return {};
    }
    const mrhiBinding kExposure = bufferAt(0, exposure_, sizeof(ExposureBlock));
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, reexposePass_)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Pipelines,
                                [&] {
                                    return mrhiPass_SetGraphicsPipeline(
                                        native_, reexposePass_, pipelines.reexpose.pipeline);
                                })) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(native_, reexposePass_, 0, &kExposure, 1);
                                })) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, reexposePass_, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, reexposePass_)) != mrhi_success) {
        return failed("a cut's exposure could not be recorded", outcome);
    }
    return {};
}

void Metering::ended(bool submitted) noexcept {
    // A frame that was dropped wrote nothing: what the last one left is there.
    carried_ = submitted ? metered_ : carried_;
}

bool Metering::atOnce() const noexcept {
    return meter_.snap[0] > 0.5F;
}

bool Metering::metered() const noexcept {
    return metered_;
}

} // namespace rawframe::render_scene_gpu
