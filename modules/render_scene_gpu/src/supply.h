#pragma once

#include "clumps.h"
#include "environment.h"
#include "land.h"
#include "meshes.h"
#include "probes.h"
#include "rawframe/render/textures.h"
#include "rawframe/render/uploads.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "stands.h"
#include "together.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace rawframe::render_scene_gpu {

/// The meshes and textures a view's frame asks for, and what it was given of them.
/// It plans them before any view chooses, and then chooses this view's own.
struct Supply {
    /// The renderer's own, which it plans and chooses in.
    std::optional<DeviceMeshes>& held;
    std::unique_ptr<render::DeviceTextures>& textures;
    std::shared_ptr<Together>& together;
    std::optional<Clumps>& clumps;
    std::optional<Stood>& stood;
    std::optional<ProbeAtlas>& probeAtlas;
    std::optional<LandShadow>& land;
    RendererStatistics& statistics;
    /// Whether the frame lacks something it draws with.
    bool& unfinished;

    /// Where the frame's meshes and textures come from.
    MeshSource meshes{};
    TextureSource sampled{};
    /// What the last frame was given for each mesh and texture it asked for:
    /// nothing, or that one, however long it is held since.
    struct Given {
        std::uint64_t id = 0;
        std::weak_ptr<const void> what;
        bool none = false;
    };
    std::vector<Given> givenMeshes{};
    std::vector<Given> givenTextures{};
    /// Whether the sky it turns into is not mixed in yet, which nobody is kept
    /// waiting for: its pipeline takes the longest, and that a sky turns a little
    /// later is not seen.
    bool skyWaits = false;
    /// The render textures' views this one samples.
    std::vector<TextureView*> views{};
    /// The meshes this frame wants, each once.
    std::vector<std::uint64_t> wantedMeshes{};
    /// The textures it samples, each once, and those kept beside them.
    std::vector<std::uint64_t> sampledIds{};
    std::vector<std::uint64_t> keptTextures{};
    /// The sky's pictures last seen.
    SkyPictures skies{};
    /// The meshes past what one frame may draw, until somebody takes them.
    std::optional<MeshesPast> past{};
    bool saidPast = false;

    /// Before any view chooses: what `frame` is to draw, and how large in its
    /// picture of `height` pixels, so that the frame is settled for all of them
    /// together. Without a frame it wants nothing.
    void plan(const render_scene::SceneFrame* frame, std::uint32_t height);

    /// The meshes this frame draws, of those it was settled with from `share`. A
    /// draw whose mesh is not chosen is left out.
    std::map<std::uint64_t, const HeldMesh*> meshesOf(render::UploadShare& share);

    /// The textures this frame's materials sample, white first, of what the
    /// frame was settled with and what is left of `share`; a material whose
    /// texture is not chosen samples white.
    void texturesOf(const render_scene::SceneFrame& scene, render::UploadShare& share);

    /// The sky's picture `id` where this frame holds it, or none.
    [[nodiscard]] const SkyPicture* skyHeld(std::uint64_t id) const;

    /// The meshes and textures this frame asked for and was not given, but for
    /// the render textures, which the views before it draw.
    [[nodiscard]] std::uint32_t missing() const;
    /// Whether another frame of the same would be given the same.
    [[nodiscard]] bool settled() const;

private:
    std::shared_ptr<const texture::Texture> textureGiven(std::uint64_t id);
    /// The meshes `scene` wants, each once.
    void wantMeshes(const render_scene::SceneFrame& scene);
    /// The textures `scene`'s materials sample, and those of its grounds; and
    /// what is kept without being uploaded for it: what every frame samples, and
    /// the probes' pictures, which the atlas may hold already.
    void wantTextures(const render_scene::SceneFrame& scene);
    /// The sky's picture `id` chosen for the frame, if it is one: its
    /// irradiance taken only when it was not seen before, in the place of
    /// the one that is not `other`.
    void skyPictureOf(std::uint64_t id, std::uint64_t other);
};

} // namespace rawframe::render_scene_gpu
