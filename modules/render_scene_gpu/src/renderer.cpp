#include "rawframe/render_scene_gpu/renderer.h"

#include "ahead.h"
#include "blocks.h"
#include "bloom.h"
#include "capture.h"
#include "casting.h"
#include "clumps.h"
#include "contact.h"
#include "decals.h"
#include "environment.h"
#include "focus.h"
#include "land.h"
#include "local.h"
#include "meshes.h"
#include "metering.h"
#include "mirror.h"
#include "models.h"
#include "motion.h"
#include "occlusion.h"
#include "overlay.h"
#include "particles.h"
#include "picture.h"
#include "pipelines.h"
#include "places.h"
#include "post.h"
#include "probes.h"
#include "rawframe/base/rf_lap.h"
#include "rawframe/cover_gpu/covers.h"
#include "rawframe/particles_gpu/particles.h"
#include "rawframe/render/textures.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "rawframe/texture/environment.h"
#include "reflection.h"
#include "runs.h"
#include "sampled.h"
#include "skies.h"
#include "skinning.h"
#include "stands.h"
#include "tables.h"
#include "temporal.h"
#include "together.h"
#include "view_buffers.h"
#include "writes.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <maul-rhi/encoder.h>
#include <maul-rhi/frame.h>
#include <maul-rhi/pipeline.h>
#include <maul-rhi/resources.h>
#include <maul-rhi/shader.h>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::render_scene_gpu {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, SceneGpuError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kSceneGpuDomain, code(error), why).error()};
}

mrhiAccess wholeOf(mrhiResourceId resource, mrhiAccessKind kind) noexcept {
    return mrhiAccess{
        .resource = resource,
        .kind = kind,
        .range = {
            .baseMip = 0, .mipCount = MRHI_REMAINING, .baseLayer = 0, .layerCount = MRHI_REMAINING, .aspect = {}}};
}

/// The textures the renderer itself has every frame sample: white, dark, and
/// a plain grading table.
constexpr std::size_t kOwnTextures = 3;
/// The samples a pixel of a pane's picture, where no view asks for any.
constexpr std::uint32_t kPaneSamples = 4;

static_assert(cover_gpu::kInstanceBytes == kInstanceBytes, "a clump is placed as a model is");

} // namespace

struct SceneRenderer::State {
    render::Device* device = nullptr;
    mrhiDevice* native = nullptr;
    RendererLimits limits;
    RendererStatistics statistics;
    /// Its shaders, samplers, and pipelines, shared with the renderers made
    /// to share them.
    std::shared_ptr<Pipelines> pipelines;
    /// The temporal pass and its pictures.
    std::optional<TemporalPass> temporal;
    /// The exposure the device holds, and its metering.
    std::optional<Metering> metering;
    std::optional<DeviceSkinning> skinning;
    /// What grows on its grounds.
    std::optional<Clumps> clumps;
    /// What stands at given places.
    std::optional<Stood> stood;
    /// Its light read back for a tool.
    std::optional<LightCapturing> capturing;
    /// Its ambient occlusion, when a view asks.
    std::optional<OcclusionPass> occlusion;
    /// Its screen-space reflections, when a view asks.
    std::optional<ReflectionPass> reflecting;
    /// The mirror in its view, when it has one.
    std::optional<MirrorPass> mirroring;
    /// The far land's shadow, and what reads it with the contact shadows.
    std::optional<LandShadow> land;
    std::optional<ContactPass> contact;
    /// The shadow maps.
    std::optional<ShadowPasses> shadows;
    /// The models' passes and their targets.
    std::optional<ModelPasses> models;
    /// The decals' textures.
    std::optional<DecalAtlas> decalAtlas;
    /// The reflection probes' pictures.
    std::optional<ProbeAtlas> probeAtlas;
    std::optional<DevicePlaces> places;
    /// Its motion blur, when a view asks.
    std::optional<MotionBlurPass> motionBlur;
    /// Its depth of field, when a view asks.
    std::optional<DepthOfFieldPass> focus;
    /// Its bloom, when a view asks.
    std::optional<BloomPass> bloom;
    /// Its local exposure, when a view asks.
    std::optional<LocalExposurePass> local;
    /// What times the scene's passes.
    PassTimer timer;
    /// Its picture, graded and tonemapped, and antialiased by FXAA when a
    /// view asks.
    std::optional<PicturePass> picture;
    /// Its post processes, where a view's camera has them.
    std::optional<PostProcessPass> post;
    /// What an editor draws over its picture, where a view has any.
    std::optional<OverlayPass> overlay;
    /// Its particles, trails, and beams, where a view draws any.
    ///
    std::unique_ptr<particles_gpu::Particles> particles;
    /// What it draws over the composed picture, after the canvas,
    /// and whether the open frame has that.
    struct Composed final : render::FrameRecorder {
        State* state = nullptr;
        /// What it draws is written with the view it is drawn over.
        void plan(render::UploadBudget& /*uploads*/, std::uint32_t /*height*/) override {
        }
        result::Status declare(render::Frame& open) override {
            return state->declareComposed(open);
        }
        result::Status record(render::Frame& /*open*/) override {
            return state->recordComposed();
        }
        void ended(bool /*submitted*/) noexcept override {
        }
    };
    Composed composed;
    bool composing = false;
    /// What the device's views share, and what this one draws of it.
    std::shared_ptr<Together> together;
    std::optional<DeviceMeshes> held;
    std::optional<MeshesPast> past;
    bool saidPast = false;
    /// The materials' textures, and the white one a material
    /// sampling none samples, held as texture nought.
    std::unique_ptr<render::DeviceTextures> textures;
    std::optional<Ahead> ahead;
    /// The sky's pictures last seen, a changing sky's two: each with its
    /// irradiance, taken once, and a count of the readings.
    struct SkyPicture {
        std::uint64_t id = 0;
        std::shared_ptr<const texture::Texture> texture;
        std::array<std::array<float, 4>, 9> irradiance{};
        std::uint64_t read = 0;
    };
    std::array<SkyPicture, 2> skyPictures;
    std::uint64_t skyReadings = 0;
    /// The sky between two pictures.
    std::optional<SkyMix> skyMix;
    /// The samples a pixel the device renders every target of the models'
    /// passes with, as Maul RHI's mask.
    std::uint8_t sampleCounts = 0;
    /// What the next frame draws.
    const render_scene::SceneFrame* frame = nullptr;
    MeshSource meshes;
    TextureSource sampled;
    /// Whether the last frame lacked something it draws with, and what it
    /// was given for each mesh and texture it asked for: nothing, or that
    /// one, however long it is held since.
    bool unfinished = true;
    struct Given {
        std::uint64_t id = 0;
        std::weak_ptr<const void> what;
        bool none = false;
    };
    std::vector<Given> givenMeshes;
    std::vector<Given> givenTextures;

    std::shared_ptr<const texture::Texture> textureGiven(std::uint64_t id) {
        std::shared_ptr<const texture::Texture> made = sampled ? sampled(id) : nullptr;
        givenTextures.push_back({.id = id, .what = made, .none = made == nullptr});
        return made;
    }

    /// Whether the sky it turns into is not mixed in yet, which nobody is kept
    /// waiting for: its pipeline takes the longest, and that a sky turns a little
    /// later is not seen.
    bool skyWaits = false;

    /// The meshes and textures this frame asked for and was not given, but for
    /// the render textures, which the views before it draw.
    [[nodiscard]] std::uint32_t missing() const {
        const auto kOpen = [this](const Given& each) {
            return each.none && !std::ranges::contains(views, each.id, &TextureView::id);
        };
        return static_cast<std::uint32_t>(std::ranges::count_if(givenMeshes, kOpen) +
                                          std::ranges::count_if(givenTextures, kOpen));
    }

    [[nodiscard]] bool settled() const {
        const auto kSame = [](const Given& each, const std::shared_ptr<const void>& now) {
            return each.none == (now == nullptr) && !each.what.owner_before(now) && !now.owner_before(each.what);
        };
        return !unfinished && !skyWaits && std::ranges::all_of(givenMeshes, [&](const Given& each) {
            return kSame(each, meshes ? meshes(each.id) : nullptr);
        }) && std::ranges::all_of(givenTextures, [&](const Given& each) {
            return kSame(each, sampled ? sampled(each.id) : nullptr);
        });
    }

    /// The render textures' views this one samples.
    std::vector<TextureView*> views;
    /// The meshes this frame wants, each once.
    std::vector<std::uint64_t> wantedMeshes;
    /// The textures it samples, each once, and those kept beside them.
    std::vector<std::uint64_t> sampledIds;
    std::vector<std::uint64_t> keptTextures;

    ~State() {
        if (ahead.has_value() && together->ahead == &*ahead) {
            together->ahead = nullptr;
        }
    }

    /// Before any view chooses: what this one is to draw, and how large in its
    /// picture of `height` pixels, so that the frame is settled for all of them
    /// together.
    void planHeld(std::uint32_t height) {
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

    /// The meshes `scene` wants, each once.
    void wantMeshes(const render_scene::SceneFrame& scene) {
        wantedMeshes.clear();
        std::vector<const std::vector<render_scene::SceneDraw>*> lists = {
            &scene.draws, &scene.shadows.casters, &scene.lightShadows.casters};
        if (scene.mirror.has_value()) {
            lists.push_back(&scene.mirror->frame->draws);
            lists.push_back(&scene.mirror->frame->shadows.casters);
        }
        for (const std::vector<render_scene::SceneDraw>* kList : lists) {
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

    /// The meshes this frame draws, of those it was settled with from `share`. A
    /// draw whose mesh is not chosen is left out.
    std::map<std::uint64_t, const HeldMesh*> meshesOf(const MeshSource& given, render::UploadShare& share) {
        together->meshes->settle(share, statistics);
        held->begin();
        const MeshSource kNoted = [&](std::uint64_t id) {
            std::shared_ptr<const mesh::Mesh> made = given ? given(id) : nullptr;
            givenMeshes.push_back({.id = id, .what = made, .none = made == nullptr});
            return made;
        };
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

    /// The sky's picture `id` chosen for the frame, if it is one: its
    /// irradiance taken only when it was not seen before, in the place of
    /// the one that is not `other`.
    void skyPictureOf(std::uint64_t id, std::uint64_t other) {
        if (id == 0 || !sampled) {
            return;
        }
        const std::shared_ptr<const texture::Texture> kGiven = textureGiven(id);
        if (kGiven == nullptr || !texture::isEnvironment(*kGiven)) {
            return;
        }
        static_cast<void>(textures->choose(id, kGiven));
        const std::shared_ptr<const texture::Texture> kPicture = textures->image(id);
        if (kPicture == nullptr || !texture::isEnvironment(*kPicture)) {
            return;
        }
        auto place = std::ranges::find(skyPictures, id, &SkyPicture::id);
        if (place == skyPictures.end()) {
            place = skyPictures.begin() + (skyPictures.front().id == other ? 1 : 0);
        }
        if (place->id != id || place->texture != kPicture) {
            *place = SkyPicture{.id = id,
                                .texture = kPicture,
                                .irradiance = kPicture->irradiance.has_value() ? *kPicture->irradiance
                                                                               : texture::irradianceOf(*kPicture),
                                .read = ++skyReadings};
        }
    }

    /// The sky's picture `id` where this frame holds it, or none.
    [[nodiscard]] const SkyPicture* skyHeld(std::uint64_t id) const {
        const auto kHeld = std::ranges::find(skyPictures, id, &SkyPicture::id);
        return id != 0 && kHeld != skyPictures.end() && textures->cube(id) && textures->resource(id) != 0 ? &*kHeld
                                                                                                          : nullptr;
    }

    /// The textures `scene`'s materials sample, and those of its grounds; and
    /// what is kept without being uploaded for it: what every frame samples, and
    /// the probes' pictures, which the atlas may hold already.
    void wantTextures(const render_scene::SceneFrame& scene) {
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

    /// The textures this frame's materials sample, white first, of what the
    /// frame was settled with and what is left of `share`; a material whose
    /// texture is not chosen samples white.
    void texturesOf(const render_scene::SceneFrame& scene, render::UploadShare& share) {
        const std::uint64_t kDeferred = textures->statistics().uploadsDeferred;
        textures->settle(share);
        textures->begin(share);
        static_cast<void>(textures->chooseAlways(0, together->white));
        static_cast<void>(textures->chooseAlways(kNoEnvironment, together->dark));
        static_cast<void>(textures->chooseAlways(kNoTable, together->plain));
        if (const std::uint64_t kTable = scene.grading.table; kTable != 0 && sampled) {
            static_cast<void>(textures->choose(kTable, textureGiven(kTable)));
        }
        skyPictureOf(scene.lights.environment, scene.lights.nextEnvironment);
        if (scene.lights.nextShare > 0) {
            skyPictureOf(scene.lights.nextEnvironment, scene.lights.environment);
        }
        const auto kLearn = [this](const std::vector<render_scene::SceneProbe>& probes) {
            for (const render_scene::SceneProbe& kProbe : probes) {
                if (kProbe.environment == 0 || probeAtlas->knows(kProbe.environment)) {
                    continue;
                }
                const std::shared_ptr<const texture::Texture> kPicture = textureGiven(kProbe.environment);
                if (kPicture != nullptr && texture::isEnvironment(*kPicture)) {
                    probeAtlas->learn(kProbe.environment, *kPicture);
                }
            }
        };
        kLearn(scene.probes);
        if (scene.mirror.has_value()) {
            kLearn(scene.mirror->frame->probes);
        }
        for (const std::uint64_t kId : probeAtlas->lacks(scene)) {
            static_cast<void>(textures->choose(kId, textureGiven(kId)));
        }
        for (const std::uint64_t kId : land->needs(scene)) {
            static_cast<void>(textures->choose(kId, textureGiven(kId)));
        }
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

    struct Declared;

    /// What the shadow passes draw with this frame.
    [[nodiscard]] Casting castingOf(const Declared& now) const noexcept {
        return Casting{.native = native,
                       .pipelines = pipelines.get(),
                       .held = &*held,
                       .skinning = &*skinning,
                       .textures = textures.get(),
                       .instances = now.instances,
                       .materials = now.materialsResource,
                       .materialsBytes = now.materialsBytes()};
    }

    /// What the open frame declared, until it is recorded and ends.
    struct Declared : ViewBuffers {
        mrhiPassId upload{};
        /// The light the bloom and the picture take.
        mrhiResourceId shown{};
        /// The sky's picture bound this frame, or the dark cube.
        mrhiResourceId environment{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };

    /// What the next frame writes anew, as said before any share is given.
    std::uint64_t needed = 0;
    void plan(render::UploadBudget& uploads, std::uint32_t height) {
        needed = 0;
        if (frame != nullptr) {
            clumps->plan(*frame, limits.maximumCoverGrounds, limits.maximumClumps);
            stood->plan(*frame, limits.maximumPlants);
            needed = writtenBytesOf(*frame) + clumps->uploads() + stood->uploads();
        }
        planHeld(height);
        if (std::exchange(together->plannedIn, together->meshes->frame()) != together->meshes->frame()) {
            together->needed = 0;
            together->share.reset();
        }
        together->needed += needed;
        uploads.needs(needed);
    }

    /// Whether an effect a frame `wants` can be drawn: its pipelines asked
    /// for the first time it is wanted, and made.
    result::Result<bool> made(bool wants, Effect effect) {
        if (!wants) {
            return false;
        }
        pipelines->frameWants(effect);
        RAWFRAME_TRY_ASSIGN(const bool kMade, pipelines->wanted(effect));
        unfinished = unfinished || !kMade;
        return kMade;
    }

    result::Status declare(render::Frame& open) {
        // The frame's passes timed while it is declared, none after.
        timer.declaring(&open);
        auto declaredNow = declareTimed(open);
        timer.declaring(nullptr);
        return declaredNow;
    }

    result::Status declareTimed(render::Frame& open) {
        declared.reset();
        unfinished = true;
        givenMeshes.clear();
        givenTextures.clear();
        if (frame == nullptr) {
            return {};
        }
        device->pump();
        RAWFRAME_TRY_ASSIGN(const bool kReady, pipelines->ready());
        if (!kReady) {
            ++statistics.framesWaiting;
            pipelines->wantPrograms(*frame, !frame->decals.empty(), false);
            return {};
        }
        // Each part of the frame says what it goes without.
        unfinished = false;
        Declared now;
        // What the frame writes anew comes first (`plan`), then the particles
        // that find room; the meshes, then the textures, take from this
        // scene's share of what is left.
        const std::uint64_t kParticleBytes = particles_gpu::uploadBytesOf(frame->particles, open.uploads->needsLeft());
        open.uploads->needs(kParticleBytes);
        if (!together->share.has_value()) {
            together->share = open.uploads->share(
                together.get(), limits.uploadBytesPerFrame - std::min(limits.uploadBytesPerFrame, together->needed));
        }
        render::UploadShare& share = *together->share;
        // The rooms first: they are small, and one that comes into view at a
        // cut is then lit by place from its first frame.
        RAWFRAME_TRY(places->hold(*frame, share));
        unfinished = unfinished || places->waits();
        RAWFRAME_TRY(stood->hold(*frame, share));
        const std::map<std::uint64_t, const HeldMesh*> kUsable = meshesOf(meshes, share);
        texturesOf(*frame, share);
        now.take(*frame, kUsable, open.width, open.height, statistics.modelsLeftOut);
        RAWFRAME_TRY(clumps->declare(*frame, kUsable, now.placed));
        unfinished = unfinished || clumps->waiting();
        RAWFRAME_TRY(stood->declare(*frame, kUsable, now.placed));
        unfinished = unfinished || stood->waits();
        // Everything this frame uses: the meshes it draws, imported; its
        // placements and view; and its targets.
        std::vector<mrhiAccess> meshWrites;
        std::vector<mrhiAccess> meshReads;
        RAWFRAME_TRY(held->import(meshWrites, meshReads));
        RAWFRAME_TRY(textures->import());
        // The render textures' pictures, drawn by the views before this one.
        for (const TextureView* kView : views) {
            if (const std::optional<std::uint64_t> kPicture = kView->picture()) {
                textures->lend(kView->id(), *kPicture);
            }
        }
        for (const std::uint64_t kTexture : textures->uploading()) {
            meshWrites.push_back(wholeOf(resourceOf(kTexture), mrhi_accessCopyDestination));
        }
        now.width = open.width;
        now.height = open.height;
        // The sky's picture where it is held this frame, or the one it
        // changes to where only that is: its levels, and the irradiance
        // taken from it; and with both, what lies between them.
        const SkyPicture* kNext = frame->lights.nextShare > 0 ? skyHeld(frame->lights.nextEnvironment) : nullptr;
        const SkyPicture* kFirst = skyHeld(frame->lights.environment);
        const bool kLacked = unfinished;
        RAWFRAME_TRY_ASSIGN(
            const bool kMixing,
            made(kFirst != nullptr && kNext != nullptr && kFirst != kNext && frame->lights.nextShare < 1,
                 Effect::Skies));
        skyWaits = unfinished && !kLacked;
        unfinished = kLacked;
        const SkyPicture* kSky =
            kFirst == nullptr || (kNext != nullptr && frame->lights.nextShare >= 1) ? kNext : kFirst;
        // In 256ths: a finer step than the eye tells, so an evening's sky is
        // mixed again a few times a second rather than each frame.
        const auto kSteps = static_cast<std::uint32_t>(std::lround(frame->lights.nextShare * 256));
        const float kShare = kMixing ? static_cast<float>(kSteps) / 256 : 0;
        if (kSky != nullptr) {
            now.block.environment = {0, 0, 0, static_cast<float>(kSky->texture->levels.size())};
            now.block.irradiance = kSky->irradiance;
            now.environment = resourceOf(textures->resource(kSky->id));
            for (std::size_t term = 0; kMixing && term < now.block.irradiance.size(); ++term) {
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    now.block.irradiance[term][channel] =
                        std::lerp(kFirst->irradiance[term][channel], kNext->irradiance[term][channel], kShare);
                }
            }
        } else {
            now.environment = resourceOf(textures->resource(kNoEnvironment));
        }
        SkyMixture mixture;
        if (kMixing) {
            mixture = SkyMixture{.from = kFirst->id,
                                 .to = kNext->id,
                                 .fromRead = kFirst->read,
                                 .toRead = kNext->read,
                                 .side = kFirst->texture->levels.front().width,
                                 .levels = static_cast<std::uint32_t>(kFirst->texture->levels.size()),
                                 .share = kSteps};
        }
        RAWFRAME_TRY(skyMix->declare(kMixing ? &mixture : nullptr,
                                     now.environment,
                                     kMixing ? resourceOf(textures->resource(kNext->id)) : mrhiResourceId{}));
        if (kMixing) {
            now.environment = skyMix->cube();
        }
        const bool kPictured = kSky != nullptr;
        Horizon horizon;
        if (kPictured && frame->air.enabled) {
            horizon = horizonOf(*kSky->texture, frame->lights.toSun, frame->air.glow);
            if (kMixing) {
                const Horizon kBeyond = horizonOf(*kNext->texture, frame->lights.toSun, frame->air.glow);
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    horizon.around[channel] = std::lerp(horizon.around[channel], kBeyond.around[channel], kShare);
                    horizon.sun[channel] = std::lerp(horizon.sun[channel], kBeyond.sun[channel], kShare);
                }
            }
        }
        now.block.air = airBlockOf(*frame, now.block, horizon);
        now.sky = skyOf(*frame, now.block, inverseOf(now.block.viewProjection));
        // The upload pass writes what the drawing reads.
        std::vector<mrhiAccess> writes;
        RAWFRAME_TRY(now.declare(native, writes));
        // Posed models' vertices, skinned before anything draws them.
        RAWFRAME_TRY_ASSIGN(const bool kSkinning, made(!frame->palette.empty(), Effect::Skinning));
        RAWFRAME_TRY(skinning->declare(*frame, kUsable, kSkinning, writes));
        statistics.modelsSkinned += skinning->skinned();
        RAWFRAME_TRY(shadows->declare(*frame, now.block, writes));
        // Antialiased over time, the temporal pass blends the frame with the
        // picture before into the other kept picture.
        RAWFRAME_TRY(temporal->declare(*frame, open.width, open.height, writes));
        // Multisampled where the view asks it, the device renders every
        // target so, and the pipelines, asked for the first count a view
        // asks, are made.
        if (pipelines->samples == 0 && frame->samples > 1 && (sampleCounts & frame->samples) != 0) {
            pipelines->samples = frame->samples;
        }
        // No frame before smooths a pane's picture, as the reflections' pass does
        // another mirror's: it takes as many samples a pixel as the views do,
        // four where none asks. Another's would have the ground's inside, which
        // that pass tells by its alpha, mixed into what stands before it.
        const bool kPaned = frame->mirror.has_value() && frame->mirror->pane;
        if (pipelines->samples == 0 && kPaned && (sampleCounts & kPaneSamples) != 0) {
            pipelines->samples = kPaneSamples;
        }
        RAWFRAME_TRY_ASSIGN(const bool kSampled,
                            made(pipelines->samples > 1 && (frame->samples > 1 || kPaned), Effect::Multisampled));
        const bool kSampling = kSampled && frame->samples > 1;
        // Each effect the view wants, once its pipelines are made.
        RAWFRAME_TRY_ASSIGN(const bool kOccluding, made(frame->occlusion.enabled, Effect::Occlusion));
        // The reflections read the picture before, which only a view
        // antialiased over time keeps; a mirror is of the frame itself.
        const bool kReflects = frame->mirror.has_value() || (frame->reflections.enabled && frame->temporal.enabled);
        RAWFRAME_TRY_ASSIGN(const bool kReflectable, made(kReflects, Effect::Reflections));
        RAWFRAME_TRY_ASSIGN(const bool kMirrorSampling, made(kReflects && kSampling, Effect::MultisampledMirror));
        const bool kReflecting = kReflectable && (!kSampling || kMirrorSampling);
        // The prepass's surfaces: with the bent normals beside them, a part of
        // the reflections' effect, or alone for the occlusion and for contact
        // shadows that have to pass over what casts nothing; also while the
        // reflections' own are being made, so the occlusion does not go out.
        RAWFRAME_TRY_ASSIGN(
            const bool kPlain,
            made((frame->occlusion.enabled || ContactPass::tells(*frame)) && !kReflecting, Effect::Surfaces));
        const bool kSurfaces = kPlain || kReflecting;
        RAWFRAME_TRY_ASSIGN(const bool kBlurring, made(frame->motionBlur.enabled, Effect::MotionBlur));
        RAWFRAME_TRY_ASSIGN(const bool kFocusing, made(frame->depthOfField.enabled, Effect::DepthOfField));
        RAWFRAME_TRY_ASSIGN(const bool kBlooming, made(frame->bloom.enabled, Effect::Bloom));
        RAWFRAME_TRY_ASSIGN(const bool kExposing, made(frame->localExposure.enabled, Effect::LocalExposure));
        RAWFRAME_TRY_ASSIGN(const bool kSmoothing, made(frame->fxaa, Effect::Fxaa));
        RAWFRAME_TRY_ASSIGN(const bool kOverlaying, made(!frame->overlay.empty() || frame->ground, Effect::Overlay));
        RAWFRAME_TRY_ASSIGN(const bool kLanded, made(LandShadow::wanted(*frame), Effect::Land));
        RAWFRAME_TRY(land->declare(*frame, kLanded, *textures, writes));
        RAWFRAME_TRY_ASSIGN(const bool kContacting,
                            made(ContactPass::asked(*frame) || LandShadow::wanted(*frame), Effect::ContactShadows));
        RAWFRAME_TRY_ASSIGN(const bool kDecaling, made(!frame->decals.empty(), Effect::Decals));
        RAWFRAME_TRY(decalAtlas->declare(*frame, kDecaling, *textures, writes));
        now.block.decals = {decalAtlas->drawn() > 0 ? 1.0F : 0.0F, 0, 0, 0};
        now.block.mode = {static_cast<float>(frame->mode), 0, 0, 0};
        RAWFRAME_TRY_ASSIGN(const bool kProbing, made(!frame->probes.empty(), Effect::Probes));
        RAWFRAME_TRY(probeAtlas->declare(*frame, kProbing, *textures));
        unfinished = unfinished || probeAtlas->waits();
        // The rooms lit by place, told in the probes' blocks before anything
        // reads those.
        RAWFRAME_TRY_ASSIGN(const bool kPlacing,
                            made(std::ranges::any_of(frame->probes,
                                                     [](const render_scene::SceneProbe& probe) {
                                                         return probe.places != nullptr;
                                                     }),
                                 Effect::Places));
        RAWFRAME_TRY(
            places->declare(*frame, kPlacing, now.block, probeAtlas->rooms(), probeAtlas->blockBytes(), writes));
        probeAtlas->shareRooms(*frame);
        RAWFRAME_TRY(probeAtlas->declareBlocks(places->litBytes(), writes));
        probeAtlas->giveRooms(now.block.air, *frame, frame->air.albedo);
        now.sky.air = skyAirOf(now.block.air, now.block.environment[3] > 0.5F);
        RAWFRAME_TRY(occlusion->declare(*frame, kSurfaces && kOccluding, now.block, open.width, open.height, writes));
        // The mirror's picture, whose levels the bloom's halving makes.
        RAWFRAME_TRY_ASSIGN(const bool kMirroring, made(frame->mirror.has_value(), Effect::Bloom));
        // A pane's picture asks the materials' own programs for as many samples
        // too, and has one until they are made.
        if (kSampled && kPaned) {
            pipelines->wantPrograms(*frame, false, true);
        }
        RAWFRAME_TRY(mirroring->declare(*frame,
                                        kMirroring && kReflecting,
                                        kSkinning,
                                        kUsable,
                                        stood->mirrored(),
                                        now,
                                        *probeAtlas,
                                        open.width,
                                        open.height,
                                        kSampled && kPaned && !pipelines->programsWaiting() ? pipelines->samples : 1,
                                        writes));
        // The reflections read the picture before, so only where it is
        // reused.
        RAWFRAME_TRY(
            reflecting->declare(*frame,
                                kReflecting,
                                now.block,
                                temporal->enabled() && temporal->reused() ? temporal->before() : mrhiResourceId{},
                                mirroring->seen(),
                                resourceOf(textures->resource(0)),
                                open.width,
                                open.height,
                                writes));
        now.block.reflections = {reflecting->enabled() ? 1.0F : 0.0F, 0, 0, 0};
        if (const MirrorSeen* const kPane = mirroring->pane(); kPane != nullptr) {
            now.block.mirroring = kPane->surface;
            now.block.reflections[1] = kPane->share;
            now.block.reflections[2] = static_cast<float>(kPane->levels);
            now.block.reflections[3] = frame->mirror->reach;
        }
        if (const MirrorSeen* const kSeen = mirroring->seen(); kSeen != nullptr) {
            now.block.mirroring = kSeen->surface;
            now.block.reflections[3] = kSeen->waves;
        }
        RAWFRAME_TRY(contact->declare(*frame, kContacting, *land, now.block, open.width, open.height, writes));
        const std::uint32_t kSamples = kSampling ? pipelines->samples : 1;
        const bool kTelling = kSurfaces && contact->enabled() && ContactPass::tells(*frame);
        now.block.contact = {
            contact->enabled() ? 1.0F : 0.0F, kTelling ? 2.0F * static_cast<float>(kSamples) : 0.0F, 0, 0};
        // Where a translucent model transmits, a copy of what lies behind
        // it for it to read.
        const bool kTransmits = std::ranges::any_of(now.placed.translucentRuns, [](const Run& run) {
            return run.program != nullptr && run.program->transmits;
        });
        // Its levels halved by the bloom's halving, once its pipelines are
        // made, so a rough model blurs what it lets through.
        RAWFRAME_TRY_ASSIGN(const bool kHalving, made(kTransmits, Effect::Bloom));
        // With the ambient occlusion, the reflections, or what casts nothing
        // to tell, each point's surface beside its depth.
        RAWFRAME_TRY(models->declare(open.width,
                                     open.height,
                                     kSamples,
                                     occlusion->enabled() || reflecting->enabled() || kTelling,
                                     kReflecting,
                                     {.waters = !now.placed.waterRuns.empty(),
                                      .transmits = kTransmits,
                                      .blurred = kHalving,
                                      .translucent = !now.placed.translucentRuns.empty()}));
        // Each material's own program's pipelines, as this frame draws its
        // models; until they are made, the engine's own draw them.
        // A model is drawn by its program when every pass it is
        // drawn in that runs a material's code has its program's pipeline.
        const bool kDecaled = decalAtlas->drawn() > 0;
        const bool kSurfaced = models->surfaced();
        const bool kAsked = pipelines->wantPrograms(*frame, kDecaled, kSampling);
        unfinished = unfinished || !kAsked || pipelines->programsWaiting();
        pipelines->forgetPrograms();
        pipelines->tellRefused(statistics);
        for (const Runs* kRuns :
             {&now.placed.runs, &now.placed.maskedRuns, &now.placed.waterRuns, &now.placed.translucentRuns}) {
            const bool kOpaque = kRuns == &now.placed.runs;
            const bool kMasked = kRuns == &now.placed.maskedRuns;
            const bool kWater = kRuns == &now.placed.waterRuns;
            const Shade kShade = kOpaque ? Shade::Lit : kMasked ? Shade::Masked : kWater ? Shade::Water : Shade::Glass;
            for (const Run& kRun : *kRuns) {
                if (kRun.program == nullptr) {
                    continue;
                }
                // The prepass's pipeline running the material's code, if
                // any: an opaque model's depth only where it moves its
                // vertices.
                const bool kMoves = kRun.program->moves;
                const std::optional<Shade> kPrepass =
                    kMasked ? std::optional{!kSurfaced    ? Shade::Cut
                                            : kReflecting ? Shade::CutBentSurfaces
                                                          : Shade::CutSurfaces}
                    : (kOpaque || kWater) && kSurfaced
                        ? std::optional{kReflecting ? Shade::BentSurfaces : Shade::Surfaces}
                    : (kOpaque || kWater) && kMoves ? std::optional{Shade::Depth}
                                                    : std::nullopt;
                // A masked model casting shadows is cut by its program there
                // too, as is a translucent one by what it covers,
                // and a moving one is moved there.
                const std::optional<Shade> kCast = kMasked || kWater || kShade == Shade::Glass
                                                       ? std::optional{Shade::CutCasting}
                                                   : kMoves ? std::optional{Shade::Casting}
                                                            : std::nullopt;
                const bool kOwn =
                    pipelines->programPipeline(kRun.program, kShade, kDecaled, kSampling) != nullptr &&
                    (!kPrepass.has_value() ||
                     pipelines->programPipeline(kRun.program, *kPrepass, false, kSampling && !kWater) != nullptr) &&
                    (!kCast.has_value() || frame->shadows.count == 0 ||
                     pipelines->programPipeline(kRun.program, *kCast, false, false) != nullptr);
                (kOwn ? statistics.programModelsDrawn : statistics.programModelsWaiting) += kRun.count;
            }
        }
        RAWFRAME_TRY(motionBlur->declare(*frame, kBlurring, open.width, open.height, writes));
        RAWFRAME_TRY(focus->declare(*frame, kFocusing, open.width, open.height, writes));
        RAWFRAME_TRY(bloom->declare(*frame, kBlooming, open.width, open.height, writes));
        RAWFRAME_TRY_ASSIGN(const bool kPosting, made(!frame->postProcesses.empty(), Effect::PostProcess));
        RAWFRAME_TRY(post->declare(*frame, kPosting, *textures, writes));
        const std::uint64_t kTable = frame->grading.table;
        const bool kTabled = kTable != 0 && textures->volume(kTable) && textures->resource(kTable) != 0;
        RAWFRAME_TRY(picture->declare(*frame,
                                      kSmoothing,
                                      open.width,
                                      open.height,
                                      bloom->enabled() ? bloom->levels() : 0,
                                      resourceOf(textures->resource(kTabled ? kTable : kNoTable)),
                                      kTabled,
                                      post->at(material::Insertion::BeforeTonemap) > 0,
                                      kExposing,
                                      writes));
        RAWFRAME_TRY(local->declare(*frame, kExposing, open.width, open.height, writes));
        RAWFRAME_TRY(overlay->declare(*frame, kOverlaying, now.block.unjittered, open.width, open.height, writes));
        RAWFRAME_TRY(metering->declare(*frame, writes));
        writes.insert(writes.end(), meshWrites.begin(), meshWrites.end());
        mrhiPassDef uploadDef = mrhiDefaultPassDef();
        uploadDef.passClass = mrhi_passTransfer;
        uploadDef.accesses = writes.data();
        uploadDef.accessCount = static_cast<std::uint32_t>(writes.size());
        if (const mrhiResult kAdded = mrhiAddPass(native, &uploadDef, &now.upload); kAdded != mrhi_success) {
            return failed("the upload pass could not be added", kAdded);
        }
        // New decals' textures into the atlas, after their upload.
        RF_LAP_TRY("declare decalAtlas.addPasses", decalAtlas->addPasses());
        // New probes' pictures into the atlas, and the sky's two into one.
        RF_LAP_TRY("declare probeAtlas.addPasses", probeAtlas->addPasses());
        RF_LAP_TRY("declare skyMix.addPasses", skyMix->addPasses());
        RF_LAP_TRY("declare land.addPasses", land->addPasses());
        // The rooms' places, lit by both.
        RF_LAP_TRY("declare places.addPass",
                   places->addPass(now.environment,
                                   probeAtlas->atlas().index1 != 0 ? probeAtlas->atlas()
                                                                   : resourceOf(textures->resource(kNoEnvironment)),
                                   probeAtlas->blocks()));
        RF_LAP_TRY("declare stood.addPasses", stood->addPasses(open, meshReads));
        // Every pass drawing models reads the meshes and the materials'
        // textures: the shadow passes to cut masked casters.
        for (const std::uint64_t kTexture : textures->chosen()) {
            meshReads.push_back(wholeOf(resourceOf(kTexture), mrhi_accessSampled));
        }
        std::vector<mrhiAccess> ownReads = meshReads;
        RF_LAP_TRY("declare skinning.addPass", skinning->addPass(*held, ownReads));
        RF_LAP_TRY("declare clumps.addPasses", clumps->addPasses(open, *textures, ownReads));
        now.drawnBy(ownReads);
        // The shadow map first: its casters from each cascade's view.
        RF_LAP_TRY("declare shadows.addPasses", shadows->addPasses(ownReads));
        // What the models' passes read besides, the view's and its mirror's:
        // the shadow map too, which the scene's table holds for both.
        std::vector<mrhiAccess> shared;
        shared.push_back(wholeOf(decalAtlas->blocks(), mrhi_accessStorageRead));
        if (decalAtlas->drawn() > 0) {
            shared.push_back(wholeOf(decalAtlas->colors(), mrhi_accessSampled));
        }
        if (decalAtlas->bent() > 0) {
            shared.push_back(wholeOf(decalAtlas->normals(), mrhi_accessSampled));
        }
        shared.push_back(wholeOf(probeAtlas->blocks(), mrhi_accessStorageRead));
        if (probeAtlas->atlas().index1 != 0) {
            shared.push_back(wholeOf(probeAtlas->atlas(), mrhi_accessSampled));
        }
        if (skyMix->cube().index1 != 0) {
            shared.push_back(wholeOf(skyMix->cube(), mrhi_accessSampled));
        }
        shared.push_back(wholeOf(metering->exposure(), mrhi_accessStorageRead));
        shadows->readBy(shared);
        std::vector<mrhiAccess> reads = ownReads;
        now.litBy(reads);
        reads.insert(reads.end(), shared.begin(), shared.end());
        meshReads.insert(meshReads.end(), shared.begin(), shared.end());
        RF_LAP_TRY("declare mirroring.addPasses", mirroring->addPasses(*held, meshReads));
        RF_LAP_TRY("declare models.addPrepass", models->addPrepass(reads));
        RF_LAP_TRY("declare occlusion.addPasses", occlusion->addPasses(models->solidDepth(), models->surfaces()));
        RF_LAP_TRY("declare contact.addPasses",
                   contact->addPasses(models->solidDepth(),
                                      models->surfaces(),
                                      models->surfaced(),
                                      *land,
                                      resourceOf(textures->resource(0))));
        RF_LAP_TRY("declare models.addWaterPrepass", models->addWaterPrepass(reads));
        RF_LAP_TRY(
            "declare reflecting.addPasses",
            reflecting->addPasses(
                models->depth(), models->solidDepth(), models->surfaces(), models->bent(), metering->exposure()));
        // The models, then the sky where none lies, drawn with the exposure
        // the device holds, reading what the occlusion found and
        // what the reflections met.
        std::vector<mrhiAccess> litReads = reads;
        if (occlusion->enabled()) {
            litReads.push_back(wholeOf(occlusion->reaching(), mrhi_accessSampled));
        }
        if (reflecting->enabled()) {
            litReads.push_back(wholeOf(reflecting->reflected(), mrhi_accessSampled));
        }
        if (contact->enabled()) {
            litReads.push_back(wholeOf(contact->lit(), mrhi_accessSampled));
        }
        if (const MirrorSeen* const kPane = mirroring->pane(); kPane != nullptr) {
            litReads.push_back(wholeOf(kPane->picture, mrhi_accessSampled));
        }
        RF_LAP_TRY("declare models.addLitPass", models->addLitPass(litReads));
        // The trails and beams, then the particles, over the models' light,
        // before anything reads it, through the device half the
        // canvas's share.
        const auto kKey = [](mrhiResourceId resource) {
            return render::requestKey(resource.index1, resource.generation);
        };
        particles_gpu::ViewBlock particleView = particleViewOf(*frame, now.block);
        probeAtlas->giveRooms(particleView.light, *frame);
        RAWFRAME_TRY(particles->declare(frame->particles,
                                        particleMaterialsOf(now.materials, frame->textures, *textures, *pipelines),
                                        particleView,
                                        {.picture = kKey(models->scene()),
                                         .exposure = kKey(metering->exposure()),
                                         .depth = kKey(models->depth()),
                                         .sunMap = kKey(shadows->sunMap()),
                                         .uploadBytes = kParticleBytes,
                                         .timed = &open}));
        unfinished = unfinished || particles->waits();
        RAWFRAME_TRY(capturing->declare(models->scene(), open.width, open.height, now.block.exposure[0]));
        RF_LAP_TRY("declare metering.addPasses", metering->addPasses(models->scene()));
        RF_LAP_TRY("declare temporal.addPass", temporal->addPass(models->scene(), models->motion(), models->depth()));
        // The post chain in the order: the temporal slot, the post
        // processes after it, the motion blur, the depth of field, the
        // bloom, the local exposure, then the picture.
        RAWFRAME_TRY_ASSIGN(const mrhiResourceId kSteady,
                            post->addStage(material::Insertion::AfterTemporal,
                                           temporal->shown(models->scene()),
                                           open.width,
                                           open.height,
                                           {},
                                           false));
        RF_LAP_TRY("declare motionBlur.addPasses", motionBlur->addPasses(kSteady, models->motion(), models->depth()));
        RF_LAP_TRY("declare focus.addPasses", focus->addPasses(motionBlur->shown(kSteady), models->depth()));
        now.shown = focus->shown(motionBlur->shown(kSteady));
        RF_LAP_TRY("declare bloom.addPasses", bloom->addPasses(now.shown));
        RF_LAP_TRY("declare local.addPasses", local->addPasses(now.shown));
        RAWFRAME_TRY(addPicture(open, now.shown));
        RF_LAP_TRY("declare overlay.addPasses", overlay->addPasses(models->depth(), resourceOf(open.picture)));
        declared = std::move(now);
        if (together->ahead != nullptr) {
            together->ahead->loads(*frame, meshes, sampled);
        }
        return {};
    }

    /// The picture from the light `shown`: graded, the post
    /// processes before the tonemapper, tonemapped, those after it, FXAA,
    /// and those over the scene's output, each into a picture between
    /// steps but the last, which writes the frame's.
    result::Status addPicture(render::Frame& open, mrhiResourceId shown) {
        const mrhiResourceId kSpread = bloom->enabled() ? bloom->spread() : mrhiResourceId{};
        RAWFRAME_TRY_ASSIGN(const mrhiResourceId kGraded, picture->addGrade(shown, kSpread, local->lifts()));
        RAWFRAME_TRY_ASSIGN(
            const mrhiResourceId kLight,
            post->addStage(material::Insertion::BeforeTonemap, kGraded, open.width, open.height, {}, false));
        const mrhiResourceId kPicture = resourceOf(open.picture);
        const bool kClears = open.clearsPicture();
        const std::size_t kAfter = post->at(material::Insertion::AfterTonemap);
        const std::size_t kOutput = post->at(material::Insertion::SceneOutput);
        const bool kSmoothed = picture->smoothed();
        // The frame's picture for the last step, a picture of its own for
        // another.
        const auto kInto = [&](bool last) -> result::Result<mrhiResourceId> {
            if (last) {
                return kPicture;
            }
            mrhiTextureDef def = mrhiDefaultTextureDef();
            def.format = kPictureFormat;
            def.width = open.width;
            def.height = open.height;
            mrhiResourceId made{};
            if (const mrhiResult kDeclared = mrhiDeclareTexture(native, &def, &made); kDeclared != mrhi_success) {
                return failed("a picture between steps could not be declared", kDeclared);
            }
            return made;
        };
        RAWFRAME_TRY_ASSIGN(const mrhiResourceId kToned, kInto(kAfter == 0 && !kSmoothed && kOutput == 0));
        RF_LAP_TRY("declare picture.addTonemap", picture->addTonemap(kLight, kSpread, local->lifts(), kToned, kClears));
        RAWFRAME_TRY_ASSIGN(mrhiResourceId done,
                            post->addStage(material::Insertion::AfterTonemap,
                                           kToned,
                                           open.width,
                                           open.height,
                                           kSmoothed || kOutput > 0 ? mrhiResourceId{} : kPicture,
                                           kClears));
        if (kSmoothed) {
            RAWFRAME_TRY_ASSIGN(const mrhiResourceId kSmooth, kInto(kOutput == 0));
            RAWFRAME_TRY(picture->addFxaa(done, kSmooth, kClears));
            done = kSmooth;
        }
        RAWFRAME_TRY(
            post->addStage(material::Insertion::SceneOutput, done, open.width, open.height, kPicture, kClears));
        return {};
    }

    /// The post processes over the composed picture: each into a picture
    /// of its own, the first reading the frame's, and the last copied back
    /// into it.
    result::Status declareComposed(render::Frame& open) {
        composing = false;
        if (!declared.has_value() || post->at(material::Insertion::FinalOutput) == 0) {
            return {};
        }
        const mrhiResourceId kPicture = resourceOf(open.picture);
        RAWFRAME_TRY_ASSIGN(
            const mrhiResourceId kLast,
            post->addStage(material::Insertion::FinalOutput, kPicture, open.width, open.height, {}, false));
        RF_LAP_TRY("declare post.addCopy", post->addCopy(kLast, kPicture));
        composing = true;
        return {};
    }

    result::Status recordComposed() {
        if (!composing) {
            return {};
        }
        return post->record(*pipelines, material::Insertion::FinalOutput);
    }

    result::Status record() {
        if (!declared.has_value()) {
            return {};
        }
        const Declared& now = *declared;
        if (const mrhiResult kOutcome = mrhiPass_Begin(native, now.upload); kOutcome != mrhi_success) {
            return failed("the upload pass could not begin", kOutcome);
        }
        RF_LAP_TRY("write now", now.write(native, now.upload));
        RF_LAP_TRY("write picture", picture->write(now.upload));
        RF_LAP_TRY("write overlay", overlay->write(now.upload));
        RF_LAP_TRY("write metering", metering->write(now.upload));
        RF_LAP_TRY("write temporal", temporal->write(now.upload));
        RF_LAP_TRY("write occlusion", occlusion->write(now.upload));
        RF_LAP_TRY("write mirroring", mirroring->write(now.upload));
        RF_LAP_TRY("write reflecting", reflecting->write(now.upload));
        RF_LAP_TRY("write land", land->write(now.upload));
        RF_LAP_TRY("write contact", contact->write(now.upload));
        RF_LAP_TRY("write decalAtlas", decalAtlas->write(now.upload));
        RF_LAP_TRY("write probeAtlas", probeAtlas->write(now.upload));
        RF_LAP_TRY("write places", places->write(now.upload));
        RF_LAP_TRY("write motionBlur", motionBlur->write(now.upload));
        RF_LAP_TRY("write bloom", bloom->write(now.upload));
        RF_LAP_TRY("write local", local->write(now.upload));
        RF_LAP_TRY("write focus", focus->write(now.upload));
        RF_LAP_TRY("write post", post->write(now.upload));
        RF_LAP_TRY("write shadows", shadows->write(now.upload));
        RF_LAP_TRY("write held", held->write(now.upload));
        RF_LAP_TRY("write skinning", skinning->write(now.upload));
        RF_LAP_TRY("write textures", textures->write(render::requestKey(now.upload.index1, now.upload.generation)));
        if (const mrhiResult kOutcome = mrhiPass_End(native, now.upload); kOutcome != mrhi_success) {
            return failed("the upload pass could not end", kOutcome);
        }
        RF_LAP_TRY("record decalAtlas.record", decalAtlas->record(*pipelines));
        RF_LAP_TRY("record probeAtlas.record", probeAtlas->record(*pipelines));
        RF_LAP_TRY("record skyMix.record", skyMix->record(*pipelines));
        RF_LAP_TRY("record places.record", places->record(*pipelines, probeAtlas->blockBytes()));
        RF_LAP_TRY("record land.record", land->record(*pipelines));
        RF_LAP_TRY("record skinning.record", skinning->record(*pipelines, *held));
        RF_LAP_TRY("record clumps.record", clumps->record());
        RF_LAP_TRY("record stood.record", stood->record());
        RF_LAP_TRY("record shadows.record", shadows->record(castingOf(now), now.placed));
        // The scene's table: slots 10 to 17 are each run's textures; 18 and
        // 19 the sky's picture; 20 the reflection probes; 21
        // what the ambient occlusion found, or white; 22 what the
        // screen-space reflections met, or white; 23 what the contact
        // shadows let through, or white; 24 and 25 the decals and
        // their atlas, or white seen as an array where none is drawn;
        // 26 the probes' atlas, or the dark cube seen as an array
        // where none is drawn; 27 the decals' normals' atlas, or
        // white seen as an array where none bends the normals; 28
        // what the opaque models made, which a transmitting model reads,
        // the model passes' own copy where one is drawn, white
        // here; 29 each mesh's color and values.
        const mrhiBinding kPicture = cubeAt(18, now.environment);
        const mrhiBinding kPictureSampler =
            samplerAt(19, pipelines->materialSamplers[samplerOf(material::Filter::Linear, material::Address::Clamp)]);
        std::array<mrhiBinding, kTableSlots> table = {
            mrhiBinding{},
            depthAt(1, shadows->sunMap()),
            samplerAt(2, pipelines->shadowSampler),
            mrhiBinding{},
            mrhiBinding{},
            mrhiBinding{},
            depthAt(6, shadows->lightMap()),
            bufferAt(7, shadows->squares(), shadows->squareBytes()),
            bufferAt(8, metering->exposure(), sizeof(ExposureBlock)),
            mrhiBinding{},
            textureAt(10, {}),
            samplerAt(11, {}),
            textureAt(12, {}),
            samplerAt(13, {}),
            textureAt(14, {}),
            samplerAt(15, {}),
            textureAt(16, {}),
            samplerAt(17, {}),
            kPicture,
            kPictureSampler,
            bufferAt(20, probeAtlas->blocks(), probeAtlas->blockBytes()),
            textureAt(21, occlusion->enabled() ? occlusion->reaching() : resourceOf(textures->resource(0))),
            textureAt(22, reflecting->enabled() ? reflecting->reflected() : resourceOf(textures->resource(0))),
            textureAt(23, contact->enabled() ? contact->lit() : resourceOf(textures->resource(0))),
            bufferAt(24, decalAtlas->blocks(), decalAtlas->blockBytes()),
            arrayAt(25, decalAtlas->drawn() > 0 ? decalAtlas->colors() : resourceOf(textures->resource(0))),
            cubesAt(26,
                    probeAtlas->atlas().index1 != 0 ? probeAtlas->atlas()
                                                    : resourceOf(textures->resource(kNoEnvironment))),
            arrayAt(27, decalAtlas->bent() > 0 ? decalAtlas->normals() : resourceOf(textures->resource(0))),
            textureAt(28, resourceOf(textures->resource(0))),
            bufferAt(kPaintSlot, {}, 0)};
        now.bind(table);
        std::array<mrhiBinding, 4> skyBinding = {bufferAt(0, now.skyResource, sizeof(SkyBlock)),
                                                 bufferAt(1, metering->exposure(), sizeof(ExposureBlock)),
                                                 kPicture,
                                                 kPictureSampler};
        skyBinding[2].slot = 2;
        skyBinding[3].slot = 3;
        // The opaque models, their depth first, the masked cut there;
        // then, lit, the sky where none lies; then the translucent
        // over both. The occlusion, the reflections, and the contact
        // shadows are found between the two.
        const MirrorSeen* const kPane = mirroring->pane();
        const Drawing kDrawing{.pipelines = pipelines.get(),
                               .held = &*held,
                               .skinning = &*skinning,
                               .textures = textures.get(),
                               .instances = now.instances,
                               .placed = &now.placed,
                               .table = table,
                               .pane = kPane != nullptr ? kPane->picture : mrhiResourceId{}};
        // The mirror first, with white wherever only the view has something.
        Drawing mirrored = kDrawing;
        mirrored.pane = {};
        for (const std::uint32_t kSlot : {21U, 22U, 23U}) {
            mirrored.table[kSlot] = textureAt(kSlot, resourceOf(textures->resource(0)));
        }
        RF_LAP_TRY("record mirroring.record", mirroring->record(mirrored, skyBinding));
        RF_LAP_TRY("record models.recordPrepass", models->recordPrepass(kDrawing));
        RF_LAP_TRY("record occlusion.record", occlusion->record(*pipelines, models->solidDepth()));
        RF_LAP_TRY("record contact.record", contact->record(*pipelines));
        RF_LAP_TRY("record models.recordWaterPrepass", models->recordWaterPrepass(kDrawing));
        RF_LAP_TRY("record reflecting.record", reflecting->record(*pipelines));
        RF_LAP_TRY("record models.recordLit", models->recordLit(kDrawing, decalAtlas->drawn() > 0, skyBinding));
        RF_LAP_TRY("record particles.record", particles->record());
        RF_LAP_TRY("record capturing.record", capturing->record(models->scene()));
        RF_LAP_TRY("record metering.record", metering->record(*pipelines, models->scene(), now.width, now.height));
        RF_LAP_TRY("record temporal.record", temporal->record(*pipelines, models->scene(), models->motion()));
        RF_LAP_TRY("record post.record", post->record(*pipelines, material::Insertion::AfterTemporal));
        RF_LAP_TRY("record motionBlur.record", motionBlur->record(*pipelines));
        RF_LAP_TRY("record focus.record", focus->record(*pipelines));
        RF_LAP_TRY("record bloom.record", bloom->record(*pipelines, now.shown));
        RF_LAP_TRY("record local.record", local->record(*pipelines));
        RF_LAP_TRY("record picture.recordGrade", picture->recordGrade(*pipelines));
        RF_LAP_TRY("record post.record", post->record(*pipelines, material::Insertion::BeforeTonemap));
        RF_LAP_TRY("record picture.recordTonemap", picture->recordTonemap(*pipelines));
        RF_LAP_TRY("record post.record", post->record(*pipelines, material::Insertion::AfterTonemap));
        RF_LAP_TRY("record picture.recordFxaa", picture->recordFxaa(*pipelines));
        RF_LAP_TRY("record post.record", post->record(*pipelines, material::Insertion::SceneOutput));
        return overlay->record(*pipelines);
    }

    void ended(bool submitted) noexcept {
        if (!declared.has_value()) {
            held->ended(false, statistics);
            textures->ended(false);
            return;
        }
        unfinished = unfinished || !submitted;
        held->ended(submitted, statistics);
        stood->ended(submitted);
        const std::uint64_t kUploaded = textures->statistics().texturesUploaded;
        const std::uint64_t kBytes = textures->statistics().uploadBytes;
        textures->ended(submitted);
        statistics.texturesUploaded += textures->statistics().texturesUploaded - kUploaded;
        statistics.textureBytes += textures->statistics().uploadBytes - kBytes;
        if (submitted) {
            ++statistics.frames;
            statistics.framesSmoothed += picture->smoothed() ? 1 : 0;
            statistics.framesOverlaid += overlay->enabled() ? 1 : 0;
            statistics.overlayPieces += overlay->drawn();
            statistics.framesGrounded += overlay->grounded() ? 1 : 0;
            statistics.framesOccluded += occlusion->enabled() ? 1 : 0;
            statistics.framesBloomed += bloom->enabled() ? 1 : 0;
            statistics.framesLocallyExposed += local->enabled() ? 1 : 0;
            statistics.framesReflected += reflecting->enabled() ? 1 : 0;
            statistics.framesMirrored += mirroring->enabled() ? 1 : 0;
            statistics.framesMotionBlurred += motionBlur->enabled() ? 1 : 0;
            statistics.framesFocused += focus->enabled() ? 1 : 0;
            statistics.framesContactShadowed += contact->close() ? 1 : 0;
            statistics.framesLandShadowed += land->enabled() && contact->enabled() ? 1 : 0;
            statistics.decalsDrawn += decalAtlas->drawn();
            statistics.framesMultisampled += models->samples() > 1 ? 1 : 0;
            statistics.probesDrawn += probeAtlas->drawn();
            statistics.roomsLitByPlace += places->rooms();
            statistics.postProcessesRun += post->run();
            statistics.postProcessesLeftOut += post->leftOut();
            statistics.emittersDrawn += particles->emittersDrawn();
            statistics.particlesDrawn += particles->particlesDrawn();
            statistics.particlesLeftOut += particles->particlesLeftOut();
            statistics.ribbonsDrawn += particles->ribbonsDrawn();
            if (temporal->enabled()) {
                ++statistics.framesResolved;
                statistics.historyReused += temporal->reused() ? 1 : 0;
            }
            statistics.models += declared->placed.instances.size() * sizeof(float) / kInstanceBytes;
            statistics.clumpDraws += clumps->drawn();
            statistics.clumpsLeftOut += clumps->leftOut();
            statistics.coverGroundsLeftOut += clumps->groundsLeftOut();
            statistics.plantDraws += stood->drawn();
            statistics.plantsLeftOut += stood->leftOut();
            statistics.drawCalls += declared->placed.runs.size() + declared->placed.maskedRuns.size() +
                                    declared->placed.waterRuns.size() + declared->placed.translucentRuns.size() +
                                    mirroring->drawn();
        }
        temporal->ended(submitted);
        decalAtlas->ended(submitted);
        probeAtlas->ended(submitted);
        places->ended(submitted);
        skyMix->ended(submitted);
        land->ended(submitted);
        statistics.landShadowsMade = land->times();
        if (submitted && metering->metered()) {
            ++statistics.framesMetered;
        }
        metering->ended(submitted);
        capturing->ended(submitted);
        declared.reset();
    }

    std::optional<Declared> declared;
};

SceneRenderer::SceneRenderer(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

SceneRenderer::~SceneRenderer() = default;

result::Result<std::unique_ptr<SceneRenderer>> SceneRenderer::create(render::Device& device, RendererLimits limits) {
    return made(device, limits, nullptr);
}

result::Result<std::unique_ptr<SceneRenderer>>
SceneRenderer::create(render::Device& device, const SceneRenderer& sharing, RendererLimits limits) {
    return made(device, limits, &sharing);
}

result::Result<std::unique_ptr<SceneRenderer>>
SceneRenderer::made(render::Device& device, RendererLimits limits, const SceneRenderer* sharing) {
    if (device.native() == nullptr) {
        return refuse(
            result::ErrorClass::FailedPrecondition, SceneGpuError::State, "a scene renderer needs a ready device");
    }
    if (sharing != nullptr && sharing->state_->native != device.native()) {
        return refuse(result::ErrorClass::FailedPrecondition,
                      SceneGpuError::State,
                      "a view shares only what lies on its own device");
    }
    auto state = std::make_unique<State>();
    state->device = &device;
    state->native = device.native();
    state->limits = limits;
    if (sharing != nullptr) {
        state->together = sharing->state_->together;
        state->textures = sharing->state_->textures->sharing();
    } else {
        state->together = std::make_shared<Together>();
        texture::Texture white{.format = texture::Format::Rgba8Srgb};
        white.levels.push_back({.width = 1, .height = 1, .bytes = std::vector<std::byte>(4, std::byte{0xFF})});
        state->together->white = std::make_shared<const texture::Texture>(std::move(white));
        state->together->dark = darkCube();
        state->together->plain = plainTable();
        state->together->meshes =
            std::make_shared<MeshStore>(device.native(), limits.maximumMeshes + limits.meshesAhead, kMostMeshBlocks);
        RAWFRAME_TRY_ASSIGN(
            state->textures,
            render::DeviceTextures::create(
                device, {.maximumTextures = limits.maximumTextures + kOwnTextures, .beside = limits.texturesAhead}));
    }
    state->held.emplace(device.native(), state->together->meshes, limits.maximumMeshes);
    if (sharing != nullptr) {
        state->pipelines = sharing->state_->pipelines;
    } else {
        state->pipelines = std::make_shared<Pipelines>();
        state->pipelines->device = &device;
        state->pipelines->native = device.native();
        RAWFRAME_TRY(state->pipelines->make());
    }
    state->metering.emplace(device.native());
    state->skinning.emplace(device.native());
    RAWFRAME_TRY_ASSIGN(state->clumps, Clumps::create(device));
    RAWFRAME_TRY_ASSIGN(state->stood, Stood::create(device));
    state->temporal.emplace(device.native());
    state->temporal->timeBy(state->timer);
    state->capturing.emplace(device);
    state->occlusion.emplace(device.native());
    state->occlusion->timeBy(state->timer);
    state->mirroring.emplace(device.native());
    state->mirroring->timeBy(state->timer);
    state->reflecting.emplace(device.native());
    state->reflecting->timeBy(state->timer);
    state->contact.emplace(device.native());
    state->contact->timeBy(state->timer);
    state->land.emplace(device.native());
    state->land->timeBy(state->timer);
    state->sampleCounts = 0xFF;
    for (const mrhiFormat kFormat : {kSceneFormat, kMotionFormat, kDepthFormat, kSurfaceFormat, kBentFormat}) {
        state->sampleCounts &= device.sampleCounts(static_cast<std::uint32_t>(kFormat));
    }
    state->shadows.emplace(device.native());
    state->shadows->timeBy(state->timer);
    state->models.emplace(device.native());
    state->models->timeBy(state->timer);
    state->decalAtlas.emplace(device.native());
    RAWFRAME_TRY(state->decalAtlas->make());
    state->skyMix.emplace(device.native());
    state->probeAtlas.emplace(device.native());
    state->places.emplace(device.native());
    RAWFRAME_TRY(state->probeAtlas->make());
    state->motionBlur.emplace(device.native());
    state->focus.emplace(device.native());
    state->bloom.emplace(device.native());
    state->bloom->timeBy(state->timer);
    state->local.emplace(device.native());
    state->local->timeBy(state->timer);
    state->picture.emplace(device.native());
    state->picture->timeBy(state->timer);
    state->post.emplace(device.native());
    // The overlay smoothed by four samples a pixel where the picture's
    // format takes them; its lines smooth their own sides either way.
    state->pipelines->overlaySamples =
        (device.sampleCounts(static_cast<std::uint32_t>(kPictureFormat)) & OverlayPass::kSamples) != 0
            ? OverlayPass::kSamples
            : 1;
    state->overlay.emplace(device.native(), state->pipelines->overlaySamples);
    state->overlay->timeBy(state->timer);
    if (sharing != nullptr) {
        RAWFRAME_TRY_ASSIGN(state->particles, particles_gpu::Particles::create(device, *sharing->state_->particles));
    } else {
        RAWFRAME_TRY_ASSIGN(state->particles, particles_gpu::Particles::create(device, particles_gpu::Target::Light));
    }
    state->composed.state = state.get();
    if (sharing == nullptr) {
        state->ahead.emplace(
            device.native(), state->together->meshes, *state->textures, state->statistics, limits.uploadBytesAhead);
        state->together->ahead = &*state->ahead;
    }
    RAWFRAME_TRY(state->metering->make());
    return std::unique_ptr<SceneRenderer>{new SceneRenderer{std::move(state)}};
}

void SceneRenderer::prepare(const render_scene::SceneFrame* frame,
                            MeshSource meshes,
                            TextureSource textures,
                            std::span<TextureView* const> views) {
    state_->frame = frame;
    state_->meshes = std::move(meshes);
    state_->sampled = std::move(textures);
    state_->views.assign(views.begin(), views.end());
}

void SceneRenderer::expect(std::span<const std::shared_ptr<const mesh::Mesh>> meshes, std::uint64_t textureBytes) {
    state_->together->meshes->expect(meshes);
    // An eighth more, since each begins at an even place.
    state_->device->reserve(textureBytes + (textureBytes / 8));
}

bool SceneRenderer::expect(std::span<const render_scene::SceneMaterial> materials) {
    return state_->pipelines->wantPrograms(materials);
}

render::FrameRecorder& SceneRenderer::ahead() noexcept {
    return *state_->together->ahead;
}

void SceneRenderer::plan(render::UploadBudget& uploads, std::uint32_t height) {
    state_->plan(uploads, height);
}

result::Status SceneRenderer::declare(render::Frame& frame) {
    return state_->declare(frame);
}

result::Status SceneRenderer::record(render::Frame& /*frame*/) {
    return state_->record();
}

void SceneRenderer::ended(bool submitted) noexcept {
    state_->ended(submitted);
}

render::FrameRecorder& SceneRenderer::composed() noexcept {
    return state_->composed;
}

bool SceneRenderer::settled() const {
    return state_->settled();
}

render::Lacking SceneRenderer::lacking() const {
    const std::uint32_t kMissing = state_->missing();
    const bool kWhole = !state_->unfinished && kMissing == 0;
    // Its pipelines alone hold nothing up: some are of what is not in view.
    const std::uint32_t kOpen = state_->device->pipelinesOpen();
    return {.things = kWhole ? 0 : 1 + kMissing + kOpen,
            .come = state_->device->pipelinesCome() + state_->statistics.uploadBytes + state_->statistics.textureBytes,
            .making = kOpen > 0};
}

const RendererStatistics& SceneRenderer::statistics() const noexcept {
    // Another view may have brought or let go of something since this one drew.
    const MeshStore& kMeshes = *state_->together->meshes;
    state_->statistics.meshBytesHeld = kMeshes.bytes();
    state_->statistics.meshBlockBytes = kMeshes.blocks().bytes();
    state_->statistics.meshBlocksLate = kMeshes.blocks().late();
    state_->statistics.slowestMeshBlock = kMeshes.blocks().slowestLate();
    state_->statistics.textureBytesHeld = state_->textures->bytes();
    return state_->statistics;
}

std::optional<MeshesPast> SceneRenderer::meshesPast() noexcept {
    return std::exchange(state_->past, std::nullopt);
}

std::vector<render::RefusedTexture> SceneRenderer::refusedTextures() {
    return state_->textures != nullptr ? state_->textures->refused() : std::vector<render::RefusedTexture>{};
}

std::vector<RefusedProgram> SceneRenderer::refusedPrograms() {
    return state_->pipelines->refusedPrograms();
}

void SceneRenderer::capture() noexcept {
    state_->capturing->ask();
}

result::Result<std::optional<LightCapture>> SceneRenderer::captured() {
    return state_->capturing->taken();
}

PipelineStates SceneRenderer::pipelineStates() const noexcept {
    PipelineStates states;
    for (std::size_t at = 0; at < kEffects; ++at) {
        if (state_->pipelines->frameWanted(static_cast<Effect>(at))) {
            states.effects |= 1U << at;
        }
    }
    states.samples = state_->pipelines->frameWanted(Effect::Multisampled) ? state_->pipelines->samples : 0;
    return states;
}

result::Status SceneRenderer::prewarm(const PipelineStates& states) {
    Pipelines& pipelines = *state_->pipelines;
    for (std::size_t at = 0; at < kEffects; ++at) {
        const auto kEffect = static_cast<Effect>(at);
        if ((states.effects & (1U << at)) == 0) {
            continue;
        }
        // The multisampled passes are asked for at the count the first frame
        // that multisamples chooses: one claimed here from the last run
        // would leave a view asking another count never multisampled.
        if (kEffect == Effect::Multisampled || kEffect == Effect::MultisampledMirror || pipelines.askedFor(kEffect)) {
            continue;
        }
        RAWFRAME_TRY(pipelines.wanted(kEffect).transform([](bool) {}));
        ++state_->statistics.effectsPrewarmed;
    }
    return {};
}

} // namespace rawframe::render_scene_gpu
