#include "casting.h"

#include "tables.h"

#include <algorithm>
#include <array>
#include <maul-rhi/encoder.h>
#include <optional>

namespace rawframe::render_scene_gpu {

result::Status cast(const Casting& with, mrhiPassId pass, std::span<const Square> squares, mrhiResourceId kept) {
    mrhiDevice* native = with.native;
    const Pipelines& pipelines = *with.pipelines;
    if (const mrhiResult kOutcome = mrhiPass_Begin(native, pass); kOutcome != mrhi_success) {
        return failed("a shadow pass could not begin", kOutcome);
    }
    std::optional<BufferFrom> placed;
    BoundMesh boundMesh;
    const auto kDraw = [&with, &placed, &boundMesh, native, pass](const Run& run) -> result::Status {
        RAWFRAME_TRY(with.held->bind(pass, *run.mesh, posedOf(with.skinning, run), boundMesh));
        return drawRun(native, pass, run, boundMesh, with.instances, placed);
    };
    for (const Square& kSquare : squares) {
        if (kSquare.casters->empty() && kSquare.under == Square::Under::Map) {
            continue;
        }
        // The cascade's square, then the material's bindings, as the
        // material module puts them.
        const mrhiResourceId kWhite = resourceOf(with.textures->resource(0));
        std::array<mrhiBinding, 11> binding = {bufferAt(0, kSquare.view, sizeof(CasterBlock)),
                                               bufferAt(9, with.materials, with.materialsBytes),
                                               textureAt(10, kWhite),
                                               samplerAt(11, pipelines.materialSamplers[0]),
                                               textureAt(12, kWhite),
                                               samplerAt(13, pipelines.materialSamplers[0]),
                                               textureAt(14, kWhite),
                                               samplerAt(15, pipelines.materialSamplers[0]),
                                               textureAt(16, kWhite),
                                               samplerAt(17, pipelines.materialSamplers[0]),
                                               bufferAt(kPaintSlot, {}, 0)};
        mrhiBinding& paint = binding.back();
        if (const mrhiResult kOutcome = mrhiPass_SetViewport(native, pass, &kSquare.viewport);
            kOutcome != mrhi_success) {
            return failed("a shadow square could not be set up", kOutcome);
        }
        if (kSquare.under != Square::Under::Map) {
            const bool kRestored = kSquare.under == Square::Under::Kept;
            const mrhiBinding kFrom = depthAt(0, kept);
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetGraphicsPipeline(
                     native, pass, kRestored ? pipelines.keptRestore.pipeline : pipelines.keptEmpty.pipeline)) !=
                    mrhi_success ||
                (outcome = mrhiPass_SetBindings(native, pass, 0, &kFrom, 1)) != mrhi_success ||
                (outcome = mrhiPass_Draw(native, pass, 3, 1, 0, 0)) != mrhi_success) {
                return failed("a kept shadow square could not be begun", outcome);
            }
        }
        if (!kSquare.casters->solid.empty()) {
            mrhiGraphicsPipelineId set = pipelines.casting.pipeline;
            with.held->bindPaint(*kSquare.casters->solid.front().mesh, paint);
            if (mrhiResult outcome = mrhi_success;
                (outcome = mrhiPass_SetGraphicsPipeline(native, pass, set)) != mrhi_success ||
                (outcome = mrhiPass_SetBindings(native, pass, 0, binding.data(), binding.size())) != mrhi_success) {
                return failed("the casters could not be set up", outcome);
            }
            // A caster whose material moves its vertices is moved by its
            // program, once its pipeline is made: the scene's table
            // stays, since only the material's own holds what a vertex
            // reads.
            const render_scene::SceneTextures* bound = nullptr;
            for (const Run& run : kSquare.casters->solid) {
                mrhiGraphicsPipelineId wanted = pipelines.casting.pipeline;
                if (const Asked* kOwn =
                        run.program != nullptr
                            ? pipelines.programPipeline(run.program, Shade::Casting, run.side, false, false)
                            : nullptr;
                    kOwn != nullptr) {
                    wanted = kOwn->pipeline;
                }
                // The engine's own reads no color of a solid caster.
                const bool kOwned = wanted.index1 != pipelines.casting.pipeline.index1 ||
                                    wanted.generation != pipelines.casting.pipeline.generation;
                const bool kPainted = kOwned && with.held->bindPaint(*run.mesh, paint);
                if (kPainted || wanted.index1 != set.index1 || wanted.generation != set.generation) {
                    if (mrhiResult outcome = mrhi_success;
                        (outcome = mrhiPass_SetGraphicsPipeline(native, pass, wanted)) != mrhi_success ||
                        (outcome = mrhiPass_SetBindings(native, pass, 0, binding.data(), binding.size())) !=
                            mrhi_success) {
                        return failed("a material's program could not be set", outcome);
                    }
                    set = wanted;
                    bound = nullptr;
                }
                if (kOwned && (bound == nullptr || *bound != run.texture)) {
                    if (const mrhiResult kOutcome =
                            bindOwnTable(native, pass, *with.textures, pipelines, *run.program, run.texture);
                        kOutcome != mrhi_success) {
                        return failed("a material's own textures could not be bound", kOutcome);
                    }
                    bound = &run.texture;
                }
                RAWFRAME_TRY(kDraw(run));
            }
        }
        if (kSquare.casters->masked.empty()) {
            continue;
        }
        mrhiGraphicsPipelineId set = pipelines.cutCasting.pipeline;
        if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(native, pass, set); kOutcome != mrhi_success) {
            return failed("the masked casters could not be set up", kOutcome);
        }
        // A caster whose material has its own program is cut by it, once
        // its pipeline is made; the table set again after a switch.
        std::optional<render_scene::SceneTextures> bound;
        for (const Run& run : kSquare.casters->masked) {
            mrhiGraphicsPipelineId wanted = pipelines.cutCasting.pipeline;
            if (const Asked* kOwn = run.program != nullptr ? pipelines.programPipeline(
                                                                 run.program, Shade::CutCasting, run.side, false, false)
                                                           : nullptr;
                kOwn != nullptr) {
                wanted = kOwn->pipeline;
            }
            if (wanted.index1 != set.index1 || wanted.generation != set.generation) {
                if (const mrhiResult kOutcome = mrhiPass_SetGraphicsPipeline(native, pass, wanted);
                    kOutcome != mrhi_success) {
                    return failed("a material's program could not be set", kOutcome);
                }
                set = wanted;
                bound.reset();
            }
            if (with.held->bindPaint(*run.mesh, paint)) {
                bound.reset();
            }
            if (bound != run.texture) {
                bindTexture(*with.textures, pipelines, binding[2], binding[3], run.texture.base);
                bindTexture(*with.textures, pipelines, binding[4], binding[5], run.texture.packed);
                bindTexture(*with.textures, pipelines, binding[6], binding[7], run.texture.emission);
                bindTexture(*with.textures, pipelines, binding[8], binding[9], run.texture.normal);
                if (const mrhiResult kOutcome = mrhiPass_SetBindings(native, pass, 0, binding.data(), binding.size());
                    kOutcome != mrhi_success) {
                    return failed("a masked caster's texture could not be bound", kOutcome);
                }
                if (wanted.index1 != pipelines.cutCasting.pipeline.index1 ||
                    wanted.generation != pipelines.cutCasting.pipeline.generation) {
                    if (const mrhiResult kOutcome =
                            bindOwnTable(native, pass, *with.textures, pipelines, *run.program, run.texture);
                        kOutcome != mrhi_success) {
                        return failed("a material's own textures could not be bound", kOutcome);
                    }
                }
                bound = run.texture;
            }
            RAWFRAME_TRY(kDraw(run));
        }
    }
    if (const mrhiResult kOutcome = mrhiPass_End(native, pass); kOutcome != mrhi_success) {
        return failed("a shadow pass could not end", kOutcome);
    }
    return {};
}

namespace {

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

mrhiAccess depthOf(mrhiResourceId resource) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = mrhi_accessSampled,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = mrhi_aspectDepthOnly}};
}

} // namespace

ShadowPasses::ShadowPasses(mrhiDevice* native, bool lights) noexcept : native_(native), lights_(lights), kept_(native) {
}

void ShadowPasses::plan(const render_scene::SceneFrame& frame,
                        const std::map<std::uint64_t, const HeldMesh*>& usable,
                        std::span<const std::uint64_t> looks,
                        bool keeps) {
    keeps_ = keeps && !frame.lightShadows.slots.empty();
    if (keeps_) {
        kept_.plan(frame.lightShadows, usable, looks);
    } else {
        kept_.drop();
    }
}

std::span<const std::uint8_t> ShadowPasses::anew() const noexcept {
    return kept_.anew();
}

void ShadowPasses::ended(bool submitted) noexcept {
    kept_.ended(submitted);
}

result::Status
ShadowPasses::declare(const render_scene::SceneFrame& frame, const FrameBlock& block, std::vector<mrhiAccess>& writes) {
    // The shadow map: the cascades' squares two by two, or a texel
    // nothing reads the depth of when there are none.
    cascadeCount_ = frame.shadows.count;
    side_ = cascadeCount_ > 0 ? frame.shadows.side : 1;
    for (std::size_t at = 0; at < cascadeBlocks_.size(); ++at) {
        cascadeBlocks_.at(at) = CasterBlock{.viewProjection = block.cascades.at(at),
                                            .eye = block.eye,
                                            .time = block.time,
                                            .wind = block.wind,
                                            .drift = {block.drift[0], block.drift[1], block.occlusion[2], 0},
                                            .view = block.view,
                                            .clip = block.unjittered};
    }
    mrhiTextureDef sunDef = mrhiDefaultTextureDef();
    sunDef.format = kShadowFormat;
    sunDef.width = cascadeCount_ > 0 ? 2 * side_ : 1;
    sunDef.height = sunDef.width;
    if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &sunDef, &sunMap_); kDeclared != mrhi_success) {
        return failed("the shadow map could not be declared", kDeclared);
    }
    for (std::size_t at = 0; at < cascadeCount_; ++at) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = sizeof(CasterBlock);
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, &cascades_[at]); kOutcome != mrhi_success) {
            return failed("a cascade's view could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(cascades_[at], mrhi_accessCopyDestination));
    }
    if (!lights_) {
        return {};
    }
    // The punctual lights' atlas: their squares, or a texel nothing reads
    // the depth of when there are none; each square's view.
    const render_scene::SceneLightShadows& kLightShadows = frame.lightShadows;
    slots_ = slotsOf(frame);
    slotBlocks_.clear();
    slotViews_.clear();
    slotViewports_.clear();
    drawsStill_ = keeps_ && kept_.anyAnew();
    drawsShown_ = !keeps_ || kept_.anyBegun();
    if (keeps_) {
        RAWFRAME_TRY(kept_.declare(kLightShadows.side));
        lightMap_ = kept_.shown();
    } else {
        mrhiTextureDef atlasDef = mrhiDefaultTextureDef();
        atlasDef.format = kShadowFormat;
        atlasDef.width = std::max<std::uint32_t>(kLightShadows.side, 1);
        atlasDef.height = atlasDef.width;
        if (const mrhiResult kDeclared = mrhiDeclareTexture(native_, &atlasDef, &lightMap_);
            kDeclared != mrhi_success) {
            return failed("the lights' shadow atlas could not be declared", kDeclared);
        }
    }
    mrhiBufferDef slotsDef = mrhiDefaultBufferDef();
    slotsDef.size = squareBytes();
    if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &slotsDef, &slotsResource_); kOutcome != mrhi_success) {
        return failed("the lights' shadow squares could not be declared", kOutcome);
    }
    writes.push_back(wholeOf(slotsResource_, mrhi_accessCopyDestination));
    for (const render_scene::ShadowSlot& slot : kLightShadows.slots) {
        mrhiBufferDef def = mrhiDefaultBufferDef();
        def.size = sizeof(CasterBlock);
        if (const mrhiResult kOutcome = mrhiDeclareBuffer(native_, &def, &slotViews_.emplace_back());
            kOutcome != mrhi_success) {
            return failed("a shadow square's view could not be declared", kOutcome);
        }
        writes.push_back(wholeOf(slotViews_.back(), mrhi_accessCopyDestination));
        slotBlocks_.push_back({.viewProjection = slot.viewProjection,
                               .eye = block.eye,
                               .time = block.time,
                               .wind = block.wind,
                               .drift = {block.drift[0], block.drift[1], block.occlusion[2], 0},
                               .view = block.view,
                               .clip = block.unjittered});
        slotViewports_.push_back({.x = static_cast<float>(slot.x),
                                  .y = static_cast<float>(slot.y),
                                  .width = static_cast<float>(slot.side),
                                  .height = static_cast<float>(slot.side),
                                  .minDepth = 0,
                                  .maxDepth = 1});
    }
    return {};
}

namespace {

/// A shadow map drawn anew into `map`.
mrhiPassDef drawnInto(mrhiResourceId map, const std::vector<mrhiAccess>& reads) noexcept {
    mrhiPassDef def = mrhiDefaultPassDef();
    def.accesses = reads.data();
    def.accessCount = static_cast<std::uint32_t>(reads.size());
    def.depthTarget = mrhiDepthTarget{.resource = map,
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
    return def;
}

} // namespace

result::Status ShadowPasses::addSun(const std::vector<mrhiAccess>& reads) {
    std::vector<mrhiAccess> sunReads = reads;
    for (std::size_t at = 0; at < cascadeCount_; ++at) {
        sunReads.push_back(wholeOf(cascades_[at], mrhi_accessUniform));
    }
    mrhiPassDef sunDef = drawnInto(sunMap_, sunReads);
    if (timer_ != nullptr) {
        timer_->time(sunDef, sunName_);
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &sunDef, &sunPass_); kAdded != mrhi_success) {
        return failed("the shadow pass could not be added", kAdded);
    }
    return {};
}

result::Status ShadowPasses::addLate(const std::vector<mrhiAccess>& reads, std::vector<mrhiAccess>& after) {
    if (!late_) {
        return {};
    }
    after.push_back(depthOf(sunMap_));
    return addSun(reads);
}

result::Status ShadowPasses::addPasses(const std::vector<mrhiAccess>& reads, bool late) {
    late_ = late;
    if (!late_) {
        RAWFRAME_TRY(addSun(reads));
    }
    if (!lights_) {
        return {};
    }
    std::vector<mrhiAccess> slotReads = reads;
    for (const mrhiResourceId kView : slotViews_) {
        slotReads.push_back(wholeOf(kView, mrhi_accessUniform));
    }
    mrhiPassDef lightDef = drawnInto(lightMap_, slotReads);
    // What is kept is drawn over; nothing is there before the first frame.
    lightDef.depthTarget.depthLoad = keeps_ && !kept_.empty() ? mrhi_loadKeep : mrhi_loadClear;
    if (drawsStill_) {
        // One emptied reads none, but a draw has its whole table bound.
        std::vector<mrhiAccess> stillReads = slotReads;
        stillReads.push_back(depthOf(kept_.shown()));
        mrhiPassDef stillDef = lightDef;
        stillDef.accesses = stillReads.data();
        stillDef.accessCount = static_cast<std::uint32_t>(stillReads.size());
        stillDef.depthTarget.resource = kept_.still();
        if (timer_ != nullptr) {
            timer_->time(stillDef, "light shadows kept");
        }
        if (const mrhiResult kAdded = mrhiAddPass(native_, &stillDef, &stillPass_); kAdded != mrhi_success) {
            return failed("the lights' kept shadow pass could not be added", kAdded);
        }
    }
    if (!drawsShown_) {
        return {};
    }
    if (keeps_) {
        slotReads.push_back(depthOf(kept_.still()));
        lightDef.accesses = slotReads.data();
        lightDef.accessCount = static_cast<std::uint32_t>(slotReads.size());
    }
    if (timer_ != nullptr) {
        timer_->time(lightDef, "light shadows");
    }
    if (const mrhiResult kAdded = mrhiAddPass(native_, &lightDef, &lightPass_); kAdded != mrhi_success) {
        return failed("the lights' shadow pass could not be added", kAdded);
    }
    return {};
}

result::Status ShadowPasses::write(mrhiPassId upload) {
    for (std::size_t at = 0; at < cascadeCount_; ++at) {
        if (const mrhiResult kOutcome =
                mrhiPass_WriteBuffer(native_, upload, cascades_[at], 0, &cascadeBlocks_[at], sizeof(CasterBlock));
            kOutcome != mrhi_success) {
            return failed("a cascade's view could not be written", kOutcome);
        }
    }
    if (!lights_) {
        return {};
    }
    if (const mrhiResult kOutcome =
            mrhiPass_WriteBuffer(native_, upload, slotsResource_, 0, slots_.data(), squareBytes());
        kOutcome != mrhi_success) {
        return failed("the lights' shadow squares could not be written", kOutcome);
    }
    for (std::size_t at = 0; at < slotViews_.size(); ++at) {
        if (const mrhiResult kOutcome =
                mrhiPass_WriteBuffer(native_, upload, slotViews_[at], 0, &slotBlocks_[at], sizeof(CasterBlock));
            kOutcome != mrhi_success) {
            return failed("a shadow square's view could not be written", kOutcome);
        }
    }
    return {};
}

result::Status ShadowPasses::recordSun(const Casting& with, const Placed& placed) {
    // Each cascade its square of the map, two by two.
    std::vector<Square> squares;
    const auto kSide = static_cast<float>(side_);
    for (std::size_t at = 0; at < cascadeCount_; ++at) {
        squares.push_back({.view = cascades_[at],
                           .viewport = {.x = static_cast<float>(at % 2) * kSide,
                                        .y = static_cast<float>(at / 2) * kSide,
                                        .width = kSide,
                                        .height = kSide,
                                        .minDepth = 0,
                                        .maxDepth = 1},
                           .casters = &placed.cascadeRuns[at]});
    }
    return cast(with, sunPass_, squares);
}

result::Status ShadowPasses::recordLate(const Casting& with, const Placed& placed) {
    return late_ ? recordSun(with, placed) : result::Status{};
}

result::Status ShadowPasses::record(const Casting& with, const Placed& placed) {
    if (!late_) {
        RAWFRAME_TRY(recordSun(with, placed));
    }
    if (!lights_) {
        return {};
    }
    std::vector<Square> squares;
    if (drawsStill_) {
        for (std::size_t at = 0; at < slotViews_.size(); ++at) {
            if (kept_.anew()[at] != 0) {
                squares.push_back({.view = slotViews_[at],
                                   .viewport = slotViewports_[at],
                                   .casters = &placed.stillRuns[at],
                                   .under = Square::Under::Nothing});
            }
        }
        RAWFRAME_TRY(cast(with, stillPass_, squares, kept_.shown()));
    }
    if (!drawsShown_) {
        return {};
    }
    squares.clear();
    for (std::size_t at = 0; at < slotViews_.size(); ++at) {
        if (!keeps_ || kept_.begun()[at] != 0) {
            squares.push_back({.view = slotViews_[at],
                               .viewport = slotViewports_[at],
                               .casters = &placed.slotRuns[at],
                               .under = keeps_ ? Square::Under::Kept : Square::Under::Map});
        }
    }
    return cast(with, lightPass_, squares, keeps_ ? kept_.still() : mrhiResourceId{});
}

void ShadowPasses::readBy(std::vector<mrhiAccess>& reads) const {
    if (lights_) {
        reads.push_back(wholeOf(slotsResource_, mrhi_accessStorageRead));
        reads.push_back(depthOf(lightMap_));
    }
    if (!late_) {
        reads.push_back(depthOf(sunMap_));
    }
}

mrhiResourceId ShadowPasses::sunMap() const noexcept {
    return sunMap_;
}

mrhiResourceId ShadowPasses::lightMap() const noexcept {
    return lightMap_;
}

mrhiResourceId ShadowPasses::squares() const noexcept {
    return slotsResource_;
}

std::uint64_t ShadowPasses::squareBytes() const noexcept {
    return slots_.size() * sizeof(SlotBlock);
}

} // namespace rawframe::render_scene_gpu
