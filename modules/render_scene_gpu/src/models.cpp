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

result::Status ModelPasses::declare(
    std::uint32_t width, std::uint32_t height, std::uint32_t samples, bool surfaced, bool bends, const Seeing& seeing) {
    samples_ = samples;
    surfaced_ = surfaced;
    bends_ = surfaced && bends;
    seeing_ = seeing;
    width_ = width;
    height_ = height;
    behind_ = {};
    halving_.clear();
    // Halved while both sides stay at least four texels, as the bloom's
    // chain is.
    behindLevels_ = 1;
    for (std::uint32_t across = width, down = height;
         seeing.transmits && seeing.blurred && behindLevels_ < kMostBehindLevels && across >= 8 && down >= 8;
         across /= 2, down /= 2) {
        ++behindLevels_;
    }
    solidDepth_ = {};
    panes_ = {};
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
          std::tuple{kDepthFormat, &solidDepth_, 1U, seeing.waters},
          std::tuple{kDepthFormat, &panes_, 1U, seeing.parted},
          std::tuple{kSurfaceFormat, &surfaces_, 1U, surfaced},
          std::tuple{kBentFormat, &bent_, 1U, bends_},
          std::tuple{kSceneFormat, &sampledScene_, samples, samples > 1},
          std::tuple{kMotionFormat, &sampledMotion_, samples, samples > 1},
          std::tuple{kDepthFormat, &sampledDepth_, samples, samples > 1},
          std::tuple{kSurfaceFormat, &sampledSurfaces_, samples, samples > 1 && surfaced},
          std::tuple{kBentFormat, &sampledBent_, samples, samples > 1 && bends_},
          std::tuple{kSceneFormat, &behind_, 1U, seeing.transmits || seeing.waters}}) {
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
    return mrhiDepthTarget{.resource = samples_ > 1 ? sampledDepth_ : solidDepth(),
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

/// A depth's one level, read or copied as `kind`.
mrhiAccess depthOf(mrhiResourceId of, mrhiAccessKind kind) noexcept {
    return {.resource = of,
            .kind = kind,
            .range = {.baseMip = 0, .mipCount = 1, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly}};
}

/// A picture's first levels, as `kind`.
mrhiAccess lightOf(mrhiResourceId of, mrhiAccessKind kind, std::uint32_t levels = 1) noexcept {
    return {.resource = of,
            .kind = kind,
            .range = {.baseMip = 0, .mipCount = levels, .baseLayer = 0, .layerCount = 1, .aspect = {}}};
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
        target(def.colorTargets[1], sampledBent_, bent_, {.red = 0, .green = 0, .blue = 0, .alpha = 1});
        def.colorTargetCount = 2;
    }
    def.depthTarget = depthTarget();
    if (timer_ != nullptr) {
        timer_->time(def, depthNamed_);
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &prepass_); kAdded != mrhi_success) {
        return failed("the depth pass could not be added", kAdded);
    }
    if (samples_ == 1) {
        return {};
    }
    // The multisampled depth's first sample, into the one-sample depth the
    // screen-space effects and the post chain read.
    const mrhiAccess kSamples = depthOf(sampledDepth_, mrhi_accessSampled);
    mrhiPassDef resolveDef = mrhiDefaultPassDef();
    resolveDef.accesses = &kSamples;
    resolveDef.accessCount = 1;
    resolveDef.depthTarget = depthTarget();
    resolveDef.depthTarget.resource = solidDepth();
    resolveDef.depthTarget.depthLoad = mrhi_loadDiscard;
    if (const mrhiResult kAdded = mrhiAddPass(native_, &resolveDef, &resolve_); kAdded != mrhi_success) {
        return failed("the depth's resolve could not be added", kAdded);
    }
    return {};
}

result::Status ModelPasses::addWaterPrepass(const std::vector<mrhiAccess>& reads) {
    if (!seeing_.waters) {
        return {};
    }
    const std::array<mrhiAccess, 2> kCopied = {depthOf(solidDepth_, mrhi_accessCopySource),
                                               depthOf(depth_, mrhi_accessCopyDestination)};
    mrhiPassDef copy = mrhiDefaultPassDef();
    copy.accesses = kCopied.data();
    copy.accessCount = static_cast<std::uint32_t>(kCopied.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &copy, &depthCopying_); kAdded != mrhi_success) {
        return failed("the copy of the opaque models' depth could not be added", kAdded);
    }
    // One sample a pixel in every frame, as all that reads it takes: a
    // multisampled frame's samples get theirs as it is lit.
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    for (const mrhiResourceId kInto : {surfaces_, bent_}) {
        if (kInto.index1 != 0) {
            target(def.colorTargets[def.colorTargetCount], {}, kInto, {});
            def.colorTargets[def.colorTargetCount++].load = mrhi_loadKeep;
        }
    }
    def.depthTarget = depthTarget();
    def.depthTarget.resource = depth_;
    def.depthTarget.depthLoad = mrhi_loadKeep;
    if (timer_ != nullptr) {
        timer_->time(def, "water depth");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &waterPrepass_); kAdded != mrhi_success) {
        return failed("the water's depth pass could not be added", kAdded);
    }
    return {};
}

result::Status ModelPasses::addPanePrepass(const std::vector<mrhiAccess>& reads) {
    if (!seeing_.parted) {
        return {};
    }
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    def.depthTarget = depthTarget();
    def.depthTarget.resource = panes_;
    if (timer_ != nullptr) {
        timer_->time(def, "pane depth");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &panePrepass_); kAdded != mrhi_success) {
        return failed("the panes' depth pass could not be added", kAdded);
    }
    return {};
}

result::Status ModelPasses::addBehindCopy(mrhiPassId& pass) {
    const std::array<mrhiAccess, 2> kCopied = {lightOf(scene_, mrhi_accessCopySource),
                                               lightOf(behind_, mrhi_accessCopyDestination)};
    mrhiPassDef copy = mrhiDefaultPassDef();
    copy.accesses = kCopied.data();
    copy.accessCount = static_cast<std::uint32_t>(kCopied.size());
    if (const mrhiResult kAdded = mrhiAddPass(native_, &copy, &pass); kAdded != mrhi_success) {
        return failed("the copy of the light behind a model could not be added", kAdded);
    }
    return {};
}

result::Status ModelPasses::addLitPass(const std::vector<mrhiAccess>& reads, bool open) {
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    target(def.colorTargets[0], sampledScene_, scene_, {.red = 0, .green = 0, .blue = 0, .alpha = open ? 0.0F : 1.0F});
    target(def.colorTargets[1], sampledMotion_, motion_, {.red = 0, .green = 0, .blue = 0, .alpha = 0});
    def.colorTargetCount = 2;
    def.depthTarget = depthTarget();
    def.depthTarget.depthLoad = mrhi_loadKeep;
    def.depthTarget.readOnly = true;
    const bool kSplit = seeing_.transmits || seeing_.waters || seeing_.parted;
    // Where one sees through a model: the opaque models and the sky, kept,
    // and resolved where multisampled; their light copied; then the
    // models over it, reading the copy.
    for (mrhiColorTarget& kept : std::span{def.colorTargets, kSplit ? def.colorTargetCount : 0}) {
        kept.store = mrhi_storeKeep;
    }
    if (timer_ != nullptr) {
        timer_->time(def, litNamed_);
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &def, &lit_); kAdded != mrhi_success) {
        return failed("the models' pass could not be added", kAdded);
    }
    mrhiPassDef over = def;
    for (mrhiColorTarget& loaded : std::span{over.colorTargets, over.colorTargetCount}) {
        loaded.load = mrhi_loadKeep;
    }
    over.depthTarget.resource = samples_ > 1 ? sampledDepth_ : depth_;
    if (seeing_.waters) {
        RAWFRAME_TRY(addBehindCopy(belowCopying_));
        std::vector<mrhiAccess> below = reads;
        below.push_back(lightOf(behind_, mrhi_accessSampled));
        below.push_back(depthOf(solidDepth_, mrhi_accessSampled));
        mrhiPassDef water = over;
        water.accesses = below.data();
        water.accessCount = static_cast<std::uint32_t>(below.size());
        water.depthTarget.readOnly = false;
        if (timer_ != nullptr) {
            timer_->time(water, "water");
        }
        if (const mrhiResult kAdded = mrhiAddPass(native_, &water, &water_); kAdded != mrhi_success) {
            return failed("the water's pass could not be added", kAdded);
        }
    }
    return kSplit && seeing_.translucent && !seeing_.parted ? addGlass(reads) : result::Status{};
}

result::Status ModelPasses::addPartedGlass(const std::vector<mrhiAccess>& reads) {
    return seeing_.parted ? addGlass(reads) : result::Status{};
}

result::Status ModelPasses::addGlass(const std::vector<mrhiAccess>& reads) {
    std::vector<mrhiAccess> glassReads = reads;
    halving_.clear();
    if (seeing_.transmits) {
        RAWFRAME_TRY(addBehindCopy(copying_));
        // Each level after the first halved from the one before.
        for (std::uint32_t level = 1; level < behindLevels_; ++level) {
            mrhiAccess read = lightOf(behind_, mrhi_accessSampled);
            read.range.baseMip = level - 1;
            mrhiPassDef halved = mrhiDefaultPassDef();
            halved.colorTargets[0].resource = behind_;
            halved.colorTargets[0].mip = level;
            halved.colorTargets[0].load = mrhi_loadDiscard;
            halved.colorTargets[0].store = mrhi_storeKeep;
            halved.colorTargetCount = 1;
            halved.accesses = &read;
            halved.accessCount = 1;
            if (const mrhiResult kAdded = mrhiAddPass(native_, &halved, &halving_.emplace_back());
                kAdded != mrhi_success) {
                return failed("the levels of the light behind a model could not be added", kAdded);
            }
        }
        glassReads.push_back(lightOf(behind_, mrhi_accessSampled, behindLevels_));
    }
    mrhiPassDef glass = mrhiDefaultPassDef();
    target(glass.colorTargets[0], sampledScene_, scene_, {});
    target(glass.colorTargets[1], sampledMotion_, motion_, {});
    glass.colorTargetCount = 2;
    for (mrhiColorTarget& loaded : std::span{glass.colorTargets, glass.colorTargetCount}) {
        loaded.load = mrhi_loadKeep;
        loaded.store = mrhi_storeKeep;
    }
    glass.depthTarget = depthTarget();
    glass.depthTarget.resource = samples_ > 1 ? sampledDepth_ : depth_;
    glass.depthTarget.depthLoad = mrhi_loadKeep;
    glass.depthTarget.readOnly = true;
    glass.accesses = glassReads.data();
    glass.accessCount = static_cast<std::uint32_t>(glassReads.size());
    if (timer_ != nullptr) {
        timer_->time(glass, "glass");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &glass, &glass_); kAdded != mrhi_success) {
        return failed("the translucent models' pass could not be added", kAdded);
    }
    return {};
}

void ModelPasses::countPrograms(const Placed& placed,
                                const Pipelines& pipelines,
                                bool decaled,
                                bool shadowed,
                                RendererStatistics& statistics) const {
    const bool kMany = samples_ > 1;
    for (const auto& [kKind, kRuns] : {std::pair{Kind::Whole, &placed.runs},
                                       std::pair{Kind::Cut, &placed.maskedRuns},
                                       std::pair{Kind::Water, &placed.waterRuns},
                                       std::pair{Kind::Glass, &placed.translucentRuns}}) {
        const Passes kPasses = passesOf(kKind, surfaced_, bends_);
        for (const Run& kRun : *kRuns) {
            if (kRun.program == nullptr) {
                continue;
            }
            // The depth alone and the whole casters run the material's code only
            // where it moves its vertices.
            const bool kMoves = kRun.program->moves;
            const bool kBefore = kPasses.before.has_value() && (*kPasses.before != Shade::Depth || kMoves);
            const bool kCast = shadowed && (castOf(kKind) != Shade::Casting || kMoves);
            const bool kOwn =
                pipelines.programPipeline(kRun.program, kPasses.lit, kRun.side, decaled, kMany) != nullptr &&
                (!kBefore ||
                 pipelines.programPipeline(
                     kRun.program, *kPasses.before, kRun.side, false, kMany && kKind != Kind::Water) != nullptr) &&
                (!kCast || pipelines.programPipeline(kRun.program, castOf(kKind), kRun.side, false, false) != nullptr);
            (kOwn ? statistics.programModelsDrawn : statistics.programModelsWaiting) += kRun.count;
        }
    }
}

void ModelPasses::settleSides(Placed& placed, const Pipelines& pipelines, bool decaled) const {
    const bool kMany = samples_ > 1;
    const auto kMade = [&pipelines](const Run& run, Side side, Shade shade, bool under, bool sampled) {
        return (run.program != nullptr &&
                pipelines.programPipeline(run.program, shade, side, under, sampled) != nullptr) ||
               pipelines.sidedPipeline(shade, side, under, sampled) != nullptr;
    };
    for (const auto& [kKind, kRuns] : {std::pair{Kind::Whole, &placed.runs},
                                       std::pair{Kind::Cut, &placed.maskedRuns},
                                       std::pair{Kind::Water, &placed.waterRuns},
                                       std::pair{Kind::Glass, &placed.translucentRuns}}) {
        const Passes kPasses = passesOf(kKind, surfaced_, bends_);
        for (Run& run : *kRuns) {
            if (run.side == Side::Front) {
                continue;
            }
            // Both sides show a mirrored model right too, though they cost more.
            Side settled = Side::Front;
            for (const Side kSide : {Side::Both, run.side}) {
                if (kMade(run, kSide, kPasses.lit, decaled, kMany) &&
                    (!kPasses.before.has_value() ||
                     kMade(run, kSide, *kPasses.before, false, kMany && kKind != Kind::Water))) {
                    settled = kSide;
                }
            }
            run.side = settled;
        }
    }
}

result::Status ModelPasses::drawRuns(const Drawing& with,
                                     std::span<mrhiBinding> table,
                                     mrhiPassId pass,
                                     const Asked& single,
                                     const Asked& many,
                                     const Runs& runs,
                                     Shaded shaded) {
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
    BoundMesh boundMesh;
    // The table set again where a run samples another texture than the one
    // before, white for none and for one not held this frame, or
    // where another pipeline is set.
    std::optional<render_scene::SceneTextures> bound;
    for (const Run& run : runs) {
        const bool kMany = samples_ > 1 && !shaded.single;
        const Asked* const kOwn =
            run.program != nullptr
                ? with.pipelines->programPipeline(run.program, shaded.shade, run.side, shaded.decaled, kMany)
                : nullptr;
        const Asked* const kDrawing =
            kOwn != nullptr ? kOwn : with.pipelines->sidedPipeline(shaded.shade, run.side, shaded.decaled, kMany);
        const mrhiGraphicsPipelineId wanted = kDrawing != nullptr ? kDrawing->pipeline : kEngine;
        if (wanted.index1 != set.index1 || wanted.generation != set.generation) {
            if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(native_, pass, wanted);
                kOutcome != mrhi_success) {
                return failed("a material's program could not be set", kOutcome);
            }
            set = wanted;
            bound.reset();
        }
        // The mesh's color and values, or that it has none.
        if (with.held->bindPaint(*run.mesh, table[kPaintSlot])) {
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
            if (kOwn != nullptr) {
                if (const mrhiResult kOutcome =
                        bindOwnTable(native_, pass, *with.textures, *with.pipelines, *run.program, run.texture);
                    kOutcome != mrhi_success) {
                    return failed("a material's own textures could not be bound", kOutcome);
                }
            }
            bound = run.texture;
        }
        RAWFRAME_TRY(with.held->bindMoving(
            pass, *run.mesh, posedOf(with.skinning, run), posedBeforeOf(with.skinning, run), boundMesh));
        RAWFRAME_TRY(drawRun(native_, pass, run, boundMesh, with.instances, placed));
    }
    return {};
}

result::Status ModelPasses::recordPrepass(const Drawing& with) {
    const Pipelines& pipelines = *with.pipelines;
    const Multisampled& kMany = pipelines.multisampled;
    // The prepass, which the occlusion, the reflections, and the contact
    // shadows come after, reads white for them, and for the sun's map, which may
    // come after it too, the lamps'.
    std::array<mrhiBinding, kTableSlots> table = with.table;
    table[1] = depthAt(1, with.table[6].resource);
    for (const std::uint32_t kSlot : {21U, 22U, 23U, 28U}) {
        table[kSlot] = textureAt(kSlot, resourceOf(with.textures->resource(0)));
    }
    if (const mrhiResult kOutcome = mrhiPass_Begin(native_, prepass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not begin", kOutcome);
    }
    const Shaded kWhole{.shade = *passesOf(Kind::Whole, surfaced_, bends_).before};
    const Shaded kCut{.shade = *passesOf(Kind::Cut, surfaced_, bends_).before};
    // A material's program cuts its masked models and gives its surfaces;
    // the opaque models' depth alone runs its code only where it
    // moves their vertices.
    RAWFRAME_TRY(surfaced_ ? drawRuns(with,
                                      table,
                                      prepass_,
                                      bends_ ? pipelines.bentSurfaces : pipelines.surfaces,
                                      bends_ ? kMany.bentSurfaces : kMany.surfaces,
                                      with.placed->runs,
                                      kWhole)
                           : drawRuns(with, table, prepass_, pipelines.depth, kMany.depth, with.placed->runs, kWhole));
    RAWFRAME_TRY(surfaced_
                     ? drawRuns(with,
                                table,
                                prepass_,
                                bends_ ? pipelines.cutBentSurfaces : pipelines.cutSurfaces,
                                bends_ ? kMany.cutBentSurfaces : kMany.cutSurfaces,
                                with.placed->maskedRuns,
                                kCut)
                     : drawRuns(with, table, prepass_, pipelines.cutout, kMany.cutout, with.placed->maskedRuns, kCut));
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

result::Status ModelPasses::recordWaterPrepass(const Drawing& with) {
    // Nor where nothing reads the depth it leaves, as in a pane's picture of many
    // samples: its passes are not in the frame then.
    bool read = false;
    if (mrhiResult outcome = mrhi_success;
        seeing_.waters && (outcome = mrhiPass_IsKept(native_, waterPrepass_, &read)) != mrhi_success) {
        return failed("the water's depth could not be looked at", outcome);
    }
    if (!read) {
        return {};
    }
    std::array<mrhiBinding, kTableSlots> table = with.table;
    for (const std::uint32_t kSlot : {21U, 22U, 23U, 28U}) {
        table[kSlot] = textureAt(kSlot, resourceOf(with.textures->resource(0)));
    }
    const mrhiTextureCopy kFrom{.resource = solidDepth_, .aspect = mrhi_aspectDepthOnly};
    const mrhiTextureCopy kTo{.resource = depth_, .aspect = mrhi_aspectDepthOnly};
    const mrhiExtent3d kExtent{.width = width_, .height = height_, .depthOrLayers = 1};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, depthCopying_)) != mrhi_success ||
        (outcome = mrhiPass_CopyTexture(native_, depthCopying_, &kFrom, &kTo, &kExtent)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, depthCopying_)) != mrhi_success ||
        (outcome = mrhiPass_Begin(native_, waterPrepass_)) != mrhi_success) {
        return failed("the opaque models' depth could not be copied", outcome);
    }
    const Pipelines& pipelines = *with.pipelines;
    const Asked& kEngine = bends_ ? pipelines.bentSurfaces : surfaced_ ? pipelines.surfaces : pipelines.depth;
    const Shade kShade = *passesOf(Kind::Water, surfaced_, bends_).before;
    RAWFRAME_TRY(drawRuns(
        with, table, waterPrepass_, kEngine, kEngine, with.placed->waterRuns, Shaded{.shade = kShade, .single = true}));
    if (const mrhiResult kOutcome = mrhiPass_End(native_, waterPrepass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not end", kOutcome);
    }
    return {};
}

result::Status ModelPasses::recordBehindCopy(mrhiPassId pass) {
    const mrhiTextureCopy kFrom{.resource = scene_};
    const mrhiTextureCopy kTo{.resource = behind_};
    const mrhiExtent3d kExtent{.width = width_, .height = height_, .depthOrLayers = 1};
    if (mrhiResult outcome = mrhi_success;
        (outcome = mrhiPass_Begin(native_, pass)) != mrhi_success ||
        (outcome = mrhiPass_CopyTexture(native_, pass, &kFrom, &kTo, &kExtent)) != mrhi_success ||
        (outcome = mrhiPass_End(native_, pass)) != mrhi_success) {
        return failed("the light behind a model could not be copied", outcome);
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
    const Shaded kLit{.shade = passesOf(Kind::Whole, surfaced_, bends_).lit, .decaled = decaled};
    const Shaded kMasked{.shade = passesOf(Kind::Cut, surfaced_, bends_).lit, .decaled = decaled};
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
        !sky.empty() && ((outcome = mrhiPass_SetGraphicsPipeline(
                              native_, lit_, (samples_ > 1 ? kMany.sky : pipelines.sky).pipeline)) != mrhi_success ||
                         (outcome = mrhiPass_SetBindings(native_, lit_, 0, sky.data(), sky.size())) != mrhi_success ||
                         (outcome = mrhiPass_Draw(native_, lit_, 3, 1, 0, 0)) != mrhi_success)) {
        return failed("the sky could not be drawn", outcome);
    }
    // Where one sees through a model, it is drawn in a pass of its own over a
    // copy of what came before, which its table's slot 28 reads: those that
    // reach behind them first, by the opaque models' depth in slot 23, then
    // the translucent, over a copy that has them.
    mrhiPassId translucent = lit_;
    const auto kNext = [this, &translucent](mrhiPassId next) -> result::Status {
        if (const mrhiResult kOutcome = mrhiPass_Begin(native_, next); kOutcome != mrhi_success) {
            return failed("a scene pass could not begin", kOutcome);
        }
        translucent = next;
        return {};
    };
    const auto kEnd = [this, &translucent]() -> result::Status {
        if (const mrhiResult kOutcome = mrhiPass_End(native_, translucent); kOutcome != mrhi_success) {
            return failed("a scene pass could not end", kOutcome);
        }
        return {};
    };
    if (seeing_.waters) {
        RAWFRAME_TRY(kEnd());
        RAWFRAME_TRY(recordBehindCopy(belowCopying_));
        RAWFRAME_TRY(kNext(water_));
        std::array<mrhiBinding, kTableSlots> below = table;
        below[23] = depthAt(23, solidDepth_);
        below[28] = textureAt(28, behind_);
        below[28].range.mipCount = 1;
        RAWFRAME_TRY(drawRuns(with,
                              below,
                              water_,
                              decaled ? pipelines.litDecaled : pipelines.lit,
                              decaled ? kMany.litDecaled : kMany.lit,
                              with.placed->waterRuns,
                              Shaded{.shade = passesOf(Kind::Water, surfaced_, bends_).lit, .decaled = decaled}));
        if (!seeing_.translucent) {
            return kEnd();
        }
    }
    if (seeing_.parted) {
        return kEnd();
    }
    if (seeing_.transmits || seeing_.waters) {
        RAWFRAME_TRY(kEnd());
        return recordGlass(with, decaled);
    }
    return drawGlass(with, decaled, translucent);
}

result::Status ModelPasses::recordPanePrepass(const Drawing& with) {
    // Nothing reads it before the particles' pipelines are made.
    bool read = false;
    if (const mrhiResult kOutcome =
            seeing_.parted ? mrhiPass_IsKept(native_, panePrepass_, &read) : mrhiResult{mrhi_success};
        kOutcome != mrhi_success) {
        return failed("whether the panes' depth is read could not be told", kOutcome);
    }
    if (!read) {
        return {};
    }
    if (const mrhiResult kOutcome = mrhiPass_Begin(native_, panePrepass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not begin", kOutcome);
    }
    std::array<mrhiBinding, kTableSlots> table = with.table;
    for (const std::uint32_t kSlot : {21U, 22U, 23U, 28U}) {
        table[kSlot] = textureAt(kSlot, resourceOf(with.textures->resource(0)));
    }
    const Asked& kEngine = with.pipelines->depth;
    RAWFRAME_TRY(drawRuns(with,
                          table,
                          panePrepass_,
                          kEngine,
                          kEngine,
                          with.placed->translucentRuns,
                          Shaded{.shade = Shade::Depth, .single = true}));
    if (const mrhiResult kOutcome = mrhiPass_End(native_, panePrepass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not end", kOutcome);
    }
    return {};
}

result::Status ModelPasses::recordPartedGlass(const Drawing& with, bool decaled) {
    return seeing_.parted ? recordGlass(with, decaled) : result::Status{};
}

result::Status ModelPasses::recordGlass(const Drawing& with, bool decaled) {
    const Pipelines& pipelines = *with.pipelines;
    if (seeing_.transmits) {
        RAWFRAME_TRY(recordBehindCopy(copying_));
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
    }
    if (const mrhiResult kOutcome = mrhiPass_Begin(native_, glass_); kOutcome != mrhi_success) {
        return failed("a scene pass could not begin", kOutcome);
    }
    return drawGlass(with, decaled, glass_);
}

result::Status ModelPasses::drawGlass(const Drawing& with, bool decaled, mrhiPassId pass) {
    const Pipelines& pipelines = *with.pipelines;
    const Multisampled& kMany = pipelines.multisampled;
    const Shaded kGlass{.shade = passesOf(Kind::Glass, surfaced_, bends_).lit, .decaled = decaled};
    std::array<mrhiBinding, kTableSlots> table = with.table;
    if (seeing_.transmits) {
        table[28] = textureAt(28, behind_);
        table[28].range.mipCount = behindLevels_;
    }
    if (with.pane.index1 != 0) {
        table[22] = textureAt(22, with.pane);
    }
    RAWFRAME_TRY(
        decaled
            ? drawRuns(
                  with, table, pass, pipelines.glassDecaled, kMany.glassDecaled, with.placed->translucentRuns, kGlass)
            : drawRuns(with, table, pass, pipelines.glass, kMany.glass, with.placed->translucentRuns, kGlass));
    if (const mrhiResult kOutcome = mrhiPass_End(native_, pass); kOutcome != mrhi_success) {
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

mrhiResourceId ModelPasses::solidDepth() const noexcept {
    return seeing_.waters ? solidDepth_ : depth_;
}

mrhiResourceId ModelPasses::panes() const noexcept {
    return panes_;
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
