#include "runs.h"

#include "tables.h"

#include <algorithm>
#include <maul-rhi/encoder.h>
#include <span>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

/// The draws' placements, and their runs; `solidCasters`' by mesh and
/// program alone, but where the program moves their vertices.
void append(std::span<const render_scene::SceneDraw> draws,
            const std::map<std::uint64_t, const HeldMesh*>& usable,
            std::span<const render_scene::SceneTextures> materialTextures,
            std::span<const std::shared_ptr<const material::ProgramMaterial>> materialPrograms,
            Placed& placed,
            Runs& runs,
            std::uint32_t& count,
            bool counted,
            std::uint64_t& modelsLeftOut,
            bool solidCasters = false) {
    const render_scene::SceneTextures kNone;
    for (const render_scene::SceneDraw& draw : draws) {
        const auto kMesh = usable.find(draw.mesh);
        if (kMesh == usable.end()) {
            modelsLeftOut += counted ? 1 : 0;
            continue;
        }
        // The model's rows, then the normals' columns, then the color.
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 4; ++column) {
                placed.instances.push_back(draw.model[(column * 4) + row]);
            }
        }
        for (std::size_t column = 0; column < 3; ++column) {
            for (std::size_t row = 0; row < 3; ++row) {
                placed.instances.push_back(draw.normal[(column * 4) + row]);
            }
        }
        placed.instances.insert(placed.instances.end(), draw.color.begin(), draw.color.end());
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 4; ++column) {
                placed.instances.push_back(draw.previous[(column * 4) + row]);
            }
        }
        placed.instances.push_back(static_cast<float>(draw.material));
        const material::ProgramMaterial* kProgram =
            draw.material < materialPrograms.size() ? materialPrograms[draw.material].get() : nullptr;
        // A solid caster's textures matter only where its material moves
        // its vertices by them.
        const bool kRead = !solidCasters || (kProgram != nullptr && kProgram->moves);
        const render_scene::SceneTextures& kTexture =
            kRead && draw.material < materialTextures.size() ? materialTextures[draw.material] : kNone;
        const auto kIndices = static_cast<std::uint32_t>(kMesh->second->source->indices.size());
        const std::uint32_t kCount = draw.indexCount != 0 ? draw.indexCount : kIndices - draw.firstIndex;
        if (runs.empty() || runs.back().mesh != kMesh->second || runs.back().firstIndex != draw.firstIndex ||
            runs.back().indexCount != kCount || runs.back().texture != kTexture || runs.back().program != kProgram ||
            runs.back().palette != draw.palette || runs.back().joints != draw.joints ||
            runs.back().previousPalette != draw.previousPalette) {
            runs.push_back({.mesh = kMesh->second,
                            .firstIndex = draw.firstIndex,
                            .indexCount = kCount,
                            .first = count,
                            .count = 0,
                            .texture = kTexture,
                            .program = kProgram,
                            .palette = draw.palette,
                            .joints = draw.joints,
                            .previousPalette = draw.previousPalette});
        }
        ++runs.back().count;
        ++count;
    }
}

} // namespace

result::Status
drawRun(mrhiDevice* native, mrhiPassId pass, const Run& run, mrhiResourceId shared, std::optional<BufferFrom>& placed) {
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
                : mrhiPass_DrawIndexed(native, pass, run.indexCount, run.count, run.firstIndex, 0, run.first);
        kOutcome != mrhi_success) {
        return failed("a model could not be drawn", kOutcome);
    }
    return {};
}

Placed placeDraws(const render_scene::SceneFrame& scene,
                  const std::map<std::uint64_t, const HeldMesh*>& usable,
                  std::uint64_t& modelsLeftOut) {
    Placed placed;
    std::uint32_t count = 0;
    const std::span<const render_scene::SceneDraw> kDraws = scene.draws;
    const std::size_t kOpaque = kDraws.size() - std::min(scene.translucent, kDraws.size());
    // The opaque, then the masked: a material with a cutoff, and,
    // among casters, one that blends, which casts as much shadow as it
    // covers.
    const auto kSplit = [&scene](std::span<const render_scene::SceneDraw> draws) {
        std::pair<std::vector<render_scene::SceneDraw>, std::vector<render_scene::SceneDraw>> split;
        for (const render_scene::SceneDraw& draw : draws) {
            const render_scene::MaterialBlob* kBlob =
                draw.material < scene.materials.size() ? &scene.materials[draw.material] : nullptr;
            const bool kMasked =
                kBlob != nullptr && ((*kBlob)[14] > 0 || (static_cast<std::uint32_t>((*kBlob)[render_scene::kFlagsAt]) &
                                                          render_scene::kBlendsFlag) != 0);
            (kMasked ? split.second : split.first).push_back(draw);
        }
        return split;
    };
    const auto [kSolid, kMasked] = kSplit(kDraws.first(kOpaque));
    append(kSolid, usable, scene.textures, scene.programs, placed, placed.runs, count, true, modelsLeftOut);
    append(kMasked, usable, scene.textures, scene.programs, placed, placed.maskedRuns, count, true, modelsLeftOut);
    append(kDraws.subspan(kOpaque),
           usable,
           scene.textures,
           scene.programs,
           placed,
           placed.translucentRuns,
           count,
           true,
           modelsLeftOut);
    const std::span<const render_scene::SceneDraw> kSunCasters = scene.shadows.casters;
    for (std::size_t at = 0; at < scene.shadows.count && at < placed.cascadeRuns.size(); ++at) {
        const render_scene::ShadowCascade& kCascade = scene.shadows.cascades[at];
        const auto [kCastSolid, kCastMasked] = kSplit(kSunCasters.subspan(kCascade.firstCaster, kCascade.casterCount));
        append(kCastSolid,
               usable,
               scene.textures,
               scene.programs,
               placed,
               placed.cascadeRuns[at].solid,
               count,
               false,
               modelsLeftOut,
               true);
        append(kCastMasked,
               usable,
               scene.textures,
               scene.programs,
               placed,
               placed.cascadeRuns[at].masked,
               count,
               false,
               modelsLeftOut);
    }
    const std::span<const render_scene::SceneDraw> kCasters = scene.lightShadows.casters;
    for (const render_scene::ShadowSlot& slot : scene.lightShadows.slots) {
        const auto [kCastSolid, kCastMasked] = kSplit(kCasters.subspan(slot.firstCaster, slot.casterCount));
        Casters& casters = placed.slotRuns.emplace_back();
        append(kCastSolid,
               usable,
               scene.textures,
               scene.programs,
               placed,
               casters.solid,
               count,
               false,
               modelsLeftOut,
               true);
        append(
            kCastMasked, usable, scene.textures, scene.programs, placed, casters.masked, count, false, modelsLeftOut);
    }
    return placed;
}

} // namespace rawframe::render_scene_gpu
