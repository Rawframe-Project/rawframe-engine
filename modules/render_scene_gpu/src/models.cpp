#include "models.h"

#include "tables.h"

#include <maul-rhi/encoder.h>
#include <maul-rhi/resources.h>
#include <optional>
#include <tuple>

namespace rawframe::render_scene_gpu {

ModelPasses::ModelPasses(mrhiDevice* native) noexcept : native_(native) {
}

namespace {

/// The most levels the copy behind transmitting models halves into, the
/// first its own size.
constexpr std::uint32_t kMostBehindLevels = 7;

} // namespace

result::Status ModelPasses::declare(std::uint32_t width,
                                    std::uint32_t height,
                                    std::uint32_t samples,
                                    bool surfaced,
                                    bool bends,
                                    bool transmits,
                                    bool blurred) {
    samples_ = samples;
    surfaced_ = surfaced;
    bends_ = surfaced && bends;
    transmits_ = transmits;
    width_ = width;
    height_ = height;
    behind_ = {};
    halving_.clear();
    // Halved while both sides stay at least four texels, as the bloom's
    // chain is.
    behindLevels_ = 1;
    for (std::uint32_t across = width, down = height;
         blurred && behindLevels_ < kMostBehindLevels && across >= 8 && down >= 8;
         across /= 2, down /= 2) {
        ++behindLevels_;
    }
    surfaces_ = {};
    bent_ = {};
    sampledScene_ = {};
    sampledMotion_ = {};
    sampledDepth_ = {};
    sampledSurfaces_ = {};
    sampledBent_ = {};
    resolve_ = {};
    // The lit pipeline writes the motion whether or not it is read; the
    // twins only where the frame is multisampled.
    for (const auto& [kFormat, kMade, kSamples, kWanted] :
         {std::tuple{kSceneFormat, &scene_, 1U, true},
          std::tuple{kMotionFormat, &motion_, 1U, true},
          std::tuple{kDepthFormat, &depth_, 1U, true},
          std::tuple{kSurfaceFormat, &surfaces_, 1U, surfaced},
          std::tuple{kBentFormat, &bent_, 1U, bends_},
          std::tuple{kSceneFormat, &sampledScene_, samples, samples > 1},
          std::tuple{kMotionFormat, &sampledMotion_, samples, samples > 1},
          std::tuple{kDepthFormat, &sampledDepth_, samples, samples > 1},
          std::tuple{kSurfaceFormat, &sampledSurfaces_, samples, samples > 1 && surfaced},
          std::tuple{kBentFormat, &sampledBent_, samples, samples > 1 && bends_},
          std::tuple{kSceneFormat, &behind_, 1U, transmits}}) {
        if (!kWanted) {
            continue;
        }
        mrhiTextureDef def = mrhiDefaultTextureDef();
        def.format = kFormat;
        def.width = width;
        def.height = height;
        def.sampleCount = kSamples;
        def.mipLevels = kMade == &behind_ ? behindLevels_ : 1;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &def, kMade); kDeclared != mrhi_success) {
            return failed("a target of the models' passes could not be declared", kDeclared);
        }
    }
    return {};
}

mrhiDepthTarget ModelPasses::depthTarget() const noexcept {
    return mrhiDepthTarget{.resource = samples_ > 1 ? sampledDepth_ : depth_,
                           .mip = 0,
                           .layer = 0,
                           .depthLoad = mrhi_loadClear,
                           .depthStore = mrhi_storeKeep,
                           .clearDepth = 0,
                           // Depth32Float has no stencil: keep and keep stand for none.
                           .stencilLoad = mrhi_loadKeep,
                           .stencilStore = mrhi_storeKeep,
                           .clearStencil = 0,
                           .readOnly = false};
}

namespace {

/// A target cleared to `clear`; multisampled, its samples resolved into
/// its one-sample twin as its pass ends, which keeps them no longer.
void target(mrhiColorTarget& into, mrhiResourceId many, mrhiResourceId single, mrhiColor clear) noexcept {
    const bool kSampled = many.index1 != 0;
    into.resource = kSampled ? many : single;
    into.resolve = kSampled ? single : mrhiResourceId{};
    into.store = kSampled ? mrhi_storeDiscard : mrhi_storeKeep;
    into.load = mrhi_loadClear;
    into.clear = clear;
}

} // namespace

result::Status ModelPasses::addPrepass(const std::vector<mrhiAccess>& reads) {
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    if (surfaced_) {
        target(def.colorTargets[0], sampledSurfaces_, surfaces_, {.red = 0, .green = 1, .blue = 0, .alpha = 1});
        def.colorTargetCount = 1;
    }
    if (bends_) {
        target(def.colorTargets[1], sampledBent_, bent_, {.red = 0.5F, .green = 1, .blue = 0.5F, .alpha = 1});
        def.colorTargetCount = 2;
    }
    def.depthTarget = depthTarget();
    if (timer_ != nullptr) {
        timer_->time(def, "depth");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &prepass_); kAdded != mrhi_success) {
        return failed("the depth pass could not be added", kAdded);
    }
    if (samples_ == 1) {
        return {};
    }
    // The multisampled depth's first sample, into the one-sample depth the
    // screen-space effects and the post chain read.
    const mrhiAccess kSamples{
        .resource = sampledDepth_,
        .kind = mrhi_accessSampled,
        .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly}};
    mrhiPassDef resolveDef = mrhiDefaultPassDef();
    resolveDef.accesses = &kSamples;
    resolveDef.accessCount = 1;
    resolveDef.depthTarget = depthTarget();
    resolveDef.depthTarget.resource = depth_;
    resolveDef.depthTarget.depthLoad = mrhi_loadDiscard;
    if (const mrhiResult kAdded = mrhiAddPass(native_, &resolveDef, &resolve_); kAdded != mrhi_success) {
        return failed("the depth's resolve could not be added", kAdded);
    }
    return {};
}

result::Status ModelPasses::addLitPass(const std::vector<mrhiAccess>& reads) {
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    target(def.colorTargets[0], sampledScene_, scene_, {.red = 0, .green = 0, .blue = 0, .alpha = 1});
    target(def.colorTargets[1], sampledMotion_, motion_, {.red = 0, .green = 0, .blue = 0, .alpha = 0});
    def.colorTargetCount = 2;
    def.depthTarget = depthTarget();
    def.depthTarget.depthLoad = mrhi_loadKeep;
    def.depthTarget.readOnly = true;
    if (!transmits_) {
        if (timer_ != nullptr) {
            timer_->time(def, "lit");
        }
        if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &lit_); kAdded != mrhi_success) {
            return failed("the models' pass could not be added", kAdded);
        }
        return {};
    }
    // Where a model transmits: the opaque models and the sky, kept,
    // and resolved where multisampled; their light copied; then the
    // translucent models over it, reading the copy.
    for (mrhiColorTarget& kept : std::span{def.colorTargets, def.colorTargetCount}) {
        kept.store = mrhi_storeKeep;
    }
    if (timer_ != nullptr) {
        timer_->time(def, "lit");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &lit_); kAdded != mrhi_success) {
        return failed("the models' pass could not be added", kAdded);
    }
    const std::array<mrhiAccess, 2> kCopied = {
        mrhiAccess{.resource = scene_,
                   .kind = mrhi_accessCopySource,
                   .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = {}}},
        mrhiAccess{.resource = behind_,
                   .kind = mrhi_accessCopyDestination,
                   .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = {}}}};
    mrhiPassDef copy = mrhiDefaultPassDef();
    copy.passClass = mrhi_passTransfer;
    copy.accesses = kCopied.data();
    copy.accessCount = static_cast<std::uint32_t>(kCopied.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &copy, &copying_); kAdded != mrhi_success) {
        return failed("the copy of the opaque models' light could not be added", kAdded);
    }
    // Each level after the first halved from the one before.
    for (std::uint32_t level = 1; level < behindLevels_; ++level) {
        const mrhiAccess kRead{
            .resource = behind_,
            .kind = mrhi_accessSampled,
            .range = {.baseMip = level - 1, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
        mrhiPassDef halved = mrhiDefaultPassDef();
        halved.colorTargets[0].resource = behind_;
        halved.colorTargets[0].mip = level;
        halved.colorTargets[0].load = mrhi_loadDiscard;
        halved.colorTargets[0].store = mrhi_storeKeep;
        halved.colorTargetCount = 1;
        halved.accesses = &kRead;
        halved.accessCount = 1;
        if (const mrhiResult kAdded = mrhiAddPass(native_, &halved, &halving_.emplace_back()); kAdded != mrhi_success) {
            return failed("the levels of the opaque models' light could not be added", kAdded);
        }
    }
    std::vector<mrhiAccess> glassReads = reads;
    glassReads.push_back(
        mrhiAccess{.resource = behind_,
                   .kind = mrhi_accessSampled,
                   .range = {.baseMip = 0, .mipCount = behindLevels_, .baseLayer = 0, .layerCount = 1, .aspect = {}}});
    mrhiPassDef glass = def;
    glass.accesses = glassReads.data();
    glass.accessCount = static_cast<std::uint32_t>(glassReads.size());
    for (mrhiColorTarget& loaded : std::span{glass.colorTargets, glass.colorTargetCount}) {
        loaded.load = mrhi_loadKeep;
    }
    if (timer_ != nullptr) {
        timer_->time(glass, "glass");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &glass, &glass_); kAdded != mrhi_success) {
        return failed("the translucent models' pass could not be added", kAdded);
    }
    return {};
}

result::Status ModelPasses::drawRuns(const Drawing& with,
                                     std::span<mrhiBinding> table,
                                     mrhiPassId pass,
                                     const Asked& single,
                                     const Asked& many,
                                     const Runs& runs,
                                     std::optional<Shaded> shaded) {
    if (runs.empty()) {
        return {};
    }
    // Multisampled, every pipeline's twin taking the frame's samples.
    const mrhiGraphicsPipelineId kEngine = (samples_ > 1 ? many : single).pipeline;
    mrhiGraphicsPipelineId set = kEngine;
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_SetGraphicsPipeline(native_, pass, set)) != mrhi_success) {
        return failed("the models could not be set up", outcome);
    }
    // The instances bound again where a run's are elsewhere than those of
    // the one before.
    std::optional<BufferFrom> placed;
    // The table set again where a run samples another texture than the one
    // before, white for none and for one not held this frame, or
    // where another pipeline is set.
    std::optional<render_scene::SceneTextures> bound;
    for (const Run& run : runs) {
        mrhiGraphicsPipelineId wanted = kEngine;
        if (const Asked* kOwn =
                shaded.has_value() && run.program != nullptr
                    ? with.pipelines->programPipeline(run.program, shaded->shade, shaded->decaled, samples_ > 1)
                    : nullptr;
            kOwn != nullptr) {
            wanted = kOwn->pipeline;
        }
        if (wanted.index1 != set.index1 || wanted.generation != set.generation) {
            if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(native_, pass, wanted);
                kOutcome != mrhi_success) {
                return failed("a material's program could not be set", kOutcome);
            }
            set = wanted;
            bound.reset();
        }
        if (bound != run.texture) {
            bindTexture(*with.textures, *with.pipelines, table[10], table[11], run.texture.base);
            bindTexture(*with.textures, *with.pipelines, table[12], table[13], run.texture.packed);
            bindTexture(*with.textures, *with.pipelines, table[14], table[15], run.texture.emission);
            bindTexture(*with.textures, *with.pipelines, table[16], table[17], run.texture.normal);
            if (const mrhiResult kOutcome = mrhiPass_SetBindings(native_, pass, 0, table.data(), table.size());
                kOutcome != mrhi_success) {
                return failed("a material's texture could not be bound", kOutcome);
            }
            if (wanted.index1 != kEngine.index1 || wanted.generation != kEngine.generation) {
                if (const mrhiResult kOutcome =
                        bindOwnTable(native_, pass, *with.textures, *with.pipelines, *run.program, run.texture);
                    kOutcome != mrhi_success) {
                    return failed("a material's own textures could not be bound", kOutcome);
                }
            }
            bound = run.texture;
        }
        RAWFRAME_TRY(with.held->bind(pass, *run.mesh, posedOf(with.skinning, run)));
        RAWFRAME_TRY(with.held->bindBefore(pass, *run.mesh, posedBeforeOf(with.skinning, run)));
        const BufferFrom kFrom = run.instances.value_or(BufferFrom{.buffer = with.instances});
        if (!placed.has_value() || placed->offset != kFrom.offset || placed->buffer.index1 != kFrom.buffer.index1 ||
            placed->buffer.generation != kFrom.buffer.generation) {
            if (const mrhiResult kOutcome =
                    mrhiPass_SetVertexBuffer(native_, pass, 1, kFrom.buffer, kFrom.offset, MRHI_WHOLE_SIZE);
                kOutcome != mrhi_success) {
                return failed("a model's placements could not be bound", kOutcome);
            }
            placed = kFrom;
        }
        if (const mrhiResult kOutcome =
                run.arguments.has_value()
                    ? mrhiPass_DrawIndexedIndirect(native_, pass, run.arguments->buffer, run.arguments->offset)
                    : mrhiPass_DrawIndexed(native_, pass, run.indexCount, run.count, run.firstIndex, 0, run.first);
            kOutcome != mrhi_success) {
            return failed("a model could not be drawn", kOutcome);
        }
    }
    return {};
}

result::Status ModelPasses::recordPrepass(const Drawing& with) {
    const Pipelines& pipelines = *with.pipelines;
    const Multisampled& kMany = pipelines.multisampled;
    // The prepass, which the occlusion, the reflections, and the contact
    // shadows come after, reads white for them.
    std::array<mrhiBinding, kTableSlots> table = with.table;
    for (const std::uint32_t kSlot : {21U, 22U, 23U}) {
        table[kSlot] = textureAt(kSlot, resourceOf(with.textures->resource(0)));
    }
    if (const mrhiResult kOutcome = mrhiPass_Begin(native_, prepass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not begin", kOutcome);
    }
    // A material's program cuts its masked models and gives its surfaces;
    // the opaque models' depth alone runs its code only where it
    // moves their vertices.
    RAWFRAME_TRY(surfaced_ ? drawRuns(with,
                                      table,
                                      prepass_,
                                      bends_ ? pipelines.bentSurfaces : pipelines.surfaces,
                                      bends_ ? kMany.bentSurfaces : kMany.surfaces,
                                      with.placed->runs,
                                      Shaded{.shade = bends_ ? Shade::BentSurfaces : Shade::Surfaces})
                           : drawRuns(with,
                                      table,
                                      prepass_,
                                      pipelines.depth,
                                      kMany.depth,
                                      with.placed->runs,
                                      Shaded{.shade = Shade::Depth}));
    RAWFRAME_TRY(surfaced_ ? drawRuns(with,
                                      table,
                                      prepass_,
                                      bends_ ? pipelines.cutBentSurfaces : pipelines.cutSurfaces,
                                      bends_ ? kMany.cutBentSurfaces : kMany.cutSurfaces,
                                      with.placed->maskedRuns,
                                      Shaded{.shade = bends_ ? Shade::CutBentSurfaces : Shade::CutSurfaces})
                           : drawRuns(with,
                                      table,
                                      prepass_,
                                      pipelines.cutout,
                                      kMany.cutout,
                                      with.placed->maskedRuns,
                                      Shaded{.shade = Shade::Cut}));
    if (const mrhiResult kOutcome = mrhiPass_End(native_, prepass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not end", kOutcome);
    }
    // The resolve, unless nothing reads the depth it leaves.
    bool resolved = false;
    if (mrhiResult outcome = mrhi_success;
        samples_ > 1 && (outcome = mrhiPass_IsKept(native_, resolve_, &resolved)) != mrhi_success) {
        return failed("the depth's resolve could not be looked at", outcome);
    }
    if (!resolved) {
        return {};
    }
    const std::array<mrhiBinding, 1> kSamples = {depthAt(0, sampledDepth_)};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, resolve_)) != mrhi_success ||
        (outcome = mrhiPass_SetGraphicsPipeline(native_, resolve_, kMany.resolveDepth.pipeline)) != mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, resolve_, 0, kSamples.data(), kSamples.size())) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, resolve_, 3, 1, 0, 0)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, resolve_)) != mrhi_success) {
        return failed("the depth could not be resolved", outcome);
    }
    return {};
}

result::Status ModelPasses::recordLit(const Drawing& with, bool decaled, std::span<const mrhiBinding> sky) {
    const Pipelines& pipelines = *with.pipelines;
    const Multisampled& kMany = pipelines.multisampled;
    std::array<mrhiBinding, kTableSlots> table = with.table;
    if (const mrhiResult kOutcome = mrhiPass_Begin(native_, lit_); kOutcome != mrhi_success) {
        return failed("a scene pass could not begin", kOutcome);
    }
    const Shaded kLit{.shade = Shade::Lit, .decaled = decaled};
    const Shaded kMasked{.shade = Shade::Masked, .decaled = decaled};
    const Shaded kGlass{.shade = Shade::Glass, .decaled = decaled};
    RAWFRAME_TRY(decaled ? drawRuns(with, table, lit_, pipelines.litDecaled, kMany.litDecaled, with.placed->runs, kLit)
                         : drawRuns(with, table, lit_, pipelines.lit, kMany.lit, with.placed->runs, kLit));
    RAWFRAME_TRY(
        decaled ? drawRuns(with,
                           table,
                           lit_,
                           pipelines.maskedLitDecaled,
                           kMany.maskedLitDecaled,
                           with.placed->maskedRuns,
                           kMasked)
                : drawRuns(with, table, lit_, pipelines.maskedLit, kMany.maskedLit, with.placed->maskedRuns, kMasked));
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_SetGraphicsPipeline(native_, lit_, (samples_ > 1 ? kMany.sky : pipelines.sky).pipeline)) !=
            mrhi_success ||
        (outcome = mrhiPass_SetBindings(native_, lit_, 0, sky.data(), sky.size())) != mrhi_success ||
        (outcome = mrhiPass_Draw(native_, lit_, 3, 1, 0, 0)) != mrhi_success) {
        return failed("the sky could not be drawn", outcome);
    }
    // Where a model transmits, the translucent are drawn in a pass of their
    // own, over a copy of what came before, which their table's slot 28
    // reads.
    mrhiPassId translucent = lit_;
    if (transmits_) {
        if (const mrhiResult kOutcome = mrhiPass_End(native_, lit_); kOutcome != mrhi_success) {
            return failed("a scene pass could not end", kOutcome);
        }
        const mrhiTextureCopy kFrom{.resource = scene_};
        const mrhiTextureCopy kTo{.resource = behind_};
        const mrhiExtent3d kExtent{.width = width_, .height = height_, .depthOrLayers = 1};
        if (mrhiResult outcome = mrhi_success;
            (outcome = mrhiPass_Begin(native_, copying_)) != mrhi_success ||
            (outcome = mrhiPass_CopyTexture(native_, copying_, &kFrom, &kTo, &kExtent)) != mrhi_success ||
            (outcome = mrhiPass_End(native_, copying_)) != mrhi_success) {
            return failed("the opaque models' light could not be copied", outcome);
        }
        for (std::size_t at = 0; at < halving_.size(); ++at) {
            mrhiBinding before = textureAt(0, behind_);
            before.range.baseMip = static_cast<std::uint32_t>(at);
            before.range.mipCount = 1;
            const std::array<mrhiBinding, 2> kBindings = {before, samplerAt(1, pipelines.filteredSampler)};
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_Begin(native_, halving_[at])) != mrhi_success ||
                (outcome = mrhiPass_SetGraphicsPipeline(native_, halving_[at], pipelines.bloomDown.pipeline)) !=
                    mrhi_success ||
                (outcome = mrhiPass_SetBindings(native_, halving_[at], 0, kBindings.data(), kBindings.size())) !=
                    mrhi_success ||
                (outcome = mrhiPass_Draw(native_, halving_[at], 3, 1, 0, 0)) != mrhi_success ||
                (outcome = mrhiPass_End(native_, halving_[at])) != mrhi_success) {
                return failed("the opaque models' light could not be halved", outcome);
            }
        }
        if (const mrhiResult kOutcome = mrhiPass_Begin(native_, glass_); kOutcome != mrhi_success) {
            return failed("a scene pass could not begin", kOutcome);
        }
        translucent = glass_;
        table[28] = textureAt(28, behind_);
        table[28].range.mipCount = behindLevels_;
    }
    RAWFRAME_TRY(
        decaled
            ? drawRuns(with,
                       table,
                       translucent,
                       pipelines.glassDecaled,
                       kMany.glassDecaled,
                       with.placed->translucentRuns,
                       kGlass)
            : drawRuns(with, table, translucent, pipelines.glass, kMany.glass, with.placed->translucentRuns, kGlass));
    if (const mrhiResult kOutcome = mrhiPass_End(native_, translucent); kOutcome != mrhi_success) {
        return failed("a scene pass could not end", kOutcome);
    }
    return {};
}

mrhiResourceId ModelPasses::scene() const noexcept {
    return scene_;
}

mrhiResourceId ModelPasses::motion() const noexcept {
    return motion_;
}

mrhiResourceId ModelPasses::depth() const noexcept {
    return depth_;
}

mrhiResourceId ModelPasses::surfaces() const noexcept {
    return surfaces_;
}

mrhiResourceId ModelPasses::bent() const noexcept {
    return bent_;
}

std::uint32_t ModelPasses::samples() const noexcept {
    return samples_;
}

bool ModelPasses::surfaced() const noexcept {
    return surfaced_;
}

} // namespace rawframe::render_scene_gpu
