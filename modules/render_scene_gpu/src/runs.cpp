#include "runs.h"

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
constexpr std::size_t kInstance = 12 + 4 + 12 + 1;

/// What the draws of a frame are placed from and into.
struct Placing {
    const render_scene::SceneFrame& scene;
    const std::map<std::uint64_t, const HeldMesh*>& usable;
    /// Of each material, whether what is drawn with it is cut: one with a
    /// cutoff, and, among casters, one that blends, which casts as much shadow
    /// as it covers.
    std::vector<bool> masked;
    Placed& placed;
    std::uint32_t count = 0;

    [[nodiscard]] bool cut(std::uint32_t material) const {
        return material < masked.size() && masked[material];
    }
};

/// Which of the draws are placed.
enum class Part : std::uint8_t {
    All,
    Solid,
    Masked
};

/// The placements of `part` of `draws`, and their runs, `solidCasters`' by
/// mesh and program alone, but where the program moves their vertices; how
/// many were left out for their mesh.
std::uint64_t append(Placing& placing,
                     std::span<const render_scene::SceneDraw> draws,
                     Part part,
                     Runs& runs,
                     bool solidCasters = false) {
    const render_scene::SceneTextures kNone;
    std::uint64_t leftOut = 0;
    // The mesh looked for last, mostly the next one's too, and the material of
    // the last run, whose textures and program need no second look.
    auto lastMesh = placing.usable.end();
    std::uint32_t lastMaterial = 0;
    for (const render_scene::SceneDraw& draw : draws) {
        if (part != Part::All && placing.cut(draw.material) != (part == Part::Masked)) {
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
        instance.back() = std::copysign(static_cast<float>(draw.material), draw.castsNothing ? -1.0F : 1.0F);
        placing.placed.instances.insert(placing.placed.instances.end(), instance.begin(), instance.end());
        const auto kIndices = static_cast<std::uint32_t>(kMesh->source->indices.size());
        const std::uint32_t kCount = draw.indexCount != 0 ? draw.indexCount : kIndices - draw.firstIndex;
        const bool kLike = !runs.empty() && runs.back().mesh == kMesh && runs.back().firstIndex == draw.firstIndex &&
                           runs.back().indexCount == kCount && runs.back().palette == draw.palette &&
                           runs.back().joints == draw.joints && runs.back().previousPalette == draw.previousPalette;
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

/// Notes the arguments of every run's draw, in the order they are drawn.
void argue(Placed& placed) {
    const auto kNote = [&placed](Runs& runs) {
        for (Run& run : runs) {
            run.record = static_cast<std::uint32_t>(placed.arguments.size() / kArgumentWords);
            placed.arguments.insert(placed.arguments.end(),
                                    {run.indexCount,
                                     run.count,
                                     run.mesh->firstIndex() + run.firstIndex,
                                     run.mesh->firstVertex(),
                                     run.first});
        }
    };
    for (Runs* runs : {&placed.runs, &placed.maskedRuns, &placed.translucentRuns, &placed.waterRuns}) {
        kNote(*runs);
    }
    for (Casters& casters : placed.cascadeRuns) {
        kNote(casters.solid);
        kNote(casters.masked);
    }
    for (Casters& casters : placed.slotRuns) {
        kNote(casters.solid);
        kNote(casters.masked);
    }
}

/// The placements of a shadow's casters, and their runs.
void appendCasters(Placing& placing, std::span<const render_scene::SceneDraw> draws, Casters& casters) {
    static_cast<void>(append(placing, draws, Part::Solid, casters.solid, true));
    static_cast<void>(append(placing, draws, Part::Masked, casters.masked));
}

} // namespace

std::size_t togetherIn(std::span<const Run> runs, const Shared& shared, bool textured) noexcept {
    const Run& kFirst = runs.front();
    if (shared.arguments.index1 == 0 || kFirst.arguments.has_value() || kFirst.joints != 0) {
        return 1;
    }
    const auto kPlace = [](const Run& run, Kept kept) {
        return run.mesh->places[static_cast<std::size_t>(kept)].block;
    };
    std::size_t together = 1;
    for (; together < runs.size() && together < MRHI_MAX_INDIRECT_DRAWS; ++together) {
        const Run& kNext = runs[together];
        // One with color or values is bound where it lies.
        const bool kBoundAlike =
            kNext.mesh == kFirst.mesh || (!kFirst.mesh->has(Stream::Paint) && !kNext.mesh->has(Stream::Paint) &&
                                          kPlace(kNext, Kept::Vertices) == kPlace(kFirst, Kept::Vertices) &&
                                          kPlace(kNext, Kept::Indices) == kPlace(kFirst, Kept::Indices));
        if (!kBoundAlike || kNext.record != kFirst.record + together || kNext.arguments.has_value() ||
            kNext.joints != 0 || kNext.program != kFirst.program || (textured && kNext.texture != kFirst.texture)) {
            break;
        }
    }
    return together;
}

result::Status drawRuns(mrhiDevice* native,
                        mrhiPassId pass,
                        std::span<const Run> runs,
                        std::size_t together,
                        const BoundMesh& bound,
                        const Shared& shared,
                        std::optional<BufferFrom>& placed) {
    const Run& run = runs.front();
    const BufferFrom kFrom = run.instances.value_or(BufferFrom{.buffer = shared.instances});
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
            : together > 1 ? mrhiPass_DrawIndexedIndirectCount(native,
                                                               pass,
                                                               shared.arguments,
                                                               std::uint64_t{run.record} * kArgumentWords * 4,
                                                               {},
                                                               0,
                                                               static_cast<std::uint32_t>(together))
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

Placed placeDraws(const render_scene::SceneFrame& scene,
                  const std::map<std::uint64_t, const HeldMesh*>& usable,
                  std::uint64_t& modelsLeftOut) {
    Placed placed;
    std::vector<bool> masked;
    masked.reserve(scene.materials.size());
    for (const render_scene::MaterialBlob& kBlob : scene.materials) {
        masked.push_back(kBlob[14] > 0 ||
                         (static_cast<std::uint32_t>(kBlob[render_scene::kFlagsAt]) & render_scene::kBlendsFlag) != 0);
    }
    Placing placing{.scene = scene, .usable = usable, .masked = std::move(masked), .placed = placed};
    const std::span<const render_scene::SceneDraw> kDraws = scene.draws;
    const std::span<const render_scene::SceneDraw> kSunCasters = scene.shadows.casters;
    const std::span<const render_scene::SceneDraw> kCasters = scene.lightShadows.casters;
    placed.instances.reserve((kDraws.size() + kSunCasters.size() + kCasters.size()) * kInstance);
    const std::size_t kOpaque = kDraws.size() - std::min(scene.translucent, kDraws.size());
    modelsLeftOut += append(placing, kDraws.first(kOpaque), Part::Solid, placed.runs);
    modelsLeftOut += append(placing, kDraws.first(kOpaque), Part::Masked, placed.maskedRuns);
    modelsLeftOut += append(placing, kDraws.subspan(kOpaque), Part::All, placed.translucentRuns);
    const auto kWaters = std::ranges::stable_partition(placed.translucentRuns, [](const Run& run) {
        return run.program == nullptr || !run.program->reachesBehind;
    });
    placed.waterRuns.assign(kWaters.begin(), kWaters.end());
    placed.translucentRuns.erase(kWaters.begin(), kWaters.end());
    for (std::size_t at = 0; at < scene.shadows.count && at < placed.cascadeRuns.size(); ++at) {
        const render_scene::ShadowCascade& kCascade = scene.shadows.cascades[at];
        appendCasters(placing, kSunCasters.subspan(kCascade.firstCaster, kCascade.casterCount), placed.cascadeRuns[at]);
    }
    for (const render_scene::ShadowSlot& slot : scene.lightShadows.slots) {
        appendCasters(placing, kCasters.subspan(slot.firstCaster, slot.casterCount), placed.slotRuns.emplace_back());
    }
    argue(placed);
    return placed;
}

} // namespace rawframe::render_scene_gpu
