#include "runs.h"

#include "rawframe/base/laps.h"
#include "tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <maul-rhi/encoder.h>
#include <span>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// The numbers of an instance: the rows of its model, its color, the rows of
/// its model the frame before, and its material's place.
constexpr std::size_t kMaterialAt = 12 + 4 + 12;
constexpr std::size_t kInstance = kMaterialAt + 1 + 4;
/// In place of the wind at a model's origin: its vertices work it out
/// (wind.slang's `kNoWind`).
constexpr float kNoWind = 1e30F;

/// Whether a model placed by `model` is mirrored, its faces winding the other
/// way.
bool turned(const std::array<float, 16>& model) noexcept {
    return (model[0] * ((model[5] * model[10]) - (model[6] * model[9]))) -
               (model[4] * ((model[1] * model[10]) - (model[2] * model[9]))) +
               (model[8] * ((model[1] * model[6]) - (model[2] * model[5]))) <
           0;
}

/// What the draws of a frame are placed from and into.
struct Placing {
    const render_scene::SceneFrame& scene;
    const std::map<std::uint64_t, const HeldMesh*>& usable;
    /// Each material's.
    std::vector<Look> looks;
    Placed& placed;
    std::uint32_t count = 0;
    /// Whether the draws are a shadow's casters.
    bool casting = false;
    /// Of each of the frame's draws, whether it is a pane over the smoke, and
    /// whether those are placed now or the others.
    std::span<const std::uint8_t> overSmoke = {};
    bool over = false;

    [[nodiscard]] Side side(const render_scene::SceneDraw& draw) const noexcept {
        if (casting) {
            return Side::Both;
        }
        const Side kSide = look(draw.material).side;
        return kSide == Side::Front && turned(draw.model) ? Side::Turned : kSide;
    }

    [[nodiscard]] Look look(std::uint32_t material) const {
        return material < looks.size() ? looks[material] : Look{};
    }
};

/// Which of the draws are placed: those of the kinds it has a bit for. Of the
/// casters all but the whole are cut, one that blends too, which casts as much
/// shadow as it covers.
using Kinds = std::uint32_t;
constexpr Kinds bitOf(Kind kind) noexcept {
    return 1U << static_cast<std::uint32_t>(kind);
}
constexpr Kinds kNotWhole = bitOf(Kind::Cut) | bitOf(Kind::Water) | bitOf(Kind::Glass);

/// The placements of `kinds` of `draws`, and their runs, `solidCasters`' by
/// mesh and program alone, but where the program moves their vertices; how
/// many were left out for their mesh.
std::uint64_t append(Placing& placing,
                     std::span<const render_scene::SceneDraw> draws,
                     Kinds kinds,
                     Runs& runs,
                     bool solidCasters = false) {
    const render_scene::SceneTextures kNone;
    std::uint64_t leftOut = 0;
    // The mesh looked for last, mostly the next one's too, and the material of
    // the last run, whose textures and program need no second look.
    auto lastMesh = placing.usable.end();
    std::uint32_t lastMaterial = 0;
    for (std::size_t at = 0; at < draws.size(); ++at) {
        const render_scene::SceneDraw& draw = draws[at];
        if ((kinds & bitOf(placing.look(draw.material).kind)) == 0 ||
            (!placing.casting && (at < placing.overSmoke.size() && placing.overSmoke[at] != 0) != placing.over)) {
            continue;
        }
        if (lastMesh == placing.usable.end() || lastMesh->first != draw.mesh) {
            lastMesh = placing.usable.find(draw.mesh);
        }
        if (lastMesh == placing.usable.end()) {
            ++leftOut;
            continue;
        }
        const HeldMesh* const kMesh = lastMesh->second;
        std::array<float, kInstance> instance{};
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 4; ++column) {
                instance[(row * 4) + column] = draw.model[(column * 4) + row];
                instance[16 + (row * 4) + column] = draw.previous[(column * 4) + row];
            }
        }
        std::ranges::copy(draw.color, instance.begin() + 12);
        // Its sign says that it casts nothing, nought's own too (scene.slang).
        instance[kMaterialAt] = std::copysign(static_cast<float>(draw.material), draw.castsNothing ? -1.0F : 1.0F);
        std::fill(instance.begin() + kMaterialAt + 1, instance.end(), kNoWind);
        placing.placed.instances.insert(placing.placed.instances.end(), instance.begin(), instance.end());
        const auto kIndices = kMesh->indexCount;
        const std::uint32_t kCount = draw.indexCount != 0 ? draw.indexCount : kIndices - draw.firstIndex;
        const Side kSide = placing.side(draw);
        const bool kLike = !runs.empty() && runs.back().mesh == kMesh && runs.back().side == kSide &&
                           runs.back().firstIndex == draw.firstIndex && runs.back().indexCount == kCount &&
                           runs.back().palette == draw.palette && runs.back().joints == draw.joints &&
                           runs.back().previousPalette == draw.previousPalette;
        if (!kLike || draw.material != lastMaterial) {
            const material::ProgramMaterial* kProgram =
                draw.material < placing.scene.programs.size() ? placing.scene.programs[draw.material].get() : nullptr;
            // A solid caster's textures matter only where its material moves
            // its vertices by them.
            const bool kRead = !solidCasters || (kProgram != nullptr && kProgram->moves);
            const render_scene::SceneTextures& kTexture =
                kRead && draw.material < placing.scene.textures.size() ? placing.scene.textures[draw.material] : kNone;
            if (!kLike || runs.back().program != kProgram || runs.back().texture != kTexture) {
                runs.push_back({.mesh = kMesh,
                                .firstIndex = draw.firstIndex,
                                .indexCount = kCount,
                                .first = placing.count,
                                .count = 0,
                                .texture = kTexture,
                                .program = kProgram,
                                .side = kSide,
                                .palette = draw.palette,
                                .joints = draw.joints,
                                .previousPalette = draw.previousPalette});
            }
            lastMaterial = draw.material;
        }
        ++runs.back().count;
        ++placing.count;
    }
    return leftOut;
}

/// The placements of a shadow's casters, and their runs.
void appendCasters(Placing& placing, std::span<const render_scene::SceneDraw> draws, Casters& casters) {
    placing.casting = true;
    static_cast<void>(append(placing, draws, bitOf(Kind::Whole), casters.solid, true));
    static_cast<void>(append(placing, draws, kNotWhole, casters.masked));
    placing.casting = false;
}

} // namespace

result::Status drawRun(mrhiDevice* native,
                       mrhiPassId pass,
                       const Run& run,
                       const BoundMesh& bound,
                       mrhiResourceId shared,
                       std::optional<BufferFrom>& placed) {
    const BufferFrom kFrom = run.instances.value_or(BufferFrom{.buffer = shared});
    if (!placed.has_value() || placed->offset != kFrom.offset || placed->buffer.index1 != kFrom.buffer.index1 ||
        placed->buffer.generation != kFrom.buffer.generation) {
        if (const mrhiResult kOutcome =
                mrhiPass_SetVertexBuffer(native, pass, 1, kFrom.buffer, kFrom.offset, MRHI_WHOLE_SIZE);
            kOutcome != mrhi_success) {
            return failed("a model's placements could not be bound", kOutcome);
        }
        placed = kFrom;
    }
    if (const mrhiResult kOutcome =
            run.arguments.has_value()
                ? mrhiPass_DrawIndexedIndirect(native, pass, run.arguments->buffer, run.arguments->offset)
                : mrhiPass_DrawIndexed(native,
                                       pass,
                                       run.indexCount,
                                       run.count,
                                       run.mesh->firstIndex() + run.firstIndex,
                                       static_cast<std::int32_t>(bound.firstVertex),
                                       run.first);
        kOutcome != mrhi_success) {
        return failed("a model could not be drawn", kOutcome);
    }
    return {};
}

Look plantLookOf(const render_scene::SceneFrame& scene, std::uint32_t material, bool shared) noexcept {
    if (shared) {
        return {.kind = Kind::Cut, .side = Side::Both};
    }
    if (material >= scene.materials.size()) {
        return {};
    }
    const render_scene::MaterialBlob& kBlob = scene.materials[material];
    const auto kFlags = static_cast<std::uint32_t>(kBlob[render_scene::kFlagsAt]);
    return {.kind = kBlob[render_scene::kCutoffAt] > 0 ? Kind::Cut : Kind::Whole,
            .side = (kFlags & render_scene::kDoubleSidedFlag) != 0 ? Side::Both : Side::Front};
}

Look lookOf(const render_scene::SceneFrame& scene, std::uint32_t material) noexcept {
    Look look = plantLookOf(scene, material);
    if (material < scene.materials.size() && render_scene::blends(scene.materials[material])) {
        const material::ProgramMaterial* const kProgram =
            material < scene.programs.size() ? scene.programs[material].get() : nullptr;
        look.kind = kProgram != nullptr && kProgram->reachesBehind ? Kind::Water : Kind::Glass;
    }
    return look;
}

Placed placeDraws(const render_scene::SceneFrame& scene,
                  const std::map<std::uint64_t, const HeldMesh*>& usable,
                  std::uint64_t& modelsLeftOut,
                  std::span<const std::uint8_t> anew,
                  std::span<const std::uint8_t> overSmoke) {
    base::Lap lap;
    Placed placed;
    std::vector<Look> looks;
    looks.reserve(scene.materials.size());
    for (std::uint32_t material = 0; material < scene.materials.size(); ++material) {
        looks.push_back(lookOf(scene, material));
    }
    Placing placing{
        .scene = scene, .usable = usable, .looks = std::move(looks), .placed = placed, .overSmoke = overSmoke};
    const std::span<const render_scene::SceneDraw> kDraws = scene.draws;
    const std::span<const render_scene::SceneDraw> kSunCasters = scene.shadows.casters;
    const std::span<const render_scene::SceneDraw> kCasters = scene.lightShadows.casters;
    placed.instances.reserve((kDraws.size() + kSunCasters.size() + kCasters.size()) * kInstance);
    lap.to(" placed: looks", static_cast<double>(scene.materials.size()));
    for (const auto& [kKind, kRuns] : {std::pair{Kind::Whole, &placed.runs},
                                       std::pair{Kind::Cut, &placed.maskedRuns},
                                       std::pair{Kind::Water, &placed.waterRuns},
                                       std::pair{Kind::Glass, &placed.translucentRuns}}) {
        modelsLeftOut += append(placing, kDraws, bitOf(kKind), *kRuns);
    }
    if (!overSmoke.empty()) {
        placing.over = true;
        modelsLeftOut += append(placing, kDraws, bitOf(Kind::Glass), placed.overSmokeRuns);
        placing.over = false;
    }
    lap.to(" placed: draws", static_cast<double>(kDraws.size()));
    for (std::size_t at = 0; at < scene.shadows.count && at < placed.cascadeRuns.size(); ++at) {
        const render_scene::ShadowCascade& kCascade = scene.shadows.cascades[at];
        appendCasters(placing, kSunCasters.subspan(kCascade.firstCaster, kCascade.casterCount), placed.cascadeRuns[at]);
    }
    lap.to(" placed: sun's casters", static_cast<double>(kSunCasters.size()));
    for (std::size_t at = 0; at < scene.lightShadows.slots.size(); ++at) {
        const render_scene::ShadowSlot& kSlot = scene.lightShadows.slots[at];
        const auto kAll = kCasters.subspan(kSlot.firstCaster, kSlot.casterCount);
        appendCasters(placing, anew.empty() ? kAll : kAll.subspan(kSlot.stillCount), placed.slotRuns.emplace_back());
        Casters& still = placed.stillRuns.emplace_back();
        if (at < anew.size() && anew[at] != 0) {
            appendCasters(placing, kAll.first(kSlot.stillCount), still);
        }
    }
    lap.to(" placed: lamps' casters", static_cast<double>(kCasters.size()));
    return placed;
}

} // namespace rawframe::render_scene_gpu
