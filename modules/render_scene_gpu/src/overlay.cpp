#include "overlay.h"

#include "environment.h"
#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <maul-rhi/encoder.h>
#include <maul-rhi/resources.h>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

mrhiAccess depthOf(mrhiResourceId resource) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = mrhi_accessSampled,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly}};
}

} // namespace

GroundSpacing groundSpacing(double height) noexcept {
    const double kHigh = std::isfinite(height) ? std::max(std::abs(height), kGroundFinest) : kGroundFinest;
    const double kLevel = std::log10(kHigh / kGroundFinest);
    const double kFinest = std::pow(10.0, std::floor(kLevel));
    return GroundSpacing{.finest = kFinest, .into = kLevel - std::floor(kLevel), .widest = kFinest * 100};
}

OverlayPass::OverlayPass(mrhiDevice* native, std::uint32_t samples) noexcept
    : native_(native), samples_(std::max<std::uint32_t>(samples, 1)) {
}

result::Status OverlayPass::declare(const render_scene::SceneFrame& frame,
                                    bool made,
                                    const Matrix4& seen,
                                    std::uint32_t width,
                                    std::uint32_t height,
                                    std::vector<mrhiAccess>& writes) {
    pieces_.clear();
    enabled_ = made && (!frame.overlay.empty() || frame.ground) && width > 0 && height > 0;
    if (!enabled_) {
        return {};
    }
    const auto kWidth = static_cast<float>(width);
    const auto kHeight = static_cast<float>(height);
    block_ = OverlayBlock{.seen = seen,
                          .size = {kWidth, kHeight, 1 / kWidth, 1 / kHeight},
                          .behind = {render_scene::kOverlayBehind, 0, 0, 0}};
    // The eye's X and Z folded in doubles, before they become floats.
    const GroundSpacing kSpacing = groundSpacing(frame.eye[1]);
    const auto kFolded = [&kSpacing](double place) {
        return static_cast<float>(place - (std::floor(place / kSpacing.widest) * kSpacing.widest));
    };
    ground_ = GroundBlock{.seen = seen,
                          .toEye = inverseOf(seen),
                          .eye = {kFolded(frame.eye[0]),
                                  static_cast<float>(frame.eye[1]),
                                  kFolded(frame.eye[2]),
                                  frame.ground ? 1.0F : 0.0F},
                          .spacing = {static_cast<float>(frame.eye[0]),
                                      static_cast<float>(frame.eye[2]),
                                      static_cast<float>(kSpacing.finest),
                                      static_cast<float>(kSpacing.into)},
                          .size = block_.size};
    const std::size_t kCount = std::min(frame.overlay.size(), render_scene::kMostOverlayPieces);
    for (std::size_t at = 0; at < kCount; ++at) {
        const render_scene::OverlayPiece& kPiece = frame.overlay[at];
        const auto kPoint = [&kPiece](std::size_t which, float fourth) {
            const std::array<float, 3>& kAt = kPiece.points.at(which);
            return std::array<float, 4>{kAt[0], kAt[1], kAt[2], fourth};
        };
        pieces_.push_back(PieceBlock{
            .a = kPoint(0, std::max(kPiece.width, 0.0F)), .b = kPoint(1, 0), .c = kPoint(2, 0), .color = kPiece.color});
    }
    // A buffer is never empty: a frame of the grid alone has room for a
    // piece it does not draw.
    for (const auto& [kMade, kBytes] :
         {std::pair{&blockResource_, sizeof(OverlayBlock)},
          std::pair{&piecesResource_, std::max<std::size_t>(pieces_.size(), 1) * sizeof(PieceBlock)},
          std::pair{&groundResource_, sizeof(GroundBlock)}}) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = kBytes;
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, kMade); kOutcome != mrhi_success) {
            return failed("the overlay's pieces could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(*kMade, mrhi_accessCopyDestination));
    }
    sampled_ = {};
    for (const auto& [kMade, kPerPixel] : {std::pair{&resolved_, 1U}, std::pair{&sampled_, samples_}}) {
        if (kMade == &sampled_ && samples_ == 1) {
            continue;
        }
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kPictureFormat;
        def.width = width;
        def.height = height;
        def.sampleCount = kPerPixel;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, kMade); kDeclared != mrhi_success) {
            return failed("the overlay's target could not be declared", kDeclared);
        }
    }
    return {};
}

bool OverlayPass::enabled() const noexcept {
    return enabled_;
}

std::size_t OverlayPass::drawn() const noexcept {
    return pieces_.size();
}

bool OverlayPass::grounded() const noexcept {
    return enabled_ && ground_.eye[3] > 0;
}

result::Status OverlayPass::addPasses(mrhiResourceId depth, mrhiResourceId picture) {
    if (!enabled_) {
        return {};
    }
    depth_ = depth;
    // The pieces, their samples resolved as the pass ends where there
    // are more than one.
    const std::array<mrhiAccess, 3> kPiecesRead = {
        wholeOf(blockResource_, mrhi_accessUniform), wholeOf(piecesResource_, mrhi_accessStorageRead), depthOf(depth)};
    mrhiPassDef drawDef = mrhiDefaultPassDef();
    const bool kSampled = samples_ > 1;
    drawDef.colorTargets[0].resource = kSampled ? sampled_ : resolved_;
    drawDef.colorTargets[0].resolve = kSampled ? resolved_ : mrhiResourceId{};
    drawDef.colorTargets[0].load = mrhi_loadClear;
    drawDef.colorTargets[0].store = kSampled ? mrhi_storeDiscard : mrhi_storeKeep;
    drawDef.colorTargets[0].clear = mrhiColor{.red = 0, .green = 0, .blue = 0, .alpha = 0};
    drawDef.colorTargetCount = 1;
    drawDef.accesses = kPiecesRead.data();
    drawDef.accessCount = static_cast<std::uint32_t>(kPiecesRead.size());
    if (timer_ != nullptr) {
        timer_->time(drawDef, "overlay");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &drawDef, &drawPass_); kAdded != mrhi_success) {
        return failed("the overlay's pass could not be added", kAdded);
    }
    // Then over the picture, with the grid.
    const std::array<mrhiAccess, 3> kOverRead = {
        wholeOf(resolved_, mrhi_accessSampled), wholeOf(groundResource_, mrhi_accessUniform), depthOf(depth)};
    mrhiPassDef overDef = mrhiDefaultPassDef();
    overDef.colorTargets[0].resource = picture;
    overDef.colorTargets[0].load = mrhi_loadKeep;
    overDef.colorTargets[0].store = mrhi_storeKeep;
    overDef.colorTargetCount = 1;
    overDef.neverCull = true;
    overDef.accesses = kOverRead.data();
    overDef.accessCount = static_cast<std::uint32_t>(kOverRead.size());
    if (timer_ != nullptr) {
        timer_->time(overDef, "overlaid");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &overDef, &overPass_); kAdded != mrhi_success) {
        return failed("the overlay could not be laid over the picture", kAdded);
    }
    return {};
}

result::Status OverlayPass::write(mrhiPassId upload) {
    if (!enabled_) {
        return {};
    }
    // The pieces' buffer is written whole, a frame of the grid alone
    // writing the piece it does not draw.
    const PieceBlock kNone{};
    const void* kPieces = pieces_.empty() ? static_cast<const void*>(&kNone) : pieces_.data();
    const std::size_t kPiecesBytes = std::max<std::size_t>(pieces_.size(), 1) * sizeof(PieceBlock);
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, &block_, sizeof(OverlayBlock))) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(native_, upload, piecesResource_, 0, kPieces, kPiecesBytes)) != mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(native_, upload, groundResource_, 0, &ground_, sizeof(GroundBlock))) !=
            mrhi_success) {
        return failed("the overlay's pieces could not be written", outcome);
    }
    return {};
}

result::Status OverlayPass::record(const Pipelines& pipelines) {
    if (!enabled_) {
        return {};
    }
    const std::array<mrhiBinding, 3> kPieces = {
        bufferAt(0, blockResource_, sizeof(OverlayBlock)),
        bufferAt(1, piecesResource_, std::max<std::size_t>(pieces_.size(), 1) * sizeof(PieceBlock)),
        depthAt(2, depth_)};
    const std::array<mrhiBinding, 3> kOver = {
        textureAt(0, resolved_), bufferAt(1, groundResource_, sizeof(GroundBlock)), depthAt(2, depth_)};
    const auto kVertices = static_cast<std::uint32_t>(pieces_.size() * 6);
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, drawPass_)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Pipelines,
                                [&] {
                                    return mrhiPass_SetGraphicsPipeline(native_, drawPass_, pipelines.overlay.pipeline);
                                })) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(native_, drawPass_, 0, kPieces.data(), kPieces.size());
                                })) != mrhi_success ||
        (kVertices > 0 && (outcome = mrhiPass_Draw(native_, drawPass_, kVertices, 1, 0, 0)) != mrhi_success) ||
        (outcome = mrhiPass_End(native_, drawPass_)) != mrhi_success) {
        return failed("the overlay's pieces could not be drawn", outcome);
    }
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, overPass_)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Pipelines,
                                [&] {
                                    return mrhiPass_SetGraphicsPipeline(
                                        native_, overPass_, pipelines.overlaid.pipeline);
                                })) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(native_, overPass_, 0, kOver.data(), kOver.size());
                                })) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, overPass_, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, overPass_)) != mrhi_success) {
        return failed("the overlay could not be laid over the picture", outcome);
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
