#include "sampled.h"

#include <algorithm>
#include <ranges>

namespace rawframe::render_scene_gpu {

std::vector<std::uint64_t> sampledTexturesOf(const render_scene::SceneFrame& scene) {
    std::vector<std::uint64_t> ids;
    // Each emitter's and ribbon's material's textures but the packed one.
    std::vector<std::uint32_t> shown;
    for (const rawframe::particles::EmitterDraw& kEmitter : scene.particles.emitters) {
        shown.push_back(kEmitter.material);
    }
    for (const rawframe::particles::Ribbon& kRibbon : scene.particles.ribbons) {
        shown.push_back(kRibbon.material);
    }
    for (const std::uint32_t kMaterial : shown) {
        if (kMaterial >= scene.textures.size()) {
            continue;
        }
        const render_scene::SceneTextures& kTextures = scene.textures[kMaterial];
        for (const std::uint64_t kId : {kTextures.base.id, kTextures.emission.id, kTextures.normal.id}) {
            if (kId != 0) {
                ids.push_back(kId);
            }
        }
    }
    // Each post process's texture.
    for (const render_scene::ScenePostProcess& kProcess : scene.postProcesses) {
        if (kProcess.texture.id != 0) {
            ids.push_back(kProcess.texture.id);
        }
    }
    // Each decal's texture, and its normals'.
    for (const render_scene::SceneDecal& kDecal : scene.decals) {
        ids.push_back(kDecal.texture);
        if (kDecal.normal != 0) {
            ids.push_back(kDecal.normal);
        }
    }
    // Every map of each material something is drawn with, or shades with, once
    // however much is: a wood's hundreds of casters have one between them.
    std::vector<bool> listed(scene.textures.size(), false);
    const auto kMaps = [&](std::uint32_t material) {
        if (material >= listed.size() || listed[material]) {
            return;
        }
        listed[material] = true;
        scene.textures[material].forEach([&ids](const render_scene::SceneTexture& texture) {
            ids.push_back(texture.id);
        });
    };
    for (const std::vector<render_scene::SceneDraw>* kList :
         {&scene.draws, &scene.shadows.casters, &scene.lightShadows.casters}) {
        for (const render_scene::SceneDraw& draw : *kList) {
            kMaps(draw.material);
        }
    }
    for (const render_scene::SceneCover& kCover : scene.covers) {
        std::ranges::for_each(kCover.materials | std::views::values, kMaps);
    }
    for (const render_scene::SceneStand& kStand : scene.stands) {
        std::ranges::for_each(kStand.materials | std::views::values, kMaps);
    }
    return ids;
}

} // namespace rawframe::render_scene_gpu
