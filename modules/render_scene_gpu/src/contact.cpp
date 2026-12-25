#include "contact.h"

#include "environment.h"
#include "rawframe/base/rf_lap.h"
#include "tables.h"

#include <algorithm>
#include <maul-rhi/encoder.h>
#include <span>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

} // namespace

ContactPass::ContactPass(mrhiDevice* native) noexcept : native_(native) {
}

bool ContactPass::asked(const render_scene::SceneFrame& frame) noexcept {
    return frame.contactShadows.enabled || !frame.particles.shadows.empty();
}

bool ContactPass::tells(const render_scene::SceneFrame& frame) noexcept {
    // The translucent ones, the last, are not in the depth it reads.
    const std::span kOpaque =
        std::span{frame.draws}.first(frame.draws.size() - std::min(frame.translucent, frame.draws.size()));
    return frame.contactShadows.enabled && std::ranges::any_of(kOpaque, &render_scene::SceneDraw::castsNothing);
}

result::Status ContactPass::declare(const render_scene::SceneFrame& frame,
                                    bool made,
                                    const LandShadow& land,
                                    const FrameBlock& block,
                                    std::uint32_t width,
                                    std::uint32_t height,
                                    std::vector<mrhiAccess>& writes) {
    enabled_ = (asked(frame) || land.enabled()) && made;
    if (!enabled_) {
        return {};
    }
    // The near plane, where the projection keeps it (reversed-Z).
    block_ = ContactBlock{.toPoint = inverseOf(block.viewProjection),
                          .viewProjection = block.viewProjection,
                          .toSun = block.toSun,
                          .settings = {frame.contactShadows.enabled ? frame.contactShadows.length : 0.0F,
                                       frame.projection[14],
                                       static_cast<float>(frame.particles.shadows.size()),
                                       land.enabled() ? 1.0F : 0.0F}};
    if (land.enabled()) {
        block_.eye = land.placeOf(frame.eye);
        block_.land = {frame.lights.sunWidth, land.cell(), 0, 0};
        block_.far = {frame.halfLine, LandShadow::discOf(frame), 0, 0};
    }
    block_.land[2] = tells(frame) ? 1.0F : 0.0F;
    bodies_ = &frame.particles;
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.format = kContactFormat;
    def.width = width;
    def.height = height;
    if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &lit_); kDeclared != mrhi_success) {
        return failed("the contact shadows' target could not be declared", kDeclared);
    }
    mrhiBufferDef blockDef = mrhiDefaultBufferDef();
    blockDef.size = sizeof(ContactBlock);
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &blockDef, &blockResource_); kOutcome != mrhi_success) {
        return failed("the contact shadows' view could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(blockResource_, mrhi_accessCopyDestination));
    for (const auto& [kInto, kBytes] :
         {std::pair{&shadowsResource_, shadowBytes()}, std::pair{&cellsResource_, cellBytes()}}) {
        mrhiBufferDef bodies = mrhiDefaultBufferDef();
        bodies.size = kBytes;
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &bodies, kInto); kOutcome != mrhi_success) {
            return failed("the bodies' shadows could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(*kInto, mrhi_accessCopyDestination));
    }
    return {};
}

std::uint64_t ContactPass::shadowBytes() const noexcept {
    return std::max<std::size_t>(bodies_->shadows.size(), 1) * sizeof(particles::BodyShadow);
}

std::uint64_t ContactPass::cellBytes() const noexcept {
    return std::max<std::size_t>(bodies_->shadowCells.size(), 1) * sizeof(particles::ShadowCell);
}

bool ContactPass::enabled() const noexcept {
    return enabled_;
}

bool ContactPass::close() const noexcept {
    return enabled_ && block_.settings[0] > 0;
}

mrhiResourceId ContactPass::lit() const noexcept {
    return lit_;
}

result::Status ContactPass::addPasses(
    mrhiResourceId depth, mrhiResourceId surfaces, bool surfaced, const LandShadow& land, mrhiResourceId none) {
    if (!enabled_) {
        return {};
    }
    depth_ = depth;
    surfaces_ = surfaced ? surfaces : none;
    // Until the surfaces' pipelines are made there is nothing to tell by.
    block_.land[2] = surfaced ? block_.land[2] : 0.0F;
    reaches_ = land.enabled() ? land.map() : none;
    heights_ = land.enabled() ? land.heights() : none;
    const std::array<mrhiAccess, 7> kReads = {mrhiAccess{.resource = depth_,
                                                         .kind = mrhi_accessSampled,
                                                         .range = {.baseMip = 0,
                                                                   .mipCount = MRHI_REMAINING,
                                                                   .baseLayer = 0,
                                                                   .layerCount = 1,
                                                                   .aspect = mrhi_aspectDepthOnly}},
                                              wholeOf(blockResource_, mrhi_accessUniform),
                                              wholeOf(shadowsResource_, mrhi_accessStorageRead),
                                              wholeOf(cellsResource_, mrhi_accessStorageRead),
                                              wholeOf(surfaces_, mrhi_accessSampled),
                                              wholeOf(reaches_, mrhi_accessSampled),
                                              wholeOf(heights_, mrhi_accessSampled)};
    mrhiPassDef def = mrhiDefaultPassDef();
    def.colorTargets[0].resource = lit_;
    def.colorTargets[0].load = mrhi_loadDiscard;
    def.colorTargets[0].store = mrhi_storeKeep;
    def.colorTargetCount = 1;
    def.accesses = kReads.data();
    def.accessCount = static_cast<std::uint32_t>(kReads.size());
    if (timer_ != nullptr) {
        timer_->time(def, "contact and land shadows");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &pass_); kAdded != mrhi_success) {
        return failed("the contact shadows' pass could not be added", kAdded);
    }
    return {};
}

result::Status ContactPass::write(mrhiPassId upload) {
    if (!enabled_) {
        return {};
    }
    // Where no body casts one, one of nothing.
    constexpr particles::BodyShadow kNone;
    const bool kCast = !bodies_->shadows.empty();
    const void* const kShadows = kCast ? static_cast<const void*>(bodies_->shadows.data()) : &kNone;
    const void* const kCells = kCast ? static_cast<const void*>(bodies_->shadowCells.data()) : &kNone;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, &block_, sizeof(ContactBlock))) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(native_, upload, shadowsResource_, 0, kShadows, shadowBytes())) !=
            mrhi_success ||
        (outcome = mrhiPass_WriteBuffer(native_, upload, cellsResource_, 0, kCells, cellBytes())) != mrhi_success) {
        return failed("the contact shadows' view could not be written", outcome);
    }
    return {};
}

result::Status ContactPass::record(const Pipelines& pipelines) {
    if (!enabled_) {
        return {};
    }
    const std::array<mrhiBinding, 7> kBindings = {depthAt(0, depth_),
                                                  bufferAt(1, blockResource_, sizeof(ContactBlock)),
                                                  bufferAt(2, shadowsResource_, shadowBytes()),
                                                  bufferAt(3, cellsResource_, cellBytes()),
                                                  textureAt(4, surfaces_),
                                                  textureAt(5, reaches_),
                                                  textureAt(6, heights_)};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass_)) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Pipelines,
                                [&] {
                                    return mrhiPass_SetGraphicsPipeline(
                                        native_, pass_, pipelines.contactShade.pipeline);
                                })) != mrhi_success ||
        (outcome = base::rfCall(base::RfCount::Tables,
                                [&] {
                                    return mrhiPass_SetBindings(native_, pass_, 0, kBindings.data(), kBindings.size());
                                })) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, pass_, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, pass_)) != mrhi_success) {
        return failed("the contact shadows could not be drawn", outcome);
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
