#include "mirror.h"

#include "environment.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <maul-rhi/encoder.h>
#include <maul-rhi/resources.h>
#include <span>

namespace rawframe::render_scene_gpu {

namespace {

/// The picture's levels at most: past these a rough surface's blur fades
/// out with the reflection.
constexpr std::uint32_t kMostLevels = 7;

mrhiAccess levelsOf(mrhiResourceId resource, mrhiAccessKind kind, std::uint32_t first, std::uint32_t count) noexcept {
    return mrhiAccess{.resource = resource,
                      .kind = kind,
                      .range = {.baseMip = first, .mipCount = count, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
}

/// `matrix`, which takes places relative to the view's eye, taking places
/// relative to one `way` from it.
Matrix4 movedBy(const Matrix4& matrix, const std::array<float, 3>& way) noexcept {
    Matrix4 made = matrix;
    for (std::size_t row = 0; row < 4; ++row) {
        made[12 + row] += (matrix[row] * way[0]) + (matrix[4 + row] * way[1]) + (matrix[8 + row] * way[2]);
    }
    return made;
}

} // namespace

MirrorPass::MirrorPass(mrhiDevice* native) noexcept
    : native_(native), skinning_(native), models_(native), shadows_(native, false) {
}

const MirrorSeen* MirrorPass::seen() const noexcept {
    return enabled_ && !pane_ ? &seen_ : nullptr;
}

const MirrorSeen* MirrorPass::pane() const noexcept {
    return enabled_ && pane_ ? &seen_ : nullptr;
}

std::size_t MirrorPass::drawn() const noexcept {
    return enabled_ ? buffers_.placed.runs.size() + buffers_.placed.maskedRuns.size() +
                          buffers_.placed.waterRuns.size() + buffers_.placed.translucentRuns.size()
                    : 0;
}

result::Status MirrorPass::declare(const render_scene::SceneFrame& frame,
                                   bool made,
                                   bool skinned,
                                   const std::map<std::uint64_t, const HeldMesh*>& usable,
                                   const MirroredPlants& plants,
                                   const ViewBuffers& view,
                                   const ProbeAtlas& probes,
                                   std::uint32_t width,
                                   std::uint32_t height,
                                   std::uint32_t samples,
                                   std::vector<mrhiAccess>& writes) {
    enabled_ = made && frame.mirror.has_value() && frame.mirror->frame != nullptr;
    if (!enabled_) {
        return {};
    }
    const render_scene::SceneMirror& kMirror = *frame.mirror;
    const render_scene::SceneFrame& kShown = *kMirror.frame;
    pane_ = kMirror.pane;
    const auto kSide = [&kMirror](std::uint32_t whole) {
        return std::max(static_cast<std::uint32_t>(std::ceil(static_cast<float>(whole) * kMirror.resolution)), 1U);
    };
    width_ = kSide(width);
    height_ = kSide(height);
    // A model the view could not draw either is counted there.
    std::uint64_t leftOut = 0;
    buffers_.take(kShown, usable, width_, height_, leftOut);
    std::erase_if(buffers_.placed.translucentRuns, [](const Run& run) {
        return run.program != nullptr && run.program->transmits;
    });
    const auto kJoin = [](Runs& into, const Runs& from) {
        into.insert(into.end(), from.begin(), from.end());
    };
    kJoin(buffers_.placed.runs, plants.seen.solid);
    kJoin(buffers_.placed.maskedRuns, plants.seen.masked);
    for (std::size_t at = 0; at < plants.cascades.size(); ++at) {
        kJoin(buffers_.placed.cascadeRuns[at].solid, plants.cascades[at].solid);
        kJoin(buffers_.placed.cascadeRuns[at].masked, plants.cascades[at].masked);
    }
    // From the mirror's eye to the view's: twice as far as the view's is
    // before the surface.
    std::array<float, 3> shift{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        shift[axis] = 2 * kMirror.offset * kMirror.normal[axis];
    }
    FrameBlock& block = buffers_.block;
    block.environment = view.block.environment;
    block.irradiance = view.block.irradiance;
    block.land = view.block.land;
    block.landInSun = view.block.landInSun;
    block.mode = view.block.mode;
    block.mirror = {kMirror.normal[0], kMirror.normal[1], kMirror.normal[2], kMirror.offset};
    block.reflections = {0, 0, 0, kMirror.pane ? kMirror.reach : 0.0F};
    block.air = view.block.air;
    shadowed_ = kShown.shadows.count > 0;
    if (!shadowed_) {
        block.cascadeFar = view.block.cascadeFar;
        block.cascadeTexel = view.block.cascadeTexel;
        block.shadow = view.block.shadow;
        for (std::size_t at = 0; at < block.cascades.size(); ++at) {
            block.cascades[at] = movedBy(view.block.cascades[at], {-shift[0], -shift[1], -shift[2]});
        }
    }
    const Matrix4 kToPoint = inverseOf(block.viewProjection);
    // The sky through the air from the surface on: from as high as that is.
    buffers_.sky = skyOf(kShown, block, kToPoint);
    buffers_.sky.air = view.sky.air;
    buffers_.sky.air.eye[0] -= kMirror.offset * kMirror.normal[1];
    // The sky is past every room, and its pass does not know where on the
    // surface a way begins: the open air's light all along it.
    buffers_.sky.air.eye[1] = 0;
    // Its probes lie behind the view's in their buffer, which the view's
    // table binds.
    block.decals[1] = static_cast<float>(probes.mirrored());
    RAWFRAME_TRY(buffers_.declare(native_, writes));
    RAWFRAME_TRY(skinning_.declare(kShown, usable, skinned, writes));
    if (shadowed_) {
        RAWFRAME_TRY(shadows_.declare(kShown, block, writes));
    }
    RAWFRAME_TRY(models_.declare(
        width_,
        height_,
        samples,
        false,
        false,
        {.waters = !buffers_.placed.waterRuns.empty(), .translucent = !buffers_.placed.translucentRuns.empty()}));
    seen_ = MirrorSeen{.depth = models_.depth(),
                       .viewProjection = block.viewProjection,
                       .toPoint = kToPoint,
                       .surface = {kMirror.normal[0], kMirror.normal[1], kMirror.normal[2], kMirror.offset},
                       .waves = kMirror.waves,
                       .share = kMirror.share,
                       .shift = shift,
                       .window = {(kMirror.window[0] + 1) / 2,
                                  (1 - kMirror.window[3]) / 2,
                                  (kMirror.window[2] + 1) / 2,
                                  (1 - kMirror.window[1]) / 2}};
    for (std::uint32_t across = width_, down = height_; seen_.levels < kMostLevels && across >= 8 && down >= 8;
         across /= 2, down /= 2) {
        ++seen_.levels;
    }
    mrhiTextureDef def = mrhiDefaultTextureDef();
    def.format = kSceneFormat;
    def.width = width_;
    def.height = height_;
    def.mipLevels = seen_.levels;
    if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, &seen_.picture); kDeclared != mrhi_success) {
        return failed("a mirror's picture could not be declared", kDeclared);
    }
    return {};
}

result::Status MirrorPass::addDepth(const DeviceMeshes& meshes, const std::vector<mrhiAccess>& reads) {
    if (!enabled_) {
        return {};
    }
    reads_ = reads;
    RAWFRAME_TRY(skinning_.addPass(meshes, reads_));
    buffers_.drawnBy(reads_);
    if (shadowed_) {
        RAWFRAME_TRY(shadows_.addPasses(reads_));
        shadows_.readBy(reads_);
    }
    buffers_.litBy(reads_);
    return models_.addPrepass(reads_);
}

result::Status MirrorPass::addLight(const std::vector<mrhiAccess>& late) {
    if (!enabled_) {
        return {};
    }
    reads_.insert(reads_.end(), late.begin(), late.end());
    RAWFRAME_TRY(models_.addWaterPrepass(reads_));
    RAWFRAME_TRY(models_.addLitPass(reads_, pane_));
    const std::array<mrhiAccess, 2> kCopied = {levelsOf(models_.scene(), mrhi_accessCopySource, 0, 1),
                                               levelsOf(seen_.picture, mrhi_accessCopyDestination, 0, 1)};
    mrhiPassDef copy = mrhiDefaultPassDef();
    copy.accesses = kCopied.data();
    copy.accessCount = static_cast<std::uint32_t>(kCopied.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &copy, &copying_); kAdded != mrhi_success) {
        return failed("the copy of a mirror's light could not be added", kAdded);
    }
    halving_.clear();
    for (std::uint32_t level = 1; level < seen_.levels; ++level) {
        const mrhiAccess kRead = levelsOf(seen_.picture, mrhi_accessSampled, level - 1, 1);
        mrhiPassDef halved = mrhiDefaultPassDef();
        halved.colorTargets[0].resource = seen_.picture;
        halved.colorTargets[0].mip = level;
        halved.colorTargets[0].load = mrhi_loadDiscard;
        halved.colorTargets[0].store = mrhi_storeKeep;
        halved.colorTargetCount = 1;
        halved.accesses = &kRead;
        halved.accessCount = 1;
        if (const mrhiResult kAdded = mrhiAddPass(native_, &halved, &halving_.emplace_back()); kAdded != mrhi_success) {
            return failed("the levels of a mirror's picture could not be added", kAdded);
        }
    }
    return {};
}

result::Status MirrorPass::write(mrhiPassId upload) {
    if (!enabled_) {
        return {};
    }
    RAWFRAME_TRY(buffers_.write(native_, upload));
    RAWFRAME_TRY(skinning_.write(upload));
    if (shadowed_) {
        RAWFRAME_TRY(shadows_.write(upload));
    }
    return {};
}

Drawing MirrorPass::ownOf(const Drawing& view) const {
    Drawing own = view;
    own.skinning = &skinning_;
    own.instances = buffers_.instances;
    own.placed = &buffers_.placed;
    buffers_.bind(own.table);
    if (shadowed_) {
        own.table[1] = depthAt(1, shadows_.sunMap());
    }
    return own;
}

result::Status MirrorPass::recordDepth(const Drawing& view) {
    if (!enabled_) {
        return {};
    }
    RAWFRAME_TRY(skinning_.record(*view.pipelines, *view.held));
    if (shadowed_) {
        const Casting kCasting{.native = native_,
                               .pipelines = view.pipelines,
                               .held = view.held,
                               .skinning = &skinning_,
                               .textures = view.textures,
                               .instances = buffers_.instances,
                               .materials = buffers_.materialsResource,
                               .materialsBytes = buffers_.materialsBytes()};
        RAWFRAME_TRY(shadows_.record(kCasting, buffers_.placed));
    }
    return models_.recordPrepass(ownOf(view));
}

result::Status MirrorPass::recordLight(const Drawing& view, std::array<mrhiBinding, 4> sky) {
    if (!enabled_) {
        return {};
    }
    const Drawing kOwn = ownOf(view);
    sky[0] = bufferAt(0, buffers_.skyResource, sizeof(SkyBlock));
    RAWFRAME_TRY(models_.recordWaterPrepass(kOwn));
    // Through a pane one sees the sky itself.
    RAWFRAME_TRY(models_.recordLit(kOwn, false, pane_ ? std::span<const mrhiBinding>{} : sky));
    const mrhiTextureCopy kFrom{.resource = models_.scene()};
    const mrhiTextureCopy kTo{.resource = seen_.picture};
    const mrhiExtent3d kExtent{.width = width_, .height = height_, .depthOrLayers = 1};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, copying_)) != mrhi_success ||
        (outcome = mrhiPass_CopyTexture(native_, copying_, &kFrom, &kTo, &kExtent)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, copying_)) != mrhi_success) {
        return failed("a mirror's light could not be copied", outcome);
    }
    for (std::size_t at = 0; at < halving_.size(); ++at) {
        mrhiBinding before = textureAt(0, seen_.picture);
        before.range.baseMip = static_cast<std::uint32_t>(at);
        before.range.mipCount = 1;
        const std::array<mrhiBinding, 2> kBindings = {before, samplerAt(1, view.pipelines->filteredSampler)};
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, halving_[at])) != mrhi_success ||
            (outcome = mrhiPass_SetGraphicsPipeline(native_, halving_[at], view.pipelines->mirrorDown.pipeline)) !=
                mrhi_success ||
            (outcome = mrhiPass_SetBindings(native_, halving_[at], 0, kBindings.data(), kBindings.size())) !=
                mrhi_success ||
            (outcome = mrhiPass_Draw(native_, halving_[at], 3, 1, 0, 0)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, halving_[at])) != mrhi_success) {
            return failed("a mirror's picture could not be halved", outcome);
        }
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
