#include "supply.h"

#include "picture.h"
#include "rawframe/texture/environment.h"
#include "sampled.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace rawframe::render_scene_gpu {

std::shared_ptr<const texture::Texture> Supply::textureGiven(std::uint64_t id) {
    std::shared_ptr<const texture::Texture> made = sampled ? sampled(id) : nullptr;
    givenTextures.push_back({.id = id, .what = made, .none = made == nullptr});
    return made;
}

std::uint32_t Supply::missing() const {
    const auto kOpen = [this](const Given& each) {
        return each.none && !std::ranges::contains(views, each.id, &TextureView::id);
    };
    return static_cast<std::uint32_t>(std::ranges::count_if(givenMeshes, kOpen) +
                                      std::ranges::count_if(givenTextures, kOpen));
}

bool Supply::settled() const {
    const auto kSame = [](const Given& each, const std::shared_ptr<const void>& now) {
        return each.none == (now == nullptr) && !each.what.owner_before(now) && !now.owner_before(each.what);
    };
    return !unfinished && !skyWaits && std::ranges::all_of(givenMeshes, [&](const Given& each) {
        return kSame(each, meshes ? meshes(each.id) : nullptr);
    }) && std::ranges::all_of(givenTextures, [&](const Given& each) {
        return kSame(each, sampled ? sampled(each.id) : nullptr);
    });
}

void Supply::plan(const render_scene::SceneFrame* frame, std::uint32_t height) {
    if (frame == nullptr) {
        held->rest();
        textures->rest();
        return;
    }
    wantMeshes(*frame);
    wantTextures(*frame);
    std::map<std::uint64_t, float> sizes;
    std::map<std::uint64_t, float> textureSizes;
    for (const render_scene::SceneNamed& kNamed : frame->named) {
        if (kNamed.why != render_scene::NamedFor::View) {
            continue;
        }
        float& size = sizes[kNamed.mesh];
        size = std::max(size, kNamed.size);
        if (kNamed.material < frame->textures.size()) {
            frame->textures[kNamed.material].forEach([&](const render_scene::SceneTexture& texture) {
                float& its = textureSizes[texture.id];
                its = std::max(its, kNamed.size);
            });
        }
    }
    // A radius over its distance, in pixels: a small screen's camera may
    // stand close to what it shows.
    const float kPixels = std::abs(frame->projection[5]) * static_cast<float>(height) / 2;
    const auto kSized = [kPixels](const std::vector<std::uint64_t>& ids, const std::map<std::uint64_t, float>& of) {
        std::vector<render::Wanted> wanted;
        wanted.reserve(ids.size());
        for (const std::uint64_t kId : ids) {
            const auto kFound = of.find(kId);
            wanted.push_back({.id = kId, .size = kFound == of.end() ? 0 : kFound->second * kPixels});
        }
        return wanted;
    };
    held->plan(kSized(wantedMeshes, sizes), meshes);
    // The sky and the grading table color the whole picture.
    std::vector<render::Wanted> sampledAll = kSized(sampledIds, textureSizes);
    for (const std::uint64_t kId : {frame->grading.table,
                                    frame->lights.environment,
                                    frame->lights.nextShare > 0 ? frame->lights.nextEnvironment : 0}) {
        if (kId != 0) {
            sampledAll.push_back({.id = kId, .size = std::numeric_limits<float>::max()});
        }
    }
    textures->plan(std::move(sampledAll), keptTextures, sampled);
}

void Supply::wantMeshes(const render_scene::SceneFrame& scene) {
    wantedMeshes.clear();
    std::vector<const std::vector<render_scene::SceneDraw>*> lists = {
        &scene.draws, &scene.shadows.casters, &scene.lightShadows.casters};
    if (scene.mirror.has_value()) {
        lists.push_back(&scene.mirror->frame->draws);
        lists.push_back(&scene.mirror->frame->shadows.casters);
    }
    for (const std::vector<render_scene::SceneDraw>* kList : lists) {
        // Those of one mesh follow each other.
        for (const render_scene::SceneDraw& kDraw : *kList) {
            if (wantedMeshes.empty() || wantedMeshes.back() != kDraw.mesh) {
                wantedMeshes.push_back(kDraw.mesh);
            }
        }
    }
    for (const std::vector<std::uint64_t>& kIds : {clumps->meshes(), stood->meshes()}) {
        wantedMeshes.insert(wantedMeshes.end(), kIds.begin(), kIds.end());
    }
    std::ranges::sort(wantedMeshes);
    const auto kTwice = std::ranges::unique(wantedMeshes);
    wantedMeshes.erase(kTwice.begin(), kTwice.end());
}

std::map<std::uint64_t, const HeldMesh*> Supply::meshesOf(render::UploadShare& share) {
    together->meshes->settle(share, statistics);
    held->begin();
    const MeshSource kNoted = {[&](std::uint64_t id) {
                                   std::shared_ptr<const mesh::Mesh> made = meshes ? meshes(id) : nullptr;
                                   givenMeshes.push_back({.id = id, .what = made, .none = made == nullptr});
                                   return made;
                               },
                               [&](std::uint64_t id) {
                                   return meshes.extent(id);
                               }};
    const std::uint64_t kDeferred = statistics.uploadsDeferred;
    std::map<std::uint64_t, const HeldMesh*> usable;
    for (const std::uint64_t kId : wantedMeshes) {
        if (const HeldMesh* kMesh = held->choose(kId, kNoted, statistics); kMesh != nullptr) {
            usable.emplace(kId, kMesh);
        }
    }
    unfinished = unfinished || statistics.uploadsDeferred != kDeferred;
    if (!held->past().empty() && !saidPast) {
        saidPast = true;
        past = MeshesPast{.mesh = *held->past().begin(), .count = held->past().size(), .drawn = held->chosen()};
    }
    return usable;
}

void Supply::skyPictureOf(std::uint64_t id, std::uint64_t other) {
    if (id == 0 || !sampled) {
        return;
    }
    const std::shared_ptr<const texture::Texture> kGiven = textureGiven(id);
    if (kGiven == nullptr || !texture::isEnvironment(*kGiven)) {
        return;
    }
    static_cast<void>(textures->choose(id, kGiven));
    // What the device draws it from, which another image may still be on
    // its way to replace: the light goes with the picture seen.
    const std::shared_ptr<const texture::Texture> kPicture = textures->image(id);
    if (kPicture == nullptr || !texture::isEnvironment(*kPicture)) {
        return;
    }
    skies.keep(id, other, kPicture);
}

const SkyPicture* Supply::skyHeld(std::uint64_t id) const {
    const SkyPicture* const kHeld = skies.find(id);
    return kHeld != nullptr && textures->cube(id) && textures->resource(id) != 0 ? kHeld : nullptr;
}

void Supply::wantTextures(const render_scene::SceneFrame& scene) {
    sampledIds = sampledTexturesOf(scene);
    if (scene.mirror.has_value()) {
        const std::vector<std::uint64_t> kMirrored = sampledTexturesOf(*scene.mirror->frame);
        sampledIds.insert(sampledIds.end(), kMirrored.begin(), kMirrored.end());
    }
    const std::vector<std::uint64_t> kGrounds = clumps->textures();
    sampledIds.insert(sampledIds.end(), kGrounds.begin(), kGrounds.end());
    std::ranges::sort(sampledIds);
    const auto kTwice = std::ranges::unique(sampledIds);
    sampledIds.erase(kTwice.begin(), kTwice.end());
    keptTextures = {0, kNoEnvironment, kNoTable};
    for (const render_scene::SceneProbe& kProbe : scene.probes) {
        keptTextures.push_back(kProbe.environment);
    }
}

void Supply::texturesOf(const render_scene::SceneFrame& scene, render::UploadShare& share) {
    const std::uint64_t kDeferred = textures->statistics().uploadsDeferred;
    textures->settle(share);
    textures->begin(share);
    // A few bytes each, which every frame samples.
    static_cast<void>(textures->chooseAlways(0, together->white));
    static_cast<void>(textures->chooseAlways(kNoEnvironment, together->dark));
    static_cast<void>(textures->chooseAlways(kNoTable, together->plain));
    // The grading table, if the grade has one.
    if (const std::uint64_t kTable = scene.grading.table; kTable != 0 && sampled) {
        static_cast<void>(textures->choose(kTable, textureGiven(kTable)));
    }
    // The sky's picture, if it is one, and the one it changes to.
    skyPictureOf(scene.lights.environment, scene.lights.nextEnvironment);
    if (scene.lights.nextShare > 0) {
        skyPictureOf(scene.lights.nextEnvironment, scene.lights.environment);
    }
    // The light of each reflection probe's picture, if it is one, and the
    // pictures the atlas is to draw and does not hold already.
    probeAtlas->learnAll(scene, [this](std::uint64_t id) {
        return textureGiven(id);
    });
    probeAtlas->expect(scene, *textures, sampled);
    for (const std::uint64_t kId : probeAtlas->lacks(scene)) {
        static_cast<void>(textures->choose(kId, textureGiven(kId)));
    }
    // The terrains' heights and holes, until the land's shadow has its own.
    for (const std::uint64_t kId : land->needs(scene)) {
        static_cast<void>(textures->choose(kId, textureGiven(kId)));
    }
    // What the frame's emitters, ribbons, post processes, decals, and
    // draws sample.
    for (const std::uint64_t kId : sampledIds) {
        static_cast<void>(textures->choose(kId, textureGiven(kId)));
    }
    // Those of the grounds something grows on.
    clumps->choose(*textures, [this](std::uint64_t id) {
        return textureGiven(id);
    });
    unfinished = unfinished || textures->statistics().uploadsDeferred != kDeferred;
    statistics.uploadsDeferred += textures->statistics().uploadsDeferred - kDeferred;
}

} // namespace rawframe::render_scene_gpu
