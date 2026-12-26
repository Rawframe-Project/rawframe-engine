#include "stands.h"

#include "clumps.h"
#include "environment.h"
#include "tables.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// What is seen `forward` through `block`, `width` by `height`, as it asks the
/// maps of `shadows`.
cover_gpu::AskingView askingOf(const render_scene::SceneShadows& shadows,
                               const std::array<float, 3>& forward,
                               const FrameBlock& block,
                               std::uint32_t width,
                               std::uint32_t height) {
    return {.toPoint = inverseOf(block.viewProjection),
            .maps = block.cascades,
            .count = static_cast<std::uint32_t>(shadows.count),
            .forward = forward,
            .ends = block.cascadeFar,
            .distance = shadows.distance,
            .width = width,
            .height = height};
}

} // namespace

result::Result<Stood> Stood::create(render::Device& device) {
    Stood made;
    RAWFRAME_TRY_ASSIGN(made.stands_, cover_gpu::Stands::create(device));
    RAWFRAME_TRY_ASSIGN(made.asked_, cover_gpu::Asked::create(device));
    return made;
}

void Stood::plan(const render_scene::SceneFrame& frame, std::uint32_t mostPlants) {
    plan_ = {};
    mirrored_ = {};
    drawn_ = 0;
    waits_ = false;
    std::vector<cover_gpu::StandAt> stands;
    // The materials' places, the stands' together: an identity has one.
    std::map<std::uint64_t, std::uint32_t> places;
    for (const render_scene::SceneStand& kStand : frame.stands) {
        const bool kWhole = stands_->whole(*kStand.stand);
        waits_ = waits_ || (!kWhole && !kStand.stand->plants.empty());
        stands.push_back({.position = kStand.position, .stand = kWhole ? kStand.stand.get() : &nothing_});
        places.insert(kStand.materials.begin(), kStand.materials.end());
    }
    // The camera first: what a full frame leaves out is a shadow's.
    // A view in parallel shows nothing larger for being nearer.
    const auto kLarger = [](const render_scene::SceneFrame& shown) {
        constexpr float kHalfOfSixty = 0.57735F;
        return shown.projection[15] == 0 ? std::abs(shown.projection[5]) * kHalfOfSixty : 1;
    };
    std::vector<cover_gpu::StandView> views = {{.view = coverViewOf(frame), .larger = kLarger(frame)}};
    const auto kCast = [&views](const render_scene::SceneFrame& shown) {
        for (std::size_t at = 0; at < std::min(shown.shadows.count, shown.shadows.cascades.size()); ++at) {
            // Behind the sun's square nothing it holds is shaded; before it,
            // toward the sun, all of it may be.
            views.push_back({.view = viewThrough(shown.shadows.cascades[at].viewProjection, shown.eye, 2),
                             .shadow = true,
                             .falls = shown.shadows.cascades[at].far,
                             .toLight = shown.lights.toSun});
        }
    };
    kCast(frame);
    // The mirror and its own shadows last, each plant as detailed as it is large in its picture.
    mirror_ = static_cast<std::uint32_t>(views.size());
    if (frame.mirror.has_value()) {
        const render_scene::SceneFrame& kShown = *frame.mirror->frame;
        views.push_back({.view = coverViewOf(kShown), .larger = kLarger(kShown) * frame.mirror->resolution});
        kCast(kShown);
    }
    plan_ = cover_gpu::standsPlanned(
        stands,
        views,
        [&places](std::uint64_t material) {
            const auto kPlace = places.find(material);
            return kPlace == places.end() ? 0U : kPlace->second;
        },
        mostPlants);
    // A headset's eyes share their cascades; the depth of several samples has one of
    // them alone.
    lent_ = frame.mirror.has_value() && frame.mirror->frame->shadows.count == 0;
    askable_ = !frame.headset && frame.samples == 1 &&
               std::ranges::any_of(plan_.batches, [this](const cover_gpu::StandBatch& batch) {
                   return batch.view > 0 && batch.view < mirror_;
               });
}

std::uint64_t Stood::askedBytes() const noexcept {
    return askable_ ? cover_gpu::Asked::uploads(lent_ ? 2 : 1) : 0;
}

result::Status Stood::hold(const render_scene::SceneFrame& frame, render::UploadShare& share) {
    std::vector<std::shared_ptr<const stand::Packed>> shown;
    for (const render_scene::SceneStand& kStand : frame.stands) {
        shown.push_back(kStand.stand);
    }
    return stands_->hold(shown, share);
}

std::vector<std::uint64_t> Stood::meshes() const {
    std::vector<std::uint64_t> made;
    for (const cover_gpu::StandRange& kRange : plan_.ranges) {
        if (kRange.room > 0 && !std::ranges::contains(made, kRange.mesh)) {
            made.push_back(kRange.mesh);
        }
    }
    return made;
}

result::Status Stood::declare(const render_scene::SceneFrame& frame,
                              const std::map<std::uint64_t, const HeldMesh*>& usable,
                              const FrameBlock& block,
                              std::uint32_t width,
                              std::uint32_t height,
                              Placed& placed) {
    std::vector<cover_gpu::Indices> indices;
    for (const cover_gpu::StandRange& kRange : plan_.ranges) {
        const auto kMesh = usable.find(kRange.mesh);
        indices.push_back(kMesh == usable.end() ? cover_gpu::Indices{}
                                                : cover_gpu::Indices{.count = static_cast<std::uint32_t>(
                                                                         kMesh->second->source->indices.size()),
                                                                     .first = kMesh->second->firstIndex(),
                                                                     .vertex = kMesh->second->firstVertex()});
    }
    const render_scene::SceneShadows& kShadows = frame.shadows;
    cover_gpu::AskingView view;
    std::vector<cover_gpu::AskingBox> boxes;
    mirrorAsks_ = false;
    if (askable_) {
        view = askingOf(kShadows, frame.forward, block, width, height);
        for (const render_scene::ShadowAsking& kBox : kShadows.beside) {
            boxes.push_back({.map = kBox.cascade, .least = kBox.least, .most = kBox.most});
        }
    }
    RAWFRAME_TRY(asked_->declare(view, boxes));
    std::vector<cover_gpu::AskedMap> maps;
    for (std::uint32_t at = 0; asked_->enabled() && at < kShadows.count; ++at) {
        maps.push_back({.view = at + 1,
                        .map = at,
                        .beside = kShadows.cascades.at(at).texel * render_scene::kTexelsAskedBeside,
                        .toMap = block.cascades.at(at)});
    }
    RAWFRAME_TRY(stands_->declare(plan_, indices, maps));
    if (!stands_->enabled()) {
        return {};
    }
    const mrhiResourceId kInstances = resourceOf(stands_->instances());
    const mrhiResourceId kArguments = resourceOf(stands_->arguments());
    for (std::size_t at = 0; at < plan_.ranges.size(); ++at) {
        const cover_gpu::StandRange& kRange = plan_.ranges[at];
        if (kRange.room == 0 || indices[at].count == 0) {
            continue;
        }
        const auto kPlace = std::ranges::find_if(frame.stands, [&kRange](const render_scene::SceneStand& stand) {
            return stand.materials.contains(kRange.material);
        });
        const std::uint32_t kMaterial = kPlace == frame.stands.end() ? 0 : kPlace->materials.at(kRange.material);
        const Look kLook = plantLookOf(frame, kMaterial, kRange.shared);
        const bool kMasked = kLook.kind == Kind::Cut;
        const material::ProgramMaterial* kProgram =
            kMaterial < frame.programs.size() ? frame.programs[kMaterial].get() : nullptr;
        // A solid caster's textures matter only where its material moves
        // its vertices by them.
        const bool kLit = kRange.view == 0 || kRange.view == mirror_;
        const bool kRead = kLit || kMasked || (kProgram != nullptr && kProgram->moves);
        Casters* casters = nullptr;
        if (kRange.view >= mirror_) {
            casters = kRange.view == mirror_ ? &mirrored_.seen : &mirrored_.cascades.at(kRange.view - mirror_ - 1);
        } else if (kRange.view > 0) {
            casters = &placed.cascadeRuns.at(kRange.view - 1);
        }
        Runs& into = casters != nullptr ? (kMasked ? casters->masked : casters->solid)
                                        : (kMasked ? placed.maskedRuns : placed.runs);
        into.push_back(
            {.mesh = usable.at(kRange.mesh),
             .firstIndex = indices[at].first,
             .indexCount = indices[at].count,
             .texture =
                 kRead && kMaterial < frame.textures.size() ? frame.textures[kMaterial] : render_scene::SceneTextures{},
             .program = kProgram,
             .side = kLit ? kLook.side : Side::Both,
             .instances =
                 BufferFrom{.buffer = kInstances, .offset = std::uint64_t{kRange.first} * cover_gpu::kInstanceBytes},
             .arguments = BufferFrom{.buffer = kArguments, .offset = std::uint64_t{at} * cover_gpu::kArgumentBytes}});
        ++drawn_;
    }
    return {};
}

result::Status Stood::addPasses(render::Frame& open, const cover_gpu::Air& air, std::vector<mrhiAccess>& reads) {
    RAWFRAME_TRY(stands_->addPasses(open, air));
    if (!stands_->enabled()) {
        return {};
    }
    for (const auto& [kKey, kKind] :
         {std::pair{stands_->instances(), mrhi_accessVertex}, std::pair{stands_->arguments(), mrhi_accessIndirect}}) {
        reads.push_back(mrhiAccess{
            .resource = resourceOf(kKey),
            .kind = kKind,
            .range = {.baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = 1, .aspect = {}}});
    }
    return {};
}

result::Status Stood::declareMirror(const render_scene::SceneFrame& frame,
                                    const FrameBlock& block,
                                    std::uint32_t width,
                                    std::uint32_t height) {
    mirrorAsks_ = asks() && lent_;
    return mirrorAsks_
               ? asked_->declareBeside(askingOf(frame.shadows, frame.mirror->frame->forward, block, width, height))
               : result::Status{};
}

result::Status Stood::addAsked(render::Frame& open, mrhiResourceId depth, mrhiResourceId mirror) {
    if (!asks()) {
        return {};
    }
    const std::array<std::uint64_t, 2> kDepths = {render::requestKey(depth.index1, depth.generation),
                                                  render::requestKey(mirror.index1, mirror.generation)};
    RAWFRAME_TRY(asked_->addPasses(open, std::span{kDepths}.first(mirrorAsks_ ? 2 : 1)));
    return stands_->addAsked(open, asked_->grids());
}

result::Status Stood::recordAsked() {
    if (!asks()) {
        return {};
    }
    RAWFRAME_TRY(asked_->record());
    return stands_->recordAsked();
}

result::Status Stood::record() {
    return stands_->record();
}

void Stood::ended(bool submitted) noexcept {
    stands_->ended(submitted);
}

} // namespace rawframe::render_scene_gpu
