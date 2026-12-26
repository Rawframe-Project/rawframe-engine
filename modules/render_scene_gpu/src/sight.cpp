#include "sight.h"

#include "environment.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "tables.h"

#include <algorithm>
#include <maul-rhi/encoder.h>
#include <maul-rhi/resources.h>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// The sides of the entry's workgroup.
constexpr std::uint32_t kGroup = 8;
/// The answer where the question failed: each mirror asked about is seen.
constexpr std::uint32_t kAllSeen = ~std::uint32_t{0};

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind, mrhiTextureAspect aspect = {}) noexcept {
    return mrhiAccess{.resource = resource,
                      .kind = kind,
                      .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = aspect}};
}

std::array<float, 4> withLast(const std::array<float, 3>& first, float last) noexcept {
    return {first[0], first[1], first[2], last};
}

} // namespace

void MirrorSight::declare(const render_scene::SceneFrame& frame,
                          bool made,
                          const FrameBlock& view,
                          std::uint32_t width,
                          std::uint32_t height,
                          std::vector<mrhiAccess>& writes) {
    enabled_ = made && !frame.mirrorsAsked.empty() && frame.mirrorsSeen != nullptr;
    if (!enabled_) {
        return;
    }
    into_ = frame.mirrorsSeen;
    width_ = width;
    height_ = height;
    const std::size_t kCount = std::min(frame.mirrorsAsked.size(), block_.surfaces.size());
    block_.toPoint = inverseOf(view.viewProjection);
    block_.size = {static_cast<float>(width), static_cast<float>(height), static_cast<float>(kCount), 0};
    for (std::size_t at = 0; at < kCount; ++at) {
        const render_scene::MirrorAsked& kAsked = frame.mirrorsAsked[at];
        block_.surfaces.at(at) = {.plane = withLast(kAsked.normal, kAsked.offset),
                                  .middle = withLast(kAsked.middle, kAsked.waves),
                                  .across = withLast(kAsked.across, 0),
                                  .along = withLast(kAsked.along, 0)};
    }
    for (const auto& [kBytes, kInto] :
         {std::pair{sizeof(LookingBlock), &blockResource_}, std::pair{sizeof(std::uint32_t), &seenResource_}}) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = kBytes;
        if (const mrhiResult kDeclared = mrhiDeclareBuffer(native_, &def, kInto); kDeclared != mrhi_success) {
            leave(failed("which mirrors are seen could not be declared", kDeclared).error());
            return;
        }
        writes.push_back(wholeOf(*kInto, mrhi_accessCopyDestination));
    }
}

void MirrorSight::addPass(render::Frame& open, mrhiResourceId depth, mrhiResourceId surfaces) {
    if (!enabled_) {
        return;
    }
    depth_ = depth;
    surfaces_ = surfaces;
    const std::array<mrhiAccess, 4> kLooked = {wholeOf(blockResource_, mrhi_accessUniform),
                                               wholeOf(depth_, mrhi_accessSampled, mrhi_aspectDepthOnly),
                                               wholeOf(seenResource_, mrhi_accessStorageReadWrite),
                                               wholeOf(surfaces_, mrhi_accessSampled)};
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = kLooked.data();
    def.accessCount = static_cast<std::uint32_t>(kLooked.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &look_); kAdded != mrhi_success) {
        leave(failed("the pass that finds which mirrors are seen could not be added", kAdded).error());
        return;
    }
    open.told.push_back({.buffer = render::requestKey(seenResource_.index1, seenResource_.generation), .into = into_});
}

result::Status MirrorSight::write(mrhiPassId upload) const {
    constexpr std::uint32_t kNone = 0;
    if (mrhiResult outcome = mrhi_success;
        enabled_ &&
        ((outcome = mrhiPass_WriteBuffer(native_, upload, blockResource_, 0, &block_, sizeof(block_))) !=
             mrhi_success ||
         (outcome = mrhiPass_WriteBuffer(native_, upload, seenResource_, 0, &kNone, sizeof(kNone))) != mrhi_success)) {
        return failed("which mirrors are asked about could not be written", outcome);
    }
    return {};
}

void MirrorSight::record(const Pipelines& pipelines) {
    if (!enabled_) {
        return;
    }
    const std::array<mrhiBinding, 4> kLooked = {bufferAt(0, blockResource_, sizeof(LookingBlock)),
                                                depthAt(1, depth_),
                                                bufferAt(2, seenResource_, sizeof(std::uint32_t)),
                                                textureAt(3, surfaces_)};
    mrhiResult outcome = mrhiPass_Begin(native_, look_);
    if (outcome != mrhi_success) {
        leave(failed("which mirrors are seen could not be asked", outcome).error());
        return;
    }
    if ((outcome = mrhiPass_SetComputePipeline(native_, look_, pipelines.mirrorLook.compute)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, look_, 0, kLooked.data(), kLooked.size())) != mrhi_success ||
        (outcome = mrhiPass_Dispatch(
             native_, look_, (width_ + kGroup - 1) / kGroup, (height_ + kGroup - 1) / kGroup, 1)) != mrhi_success) {
        leave(failed("which mirrors are seen could not be found", outcome).error());
    }
    // Begun, it is ended whatever came of it: the frame is not submitted with a
    // pass left open.
    if ((outcome = mrhiPass_End(native_, look_)) != mrhi_success) {
        leave(failed("the pass that finds which mirrors are seen could not end", outcome).error());
    }
}

void MirrorSight::leave(const result::Error& why) {
    enabled_ = false;
    *into_ = kAllSeen;
    if (!said_) {
        said_ = true;
        unasked_ = why.clone();
    }
}

} // namespace rawframe::render_scene_gpu
