#include "asked_meshes.h"
#include "camera.h"
#include "cameras.h"
#include "frame_figures.h"
#include "loading.h"
#include "overlays.h"
#include "pictures.h"
#include "rawframe/composition/composition.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/graph/graph.h"
#include "rawframe/material/material.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/errors.h"
#include "rawframe/render_scene/frames.h"
#include "rawframe/render_scene/game_scene.h"
#include "rawframe/render_scene/registrar.h"
#include "rawframe/render_scene/render_scale.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/view/headset.h"
#include "rawframe/view/players.h"
#include "rawframe/view/preview.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world_kest/client_statics.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_replication/client_worlds.h"
#include "shown_figures.h"
#include "views.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace rawframe::render_scene {

namespace {

constexpr diagnostics::EventIdentity kSceneSummary{"scene", "scene_summary"};
// The particles' apart: with them the summary would pass the 32 fields a
// record carries.
constexpr diagnostics::EventIdentity kParticlesSummary{"scene", "scene_particles_summary"};
constexpr std::string_view kProvided[] = {kSceneFrames.name};
constexpr diagnostics::EventIdentity kMaterialUnread{"scene", "material_unread"};
constexpr diagnostics::EventIdentity kMeshUnread{"scene", "mesh_unread"};
constexpr diagnostics::EventIdentity kMaterialsReloaded{"scene", "materials_reloaded"};
constexpr diagnostics::EventIdentity kRenderScaleChanged{"scene", "render_scale_changed"};
constexpr diagnostics::EventIdentity kEyesSummary{"scene", "scene_eyes_summary"};
constexpr diagnostics::EventIdentity kCastingUnknown{"scene", "scene_casting_unknown"};
constexpr diagnostics::EventIdentity kCoverUnknown{"scene", "scene_cover_unknown"};
constexpr diagnostics::EventIdentity kStandUnknown{"scene", "scene_stand_unknown"};
constexpr diagnostics::EventIdentity kCastersOverLimit{"scene", "scene_casters_over_limit"};
constexpr diagnostics::EventIdentity kCastersSummary{"scene", "scene_casters_summary"};
constexpr diagnostics::EventIdentity kVolumeUnknown{"scene", "scene_light_volume_unknown"};
constexpr diagnostics::EventIdentity kVolumeUncooked{"scene", "scene_light_volume_uncooked"};
constexpr diagnostics::EventIdentity kPlacedSummary{"scene", "scene_placed_summary"};
constexpr diagnostics::EventIdentity kDebugSummary{"scene", "scene_debug_summary"};
constexpr std::size_t kHeadsetEyes = 2;
/// The longest after a frame that the next goes on from it. It is a choice: a
/// covered window or a sleeping computer rests for longer, and no game that
/// anyone plays does.
constexpr execution::MonotonicDuration kLongestKept = execution::MonotonicDuration::fromSeconds(1);
constexpr std::string_view kMaybe[] = {world_replication::kClientWorlds.name,
                                       world_kest::kGameFiles.name,
                                       game_content::kGameContent.name,
                                       view::kPlayerViews.name,
                                       view::kPreviewCamera.name,
                                       world_animation::kPresentedPoses.name,
                                       view::kHeadsetEyes.name,
                                       view::kHeadsetHands.name,
                                       world_kest::kClientStatics.name,
                                       world_kest::kPresentedDrawings.name};

/// Draws one client's mirrored World in 3D each frame through its player's
/// camera, or an editor's World, which has no player, from where the preview
/// looks: the extract stage in `presentation_extract`, the queue stage in
/// `present`. Idle without a game that has models or without clients. The
/// frame it queued is lent to a device's recording
/// (`rawframe.render_scene.frames`).
class SceneParticipant final : public composition::Participant, public SceneFrames {
public:
    result::Status load(composition::ParticipantContext& context) {
        // Its keys are read first, so a scene left idle does not leave them
        // unread.
        world_kest::GameFiles* files = nullptr;
        if (context.has(world_kest::kGameFiles.name)) {
            RAWFRAME_TRY_ASSIGN(files, context.capability(world_kest::kGameFiles));
        }
        const bool kNamed = files != nullptr && files->named();
        RAWFRAME_TRY_ASSIGN(const SceneConfiguration kConfigured,
                            readConfiguration(context.configuration(),
                                              kNamed ? std::span{files->description().settings}
                                                     : std::span<const world_kest::GameSetting>{}));
        const std::optional<std::size_t> client = kConfigured.client;
        width_ = kConfigured.width;
        height_ = kConfigured.height;
        shadows_ = kConfigured.shadows;
        lightShadows_ = kConfigured.lightShadows;
        antiAliasing_ = kConfigured.antiAliasing;
        multisamples_ = kConfigured.multisamples;
        // Whose pictures are kept is drawn the same in every run.
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kReadEvery,
                            context.configuration().unsignedInteger("render.read_every", 60));
        mirrorsRest_ = kReadEvery != 1 && !context.configuration().path("render.capture").has_value() &&
                       !context.configuration().path("render.film").has_value();
        quality_ = kConfigured.quality;
        renderScale_ = RenderScale{kConfigured.renderScalePercent, kConfigured.leastRenderScalePercent};
        debugChannels_ = kConfigured.debugChannels;
        debugLayers_ = kConfigured.debugLayers;
        // What the first player's present systems draw to debug the game.
        if (context.has(world_kest::kPresentedDrawings.name)) {
            RAWFRAME_TRY_ASSIGN(drawings_, context.capability(world_kest::kPresentedDrawings));
        }
        if (!kNamed || !context.has(world_replication::kClientWorlds.name)) {
            return {};
        }
        std::string report;
        auto program = files->compile(files->description().program, {}, &report);
        if (!program.has_value()) {
            return std::unexpected<result::Error>{std::move(program)
                                                      .error()
                                                      .withContext("program", files->description().program)
                                                      .withContext("report", report)};
        }
        const execution::Helpers kHelpers{
            .executor = context.cpuExecutor(), .owner = context.owner(), .scope = &context.scope()};
        // A World before this one may have let them go.
        game_content::GameContent* held = nullptr;
        if (context.has(game_content::kGameContent.name)) {
            RAWFRAME_TRY_ASSIGN(held, context.capability(game_content::kGameContent));
        }
        if (held != nullptr && held->held()) {
            RAWFRAME_TRY(files->readMeshesAgain(held->store(), kHelpers));
        }
        auto game = loadGameScene(*files, **program, kHelpers);
        if (!game.has_value()) {
            // A game without models draws nothing in 3D, and needs nothing
            // drawn.
            if (game.error().domain() == kRenderSceneDomain &&
                game.error().code() == code(RenderSceneError::NoModels)) {
                return {};
            }
            return std::unexpected<result::Error>{std::move(game).error()};
        }
        RAWFRAME_TRY_ASSIGN(clients_, context.capability(world_replication::kClientWorlds));
        client_ = client;
        // The local players' views, told where the host lends them;
        // a scene of a client named by configuration is no player's.
        if (!client.has_value() && context.has(view::kPlayerViews.name)) {
            RAWFRAME_TRY_ASSIGN(views_, context.capability(view::kPlayerViews));
        }
        // A preview's camera, where an authoring client sets one.
        if (!client.has_value() && context.has(view::kPreviewCamera.name)) {
            RAWFRAME_TRY_ASSIGN(preview_, context.capability(view::kPreviewCamera));
        }
        // A headset's eyes, the player's view drawn for each.
        if (!client.has_value() && context.has(view::kHeadsetEyes.name)) {
            RAWFRAME_TRY_ASSIGN(eyes_, context.capability(view::kHeadsetEyes));
        }
        // And its hands, which what the player holds follows.
        if (!client.has_value() && context.has(view::kHeadsetHands.name)) {
            RAWFRAME_TRY_ASSIGN(held_, context.capability(view::kHeadsetHands));
        }
        // What stands still where a client predicts, which holds a camera.
        if (context.has(world_kest::kClientStatics.name)) {
            RAWFRAME_TRY_ASSIGN(statics_, context.capability(world_kest::kClientStatics));
        }
        // The poses its skinned models are drawn in.
        if (context.has(world_animation::kPresentedPoses.name)) {
            RAWFRAME_TRY_ASSIGN(poses_, context.capability(world_animation::kPresentedPoses));
        }
        // Split-screen: the process's local players, each in its
        // region by the game's layout for their count, the first in the
        // first.
        if (const std::size_t kPlayers = clients_->localPlayers(); kPlayers > 1) {
            const auto& kLayouts = files->description().layouts;
            const auto kLayout = std::ranges::find(kLayouts, kPlayers, &world_kest::GameLayout::players);
            if (client.has_value() || kLayout == kLayouts.end()) {
                return std::unexpected<result::Error>{
                    result::fail(result::ErrorClass::InvalidArgument,
                                 composition::kCompositionDomain,
                                 code(composition::CompositionError::BadConfiguration),
                                 "local players are shown by the game's layout for their count, which it must have, "
                                 "and scene.client names none")
                        .error()};
            }
            client_ = 0;
            regions_ = kLayout->regions;
            for (std::size_t other = 1; other < kPlayers; ++other) {
                localPlayers_.push_back(LocalPlayer{.client = other});
            }
            regionFrames_.resize(regions_.size());
        }
        // A constrained aspect, or a render scale, one that
        // may change too: one player's view is placed in the window
        // as a split-screen player's is in its region.
        aspect_ = files->description().aspect;
        if ((aspect_.has_value() || renderScale_.scale() < 1 || renderScale_.follows()) && regions_.empty()) {
            regions_.push_back(world_kest::GameRegion{});
            regionFrames_.resize(1);
        }
        cameras_ = GameCameras(*game);
        textureViews_ = TextureViews(game->view, files->description().renderTextures);
        gameMeshes_ = game->meshes.size();
        // The game's materials from its cooked content, surfaces and post
        // processes.
        std::vector<SceneMaterial> materials;
        std::vector<ScenePostProcessMaterial> postProcesses;
        RAWFRAME_TRY(
            readGameMaterials(context, *files, quality_, programs_, materials, postProcesses, unreadMaterials_));
        gameMaterials_ = materials.size();
        // Followed as its content is: the catalog read in now and
        // what it says each material's revision is.
        if (!files->materials().empty() && context.has(game_content::kGameContent.name)) {
            RAWFRAME_TRY_ASSIGN(game_content::GameContent * content, context.capability(game_content::kGameContent));
            if (content->held()) {
                content_ = content;
                files_ = files;
                catalog_ = content->store().catalog();
                revisions_ = materialRevisions(content->store(), *files);
            }
        }
        RAWFRAME_TRY(
            pictures_.read(context, *files, game->meshes, kConfigured.textureBudgetBytes, materials, postProcesses));
        // The scenes hold them from here on, until a device does.
        files->letMeshesGo();
        if (held != nullptr && held->held() && context.cpuExecutor() != nullptr) {
            askedMeshes_ = AskedMeshes{game_textures::TextureReading{.store = &held->store(),
                                                                     .cpu = context.cpuExecutor(),
                                                                     .owner = context.owner(),
                                                                     .scope = &context.scope(),
                                                                     .clock = &context.clock()},
                                       *files};
        }
        settings_ = SceneSettings{.models = std::move(game->models),
                                  .placements = std::move(game->placements),
                                  .turnings = std::move(game->turnings),
                                  .castings = std::move(game->castings),
                                  .walls = std::move(game->walls),
                                  .crossings = std::move(game->crossings),
                                  .tracking = std::move(game->tracking),
                                  .sun = game->sun,
                                  .sky = game->sky,
                                  .skyLight = game->skyLight,
                                  .skyChange = game->skyChange,
                                  .clearSky = game->clearSky,
                                  .sunDisc = game->sunDisc,
                                  .sunShadows = game->sunShadows,
                                  .stars = game->stars,
                                  .clouds = game->clouds,
                                  .fog = game->fog,
                                  .wind = game->wind,
                                  .mirror = game->mirror,
                                  .mirrorsRest = mirrorsRest_,
                                  .windSources = std::move(game->windSources),
                                  .points = std::move(game->points),
                                  .spots = std::move(game->spots),
                                  .probes = std::move(game->probes),
                                  .comings = std::move(game->comings),
                                  .decals = std::move(game->decals),
                                  .emitters = std::move(game->emitters),
                                  .trails = std::move(game->trails),
                                  .beams = std::move(game->beams),
                                  .effects = std::move(game->effects),
                                  .documents = std::move(game->documents),
                                  .covers = std::move(game->covers),
                                  .coverDocuments = std::move(game->coverDocuments),
                                  .splines = std::move(game->splines),
                                  .splinePoints = std::move(game->splinePoints),
                                  .stands = std::move(game->stands),
                                  .standDocuments = std::move(game->standDocuments),
                                  .volumes = std::move(game->volumes),
                                  .volumeDocuments = std::move(game->volumeDocuments),
                                  .meshes = std::move(game->meshes),
                                  .materials = std::move(materials),
                                  .postProcesses = std::move(postProcesses),
                                  .shadows = shadows_,
                                  .lightShadows = lightShadows_,
                                  .antiAliasing = antiAliasing_,
                                  .multisamples = multisamples_};
        settings_.helpers = {.executor = context.cpuExecutor(), .owner = context.owner(), .scope = &context.scope()};
        // The local players' views share what one draws of particles: they
        // are simulated and uploaded in the same frame.
        settings_.limits.particles.maximumParticles /= static_cast<std::uint32_t>(localPlayers_.size() + 1);
        settings_.limits.particles.maximumCoverCells /= localPlayers_.size() + 1;
        // And their draws with every view one frame may hold, a headset's eyes
        // and a mirror's in each of them too, whether it is drawn or not: a
        // view's order never hangs on another's.
        settings_.limits.particles.maximumDraws /=
            (localPlayers_.size() + (preview_ != nullptr ? view::kMostPreviewViews : 1) +
             (eyes_ != nullptr ? kHeadsetEyes : 0)) *
            (game->mirror.has_value() ? 2 : 1);
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        context_ = &context;
        for (const auto& [kPath, kReason] : unreadMaterials_) {
            emitter_.log(diagnostics::Severity::Warning,
                         kMaterialUnread,
                         "a material could not be read: its models are drawn with none",
                         {diagnostics::field("material", kPath), diagnostics::field("reason", kReason)});
        }
        pictures_.start(emitter_);
        return {};
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (clients_ == nullptr) {
            return;
        }
        if (phase == composition::HostPhase::PresentationExtract) {
            // Who looks through a preview moves it in other phases.
            context_->keepInRow(preview_ != nullptr && preview_->looking().has_value());
            const std::uint32_t kLost = lost_ ? lost_() : 0;
            if (kLost > 1) {
                notTaken_ += queued_ != nullptr ? 1 : 0;
                beginAnew();
            } else if (!taken_ || kLost > 0) {
                textureViews_.undrawn();
                notTaken_ += queued_ != nullptr ? 1 : 0;
                undrawn();
            }
            taken_ = false;
            queued_ = nullptr;
            textureViews_.forget();
            for (RegionFrame& each : regionFrames_) {
                each.frame = nullptr;
            }
            eyeFrames_.clear();
            ++tick_;
            pictures_.update(tick_);
            takeMeshes();
            followMaterials();
            if (standing_ && scene_ != nullptr) {
                extracted_ = true;
            } else {
                extract(frame.now);
            }
            if (extracted_) {
                layOut();
            }
            tellViews();
        } else if (phase == composition::HostPhase::Present && extracted_) {
            extracted_ = false;
            if (resting_ && resting_(frame)) {
                return;
            }
            // What it kept of the last frame shows another time by now.
            if (presented_.has_value() && frame.now - *presented_ > kLongestKept) {
                textureViews_.rested();
                eachScene(&Scene::rested);
            }
            if (splits_ > 0) {
                presentSplits(frame.now);
            } else if (!regions_.empty()) {
                presentPlayers(frame.now);
            }
            // The seconds since the frame before, on the Host's timeline:
            // nought for the first.
            camera_.elapsed =
                presented_.has_value() ? static_cast<float>((frame.now - *presented_).nanoseconds) / 1e9F : 0.0F;
            presented_ = frame.now;
            textureViews_.present(frame.now, pictures_);
            const SceneFrame& kFrame = scene_->queue(camera_);
            pictures_.askAll(kFrame);
            queued_ = &kFrame;
            // What it drew, for the editor whose preview this is.
            if (preview_ != nullptr) {
                describeFrame(kFrame, figures_, steps_);
                preview_->described(figures_, steps_);
            }
            if (!regionFrames_.empty() && regionFrames_[0].width != 0) {
                regionFrames_[0].frame = &kFrame;
            }
            presentEyes();
            ++frames_;
            drawn_ += kFrame.drawn;
            placed_ += kFrame.placed;
            tracked_ += kFrame.tracked;
            culled_ += kFrame.culled;
            hidden_ += kFrame.hidden;
            malformed_ += kFrame.malformed;
            unknownMeshes_ += kFrame.unknownMeshes;
            unknownMaterials_ += kFrame.unknownMaterials;
            if (kFrame.unknownCasting.has_value() && !castingUnknown_) {
                castingUnknown_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kCastingUnknown,
                             "an entity's models cast shadows of a kind there is not, and are not drawn",
                             {diagnostics::field("entity", std::uint64_t{kFrame.unknownCasting->first.slot}),
                              diagnostics::field("mesh", graph::nodeIdText(kFrame.unknownCasting->second))});
            }
            if (kFrame.unknownVolumes != 0 && !volumeUnknown_) {
                volumeUnknown_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kVolumeUnknown,
                             "an entity shows a light volume the game has no `volume` line for",
                             {diagnostics::field("entities", static_cast<std::uint64_t>(kFrame.unknownVolumes))});
            }
            if (kFrame.uncookedVolumes != 0 && !volumeUncooked_) {
                volumeUncooked_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kVolumeUncooked,
                             "a light volume lights nothing until the game is cooked",
                             {diagnostics::field("entities", static_cast<std::uint64_t>(kFrame.uncookedVolumes))});
            }
            if (kFrame.unknownStands != 0 && !standUnknown_) {
                standUnknown_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kStandUnknown,
                             "an entity shows a stand the game has no `stand` line for",
                             {diagnostics::field("entities", static_cast<std::uint64_t>(kFrame.unknownStands))});
            }
            if (kFrame.unknownCovers != 0 && !coverUnknown_) {
                coverUnknown_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kCoverUnknown,
                             "an entity shows a cover the game has no `cover` line for",
                             {diagnostics::field("entities", static_cast<std::uint64_t>(kFrame.unknownCovers))});
            }
            const std::size_t kUncast = kFrame.shadows.overLimit + kFrame.lightShadows.overLimit;
            if (kUncast != 0 && !castersOverLimit_) {
                castersOverLimit_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kCastersOverLimit,
                             "more casts shadows than a frame draws; the rest casts none",
                             {diagnostics::field("leftOut", static_cast<std::uint64_t>(kUncast)),
                              diagnostics::field("limit", static_cast<std::uint64_t>(settings_.limits.maximumModels))});
            }
            mostSunCasters_ = std::max(mostSunCasters_, kFrame.shadows.casters.size());
            mostLampCasters_ = std::max(mostLampCasters_, kFrame.lightShadows.casters.size());
            castersLeftOut_ += kUncast;
            overLimit_ += kFrame.overLimit;
            mostDraws_ = std::max(mostDraws_, kFrame.draws.size());
            lightsLit_ += kFrame.lights3d.size();
            lightsCulled_ += kFrame.lightsCulled;
            lightsOverLimit_ += kFrame.lightsOverLimit;
            clusterOverflow_ += kFrame.clusterOverflow;
            shadowSquares_ += kFrame.lightShadows.slots.size();
            shadowsEvicted_ += kFrame.lightShadows.evicted;
            decalsDrawn_ += kFrame.decals.size();
            decalsCulled_ += kFrame.decalsCulled + kFrame.decalsOverLimit;
            particles_.add(kFrame.particles, emitter_);
        }
    }

    void stop() noexcept override {
        extracted_ = false;
        tellViews();
        if (clients_ == nullptr) {
            return;
        }
        std::vector<diagnostics::Field> fields = {
            diagnostics::field("frames", frames_),
            diagnostics::field("framesViewed", viewed_),
            diagnostics::field("viewWidth", width_),
            diagnostics::field("viewHeight", height_),
            diagnostics::field("modelsDrawn", drawn_),
            diagnostics::field("culled", culled_),
            diagnostics::field("hidden", hidden_),
            diagnostics::field("malformed", malformed_),
            diagnostics::field("unknownMeshes", unknownMeshes_),
            diagnostics::field("overLimit", overLimit_),
            diagnostics::field("mostDraws", static_cast<std::uint64_t>(mostDraws_)),
            diagnostics::field("gameMeshes", static_cast<std::uint64_t>(gameMeshes_)),
            diagnostics::field("gameMaterials", static_cast<std::uint64_t>(gameMaterials_)),
            diagnostics::field("unknownMaterials", unknownMaterials_),
            diagnostics::field("materialTextures", pictures_.sampled()),
            diagnostics::field("texturesReady", pictures_.texturesReady()),
            diagnostics::field("pictures", pictures_.picturesRead()),
            diagnostics::field("picturesReady", pictures_.picturesReady()),
            diagnostics::field("lightsLit", lightsLit_),
            diagnostics::field("lightsCulled", lightsCulled_),
            diagnostics::field("lightsOverLimit", lightsOverLimit_),
            diagnostics::field("clusterOverflow", clusterOverflow_),
            diagnostics::field("shadowSquares", shadowSquares_),
            diagnostics::field("shadowsEvicted", shadowsEvicted_),
            diagnostics::field("decalsDrawn", decalsDrawn_),
            diagnostics::field("decalsCulled", decalsCulled_),
            diagnostics::field("players", static_cast<std::uint64_t>(localPlayers_.size() + 1)),
            diagnostics::field("playerFrames", playerFrames_),
            diagnostics::field("framesPreviewed", previewed_),
            diagnostics::field("marksShown", marksDrawn_),
            diagnostics::field("marksLit", marksLit_),
            // Where the player's view last looked, about +Y.
            diagnostics::field("yaw", camera_.yaw)};
        emitter_.log(diagnostics::Severity::Info, kSceneSummary, "what one client's scene drew", fields);
        emitter_.log(diagnostics::Severity::Info,
                     kCastersSummary,
                     "what cast shadows in one client's scene",
                     {diagnostics::field("mostSunCasters", static_cast<std::uint64_t>(mostSunCasters_)),
                      diagnostics::field("mostLampCasters", static_cast<std::uint64_t>(mostLampCasters_)),
                      diagnostics::field("leftOut", castersLeftOut_),
                      diagnostics::field("limit", static_cast<std::uint64_t>(settings_.limits.maximumModels))});
        if (eyeFramesQueued_ != 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kEyesSummary,
                         "what one client's scene queued for a headset's eyes",
                         {diagnostics::field("eyes", static_cast<std::uint64_t>(eyeScenes_.size())),
                          diagnostics::field("eyeFrames", eyeFramesQueued_),
                          diagnostics::field("width", eyeWidth_),
                          diagnostics::field("height", eyeHeight_)});
        }
        // Apart from the scene's summary, which holds as many fields as a
        // record may.
        const std::uint64_t kHidden = scene_ != nullptr ? scene_->modelsHidden() : 0;
        if (placed_ != 0 || tracked_ != 0 || kHidden != 0 || splitFrames_ != 0 || overlayLines_ != 0 ||
            pathsDrawn_ != 0 || outlinesDrawn_ != 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kPlacedSummary,
                         "what one client's scene drew where it was placed, where a headset's hand was, and what "
                         "an editor's preview left out, split its window to show, drew of a scene's splines, or "
                         "outlined of what its authors chose",
                         {diagnostics::field("modelsPlaced", placed_),
                          diagnostics::field("modelsTracked", tracked_),
                          diagnostics::field("modelsHidden", kHidden),
                          diagnostics::field("splitFrames", splitFrames_),
                          diagnostics::field("overlayLines", overlayLines_),
                          diagnostics::field("pathsShown", pathsDrawn_),
                          diagnostics::field("outlinesShown", outlinesDrawn_)});
        }
        if (debugLines_ != 0 || debugLeftOut_ != 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kDebugSummary,
                         "what one client's scene drew of what the game's present systems drew to debug it",
                         {diagnostics::field("lines", debugLines_),
                          diagnostics::field("shapesLeftOut", debugLeftOut_),
                          diagnostics::field("shapesRefused", drawings_ != nullptr ? drawings_->leftOut : 0)});
        }
        textureViews_.summarize(emitter_);
        const auto kParticles = particles_.fields();
        std::vector<diagnostics::Field> particled(kParticles.begin(), kParticles.end());
        // The iterations whose frames a device did not take, whose spawns
        // the next owed.
        particled.push_back(diagnostics::field("framesNotTaken", notTaken_));
        emitter_.log(
            diagnostics::Severity::Info, kParticlesSummary, "what one client's scene's emitters drew", particled);
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kSceneFrames.name) {
            return composition::provideAs<SceneFrames>(*this);
        }
        return {};
    }

    const SceneFrame* queued() const noexcept override {
        return queued_;
    }

    bool idle() const noexcept override {
        return clients_ == nullptr || gone_;
    }

    bool seen() const noexcept override {
        return seen_;
    }

    world_replication::Joining joining() const noexcept override {
        return joining_;
    }

    std::span<const TextureFrame> textureFrames() const noexcept override {
        return textureViews_.frames();
    }

    std::span<const RegionFrame> regionFrames() const noexcept override {
        return regionFrames_;
    }

    std::span<const EyeFrame> eyeFrames() const noexcept override {
        return eyeFrames_;
    }

    void missed(std::uint64_t id) noexcept override {
        textureViews_.missed(id);
    }

    void restsWhen(std::function<bool(const composition::HostFrame&)> resting) override {
        resting_ = std::move(resting);
    }

    void lostWhen(std::function<std::uint32_t()> lost) override {
        lost_ = std::move(lost);
    }

    void taken() noexcept override {
        taken_ = true;
    }

    float renderScale() const noexcept override {
        return renderScale_.scale();
    }

    void paced(execution::MonotonicDuration atLeast,
               execution::MonotonicDuration atMost,
               execution::MonotonicDuration budget) noexcept override {
        const std::uint32_t kWas = renderScale_.percent();
        if (renderScale_.paced(atLeast, atMost, budget)) {
            emitter_.log(diagnostics::Severity::Info,
                         kRenderScaleChanged,
                         "a local player's view is drawn at another render scale",
                         {diagnostics::field("from", static_cast<std::uint64_t>(kWas)),
                          diagnostics::field("to", static_cast<std::uint64_t>(renderScale_.percent())),
                          diagnostics::field("tookAtLeastMicroseconds", atLeast.nanoseconds / 1000),
                          diagnostics::field("budgetMicroseconds", budget.nanoseconds / 1000)});
        }
    }

    std::array<std::uint8_t, 3> bars() const noexcept override {
        // Placed among an editor's panels, cleared to what lies under them.
        if (preview_ != nullptr && preview_->placed().has_value()) {
            return preview_->around();
        }
        return aspect_.has_value() ? aspect_->bars : std::array<std::uint8_t, 3>{};
    }

    std::uint32_t width() const noexcept override {
        return width_;
    }

    std::uint32_t height() const noexcept override {
        return height_;
    }

    void resize(std::uint32_t width, std::uint32_t height) noexcept override {
        if (width == 0 || height == 0) {
            return;
        }
        width_ = width;
        height_ = height;
    }

    const SceneFrame* queueFrom(const SceneCamera& camera) noexcept override {
        if (scene_ == nullptr) {
            return nullptr;
        }
        queued_ = &scene_->queue(camera);
        // What only this camera sees is asked for too.
        pictures_.askAll(*queued_);
        return queued_;
    }

    void hold(bool holds) noexcept override {
        standing_ = holds;
    }

    std::optional<std::uint64_t> reading() const noexcept override {
        return pictures_.reading();
    }

    std::span<const LightInstance> lamps() const noexcept override {
        return scene_ != nullptr ? scene_->extractedLights() : std::span<const LightInstance>{};
    }

    std::span<const ProbeInstance> probes() const noexcept override {
        return scene_ != nullptr ? scene_->extractedProbes() : std::span<const ProbeInstance>{};
    }

    std::shared_ptr<const mesh::Mesh> mesh(std::uint64_t id) const override {
        return scene_ != nullptr ? scene_->mesh(id) : nullptr;
    }
    std::uint64_t textureBytes() const noexcept override {
        return clients_ != nullptr ? pictures_.bytes() : 0;
    }

    std::optional<mesh::Extent> extent(std::uint64_t id) const override {
        return scene_ != nullptr ? scene_->extent(id) : std::nullopt;
    }
    std::vector<mesh::Extent> extents() const override {
        return scene_ != nullptr ? scene_->extents() : std::vector<mesh::Extent>{};
    }
    void sent(std::uint64_t id) noexcept override {
        if (scene_ != nullptr) {
            scene_->letGo(id);
        }
    }
    void needs(std::uint64_t id) override {
        if (scene_ != nullptr && scene_->lacks(id)) {
            askedMeshes_.ask(id);
        }
    }

    std::shared_ptr<const texture::Texture> texture(std::uint64_t id) const override {
        auto picture = pictures_.texture(id, tick_);
        return picture != nullptr || scene_ == nullptr ? picture : scene_->texture(id);
    }

private:
    /// The client's World copied out, and the eye moved to its player,
    /// through the player's camera if it has one.
    void extract(execution::MonotonicInstant now) noexcept {
        const std::size_t kClient = client_.value_or(clients_->playerClient().value_or(0));
        const world_replication::ClientView kView = clients_->client(kClient);
        gone_ = kView.gone;
        joining_ = joiningWait_.at(*clients_, kClient, localPlayers_.size() + 1, now);
        if (kView.world == nullptr) {
            return;
        }
        if (scene_ == nullptr) {
            auto made = Scene::create(kView.world->registry(), settings_);
            if (!made.has_value()) {
                clients_ = nullptr;
                return;
            }
            scene_ = std::move(*made);
            scene_->show(lines_);
        }
        // The camera first: a headset's hands are placed in the World by
        // it before the models that follow them are extracted.
        const bool kOwned = !kView.owned.isNull() && kView.world->alive(kView.owned);
        if (kOwned && cameras_.read(*kView.world, kView.owned, camera_)) {
            ++viewed_;
        }
        if (kOwned) {
            cameras_.clear(*kView.world, kView.owned, stills(), clearing_, now, camera_);
        }
        // A World with no player, an editor's, is seen only from where the
        // preview looks; a played one once its player is there.
        const bool kNoPlayer = kView.owned.isNull() && !clients_->playerClient().has_value();
        const bool kSeen = kOwned || (kNoPlayer && preview_ != nullptr && preview_->looking().has_value());
        seen_ = kSeen;
        // Seen from where the preview looks, exposed as the player's camera
        // says.
        // Lit, but where the preview draws otherwise while it looks.
        camera_.mode = view::ViewMode::Lit;
        if (kSeen && preview_ != nullptr && preview_->looking().has_value()) {
            const view::Perspective& kLook = *preview_->looking();
            camera_.eye = kLook.eye;
            camera_.yaw = kLook.yaw;
            camera_.pitch = kLook.pitch;
            camera_.orientation.reset();
            camera_.fovY = kLook.fovY;
            camera_.mode = preview_->mode();
            ++previewed_;
        }
        HandsInWorld hands;
        if (kOwned && held_ != nullptr) {
            for (std::size_t side = 0; side < hands.size(); ++side) {
                if (const auto& kHand = held_->hands()[side]; kHand.has_value()) {
                    hands[side] = inPlaySpace(camera_, kHand->position);
                }
            }
        }
        shown_ = kView.seconds.value_or(0);
        stands_ = !kView.seconds.has_value() || (preview_ != nullptr && preview_->edited());
        scene_->shownAt(shown_, stands_);
        // Without the layers an editor's preview hides.
        scene_->hideLayers(preview_ != nullptr ? preview_->hidden() : std::vector<std::uint32_t>{});
        scene_->hold(preview_ != nullptr ? preview_->held() : std::nullopt);
        scene_->extract(*kView.world, posesOf(*kView.world, walking_, shown_), &hands);
        // The gusts are carried by the World's own time, once for all its
        // views.
        const bool kEdited = preview_ != nullptr && preview_->edited();
        wind_ = carried_.at(scene_->extractedWind(), shown_, kEdited);
        wind_.moved = moved_.at(scene_->extractedSources(), shown_, kEdited);
        scene_->blow(wind_);
        cloudsWent_ = carriedClouds_.at(scene_->extractedClouds(), shown_, preview_ != nullptr && preview_->edited());
        scene_->carryClouds(cloudsWent_);
        extracted_ = true;
        extractSplits(*kView.world, kSeen);
        extractEyes(*kView.world, hands);
        // The others go on while the first one is in no World.
        extractPlayers(now);
        if (!kSeen) {
            return;
        }
        // What the preview marks, as its tool's gizmo over the picture.
        bool linesChanged = false;
        if (preview_ != nullptr && preview_->marks() != marksShown_) {
            marksShown_ = preview_->marks();
            const std::optional<view::GizmoMark>& kMarked = preview_->marked();
            if (kMarked.has_value()) {
                ++marksDrawn_;
                marksLit_ += preview_->lit() != view::GizmoPart::None ? 1 : 0;
            }
            scene_->showGizmo(kMarked, preview_->lit());
            for (const std::unique_ptr<Scene>& kEye : eyeScenes_) {
                kEye->showGizmo(kMarked, preview_->lit());
            }
        }
        // The paths the previewed scene's splines make, a cyan line through
        // each, behind what is nearer, as many pieces as the scene's lines
        // hold.
        if (preview_ != nullptr && preview_->pathsShown() != pathsSeen_) {
            pathsSeen_ = preview_->pathsShown();
            pathLines_.clear();
            pathsDrawn_ = 0;
            for (const std::vector<std::array<double, 3>>& kPath : preview_->paths()) {
                for (std::size_t at = 1; at < kPath.size() && pathLines_.size() < kMostSceneLines; ++at) {
                    pathLines_.push_back(SceneLine{.from = kPath[at - 1],
                                                   .to = kPath[at],
                                                   .color = {0.2F, 0.85F, 1, 1},
                                                   .width = 1.0F / 200,
                                                   .ofView = true});
                }
                pathsDrawn_ += kPath.size() > 1 ? 1 : 0;
            }
            linesChanged = true;
        }
        // What each author has chosen, a box about each in their color,
        // over what is nearer, as many as the scene's lines leave room for.
        if (preview_ != nullptr && preview_->outlinesShown() != outlinesSeen_) {
            outlinesSeen_ = preview_->outlinesShown();
            outlineLines_.clear();
            for (const view::Outline& kOutline : preview_->outlines()) {
                for (const std::array<double, 6>& kBox : kOutline.boxes) {
                    if (pathLines_.size() + outlineLines_.size() + 12 > kMostSceneLines) {
                        break;
                    }
                    addOutlineLines(kBox, kOutline.color, outlineLines_);
                    ++outlinesDrawn_;
                }
            }
            linesChanged = true;
        }
        // And what the preview draws over its scene, kind by kind, each
        // frame, or else the debug layers the running game turned on.
        const std::uint8_t kOverlays =
            preview_ != nullptr && preview_->looking().has_value() ? preview_->overlays() : debugLayers_;
        // An editor's view sees a sky with no picture as a clear day's.
        scene_->gradeSky(preview_ != nullptr && preview_->looking().has_value());
        // The ground's grid, drawn over the picture where it is asked for.
        const bool kGround = (kOverlays & static_cast<std::uint8_t>(view::Overlay::Grid)) != 0;
        scene_->showGround(kGround);
        for (const std::unique_ptr<Scene>& kEye : eyeScenes_) {
            kEye->showGround(kGround);
        }
        // And what the game's present systems drew, as it changes.
        const bool kDrawn = drawings_ != nullptr && drawings_->revision != drawnRevision_;
        if (linesChanged || kOverlays != 0 || overlaid_ || kDrawn) {
            lines_ = pathLines_;
            lines_.insert(lines_.end(), outlineLines_.begin(), outlineLines_.end());
            if (kOverlays != 0) {
                addOverlays(*kView.world, kOverlays);
            }
            if (drawings_ != nullptr) {
                drawnRevision_ = drawings_->revision;
                const std::size_t kBefore = lines_.size();
                debugLeftOut_ += addDebugLines(*drawings_, debugChannels_, lines_);
                debugLines_ += lines_.size() - kBefore;
            }
            overlaid_ = kOverlays != 0;
            scene_->show(lines_);
        }
        textureViews_.extract(*kView.world,
                              settings_,
                              shown_,
                              stands_,
                              wind_,
                              cloudsWent_,
                              posesOf(*kView.world, walking_, shown_),
                              cameras_,
                              emitter_);
    }

    /// What was taken for shown was not: every scene goes on as after a cut.
    void beginAnew() noexcept {
        textureViews_.beginAnew();
        eachScene(&Scene::beginAnew);
    }

    /// Tells every scene that draws the window or the headset.
    void eachScene(void (Scene::*tell)() noexcept) noexcept {
        if (scene_ != nullptr) {
            (scene_.get()->*tell)();
        }
        for (const auto* scenes : {&eyeScenes_, &splitScenes_}) {
            for (const std::unique_ptr<Scene>& kEach : *scenes) {
                (kEach.get()->*tell)();
            }
        }
        for (const LocalPlayer& kEach : localPlayers_) {
            if (kEach.scene != nullptr) {
                (kEach.scene.get()->*tell)();
            }
        }
    }

    /// The device drew none of the frames queued last: each scene that queued
    /// one learns it.
    void undrawn() noexcept {
        if (queued_ != nullptr) {
            scene_->undrawn();
        }
        for (std::size_t at = 0; at < eyeFrames_.size(); ++at) {
            eyeScenes_[at]->undrawn();
        }
        // The first region shows the scene's own frame.
        for (std::size_t at = 1; at < regionFrames_.size(); ++at) {
            if (regionFrames_[at].frame != nullptr) {
                (splits_ > 0 ? splitScenes_[at - 1] : localPlayers_[at - 1].scene)->undrawn();
            }
        }
    }

    /// The first player's World extracted again into each headset eye's
    /// scene, each eye keeping its own frames' history.
    void extractEyes(world::World& world, const HandsInWorld& hands) {
        eyesSeen_ = eyes_ != nullptr ? eyes_->eyes().size() : 0;
        for (std::size_t at = 0; at < eyesSeen_; ++at) {
            if (at == eyeScenes_.size()) {
                auto made = Scene::create(world.registry(), settings_);
                if (!made.has_value()) {
                    eyesSeen_ = at;
                    return;
                }
                eyeScenes_.push_back(std::move(*made));
                eyeScenes_.back()->show(lines_);
                if (preview_ != nullptr) {
                    eyeScenes_.back()->showGizmo(preview_->marked(), preview_->lit());
                }
            }
            eyeScenes_[at]->shownAt(shown_, stands_);
            eyeScenes_[at]->blow(wind_);
            eyeScenes_[at]->carryClouds(cloudsWent_);
            eyeScenes_[at]->extract(world, posesOf(world, walking_, shown_), &hands);
        }
    }

    /// Each eye's frame queued, as `eyeViewOf` sees it from the
    /// first player's camera.
    void presentEyes() {
        if (eyes_ == nullptr || eyes_->eyes().size() != eyesSeen_) {
            return;
        }
        std::array<double, 3> head{};
        for (const view::HeadsetEye& kEye : eyes_->eyes()) {
            const std::array<double, 3> kPlace = inPlaySpace(camera_, kEye.position);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                head.at(axis) += kPlace.at(axis) / static_cast<double>(eyesSeen_);
            }
        }
        std::vector<SceneCamera> cameras;
        for (const view::HeadsetEye& kEye : eyes_->eyes()) {
            const std::optional<EyeView> kView = eyeViewOf(camera_, kEye);
            if (!kView.has_value()) {
                eyeFrames_.clear();
                return;
            }
            cameras.push_back(kView->camera);
            cameras.back().head = head;
            eyeFrames_.push_back(EyeFrame{.width = kView->width, .height = kView->height, .viewport = kView->viewport});
        }
        for (std::size_t at = 0; at < cameras.size(); ++at) {
            const SceneFrame& kFrame = eyeScenes_[at]->queueEye(
                cameras[at], {.cameras = cameras, .first = at > 0 ? eyeScenes_.front().get() : nullptr});
            pictures_.askAll(kFrame);
            eyeFrames_[at].frame = &kFrame;
            ++eyeFramesQueued_;
            eyeWidth_ = eyeFrames_[at].width;
            eyeHeight_ = eyeFrames_[at].height;
        }
    }

    /// What stands still, as a client's prediction has it; null for none.
    [[nodiscard]] const physics3d::StaticGeometrySource* stills() const noexcept {
        return statics_ != nullptr ? statics_->source().geometry : nullptr;
    }

    /// The other local players' Worlds, each extracted into its own
    /// scene and its camera read from its player.
    void extractPlayers(execution::MonotonicInstant now) {
        for (LocalPlayer& each : localPlayers_) {
            each.extracted = false;
            each.seen = false;
            const world_replication::ClientView kView = clients_->client(each.client);
            if (kView.world == nullptr) {
                continue;
            }
            if (each.scene == nullptr) {
                auto made = Scene::create(kView.world->registry(), settings_);
                if (!made.has_value()) {
                    continue;
                }
                each.scene = std::move(*made);
            }
            each.scene->shownAt(kView.seconds.value_or(0), !kView.seconds.has_value());
            each.scene->blow(wind_);
            each.scene->carryClouds(cloudsWent_);
            each.scene->extract(*kView.world, posesOf(*kView.world, each.figures, kView.seconds.value_or(0)));
            if (!kView.owned.isNull() && kView.world->alive(kView.owned)) {
                static_cast<void>(cameras_.read(*kView.world, kView.owned, each.camera));
                each.seen = true;
                cameras_.clear(*kView.world, kView.owned, stills(), each.clearing, now, each.camera);
            }
            each.extracted = true;
        }
    }

    /// The overlays' lines after the mark's.
    void addOverlays(world::World& world, std::uint8_t overlays) {
        const std::size_t kBefore = lines_.size();
        drawOverlays(world, overlays, scene_->extractedLights(), bodies_, lines_);
        overlayLines_ += lines_.size() - kBefore;
    }

    /// A split preview's other looks, each extracted into a scene
    /// of its own and seen as the preview's look is but from where it
    /// looks; none while the preview is not split.
    void extractSplits(world::World& world, bool seen) {
        const bool kSplit = seen && preview_ != nullptr && preview_->looking().has_value();
        splits_ = kSplit ? preview_->others().size() : 0;
        for (std::size_t at = 0; at < splits_; ++at) {
            if (at == splitScenes_.size()) {
                auto made = Scene::create(world.registry(), settings_);
                if (!made.has_value()) {
                    splits_ = at;
                    return;
                }
                splitScenes_.push_back(std::move(*made));
                splitCameras_.emplace_back();
            }
            splitScenes_[at]->shownAt(shown_, stands_);
            splitScenes_[at]->blow(wind_);
            splitScenes_[at]->carryClouds(cloudsWent_);
            splitScenes_[at]->hideLayers(preview_->hidden());
            splitScenes_[at]->hold(preview_->held());
            splitScenes_[at]->extract(world, posesOf(world, walking_, shown_));
            const view::Perspective& kOther = preview_->others()[at];
            SceneCamera& camera = splitCameras_[at];
            camera = camera_;
            camera.eye = kOther.eye;
            camera.yaw = kOther.yaw;
            camera.pitch = kOther.pitch;
            camera.orientation.reset();
            camera.fovY = kOther.fovY;
        }
    }

    /// `region` of the area the scene is drawn in, in the frame's pixels: the
    /// part of the frame an editor placed its preview in, or all of it.
    /// At least a pixel each way.
    [[nodiscard]] RegionFrame within(const view::Region& region) const noexcept {
        const view::Region kArea =
            preview_ != nullptr && preview_->placed().has_value() ? *preview_->placed() : view::Region{};
        const auto kWidth = static_cast<float>(width_);
        const auto kHeight = static_cast<float>(height_);
        const float kLeft = (kArea.left + (region.left * kArea.width)) * kWidth;
        const float kTop = (kArea.top + (region.top * kArea.height)) * kHeight;
        const auto kPixels = [](float value) {
            return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0F, 16384.0F)));
        };
        return RegionFrame{.x = kPixels(kLeft),
                           .y = kPixels(kTop),
                           .width = std::max(1U, kPixels(region.width * kArea.width * kWidth)),
                           .height = std::max(1U, kPixels(region.height * kArea.height * kHeight))};
    }

    /// Where in the window each view is drawn, and each camera's shape by it.
    /// Done as the World is taken over, not as the frame is presented: a game's
    /// input reads its player's view, and `present` may run beside it.
    void layOut() {
        camera_.aspect = static_cast<float>(width_) / static_cast<float>(height_);
        camera_.lines = static_cast<float>(height_);
        if (splits_ > 0) {
            layOutSplits();
        } else if (regions_.empty() && preview_ != nullptr && preview_->placed().has_value()) {
            // Placed among an editor's panels: its one view there.
            if (regionFrames_.empty()) {
                regionFrames_.resize(1);
            }
            for (std::size_t at = 1; at < regionFrames_.size(); ++at) {
                regionFrames_[at] = RegionFrame{};
            }
            regionFrames_[0] = within(view::Region{});
            camera_.aspect = static_cast<float>(regionFrames_[0].width) / static_cast<float>(regionFrames_[0].height);
            camera_.lines = static_cast<float>(regionFrames_[0].height);
        } else {
            // A split ended: its regions show nothing, as a game's own
            // regions are placed again.
            for (std::size_t at = regions_.size(); at < regionFrames_.size(); ++at) {
                regionFrames_[at] = RegionFrame{};
            }
            if (regions_.empty() && !regionFrames_.empty()) {
                regionFrames_[0] = RegionFrame{};
            }
            if (!regions_.empty()) {
                layOutPlayers();
            }
        }
    }

    void layOutSplits() {
        const std::size_t kCount = splits_ + 1;
        if (regionFrames_.size() < kCount) {
            regionFrames_.resize(kCount);
        }
        for (std::size_t at = 0; at < regionFrames_.size(); ++at) {
            if (at >= kCount) {
                regionFrames_[at] = RegionFrame{};
                continue;
            }
            regionFrames_[at] = within(view::previewRegion(kCount, at));
        }
        camera_.aspect = static_cast<float>(regionFrames_[0].width) / static_cast<float>(regionFrames_[0].height);
        camera_.lines = static_cast<float>(regionFrames_[0].height);
        for (std::size_t at = 0; at < splits_; ++at) {
            const RegionFrame& kRegion = regionFrames_[at + 1];
            splitCameras_[at].aspect = static_cast<float>(kRegion.width) / static_cast<float>(kRegion.height);
            splitCameras_[at].lines = static_cast<float>(kRegion.height);
        }
    }

    /// The frames of a split preview's other views.
    void presentSplits(execution::MonotonicInstant now) {
        for (std::size_t at = 0; at < splits_; ++at) {
            RegionFrame& region = regionFrames_[at + 1];
            SceneCamera& camera = splitCameras_[at];
            camera.elapsed = presented_.has_value() ? static_cast<float>((now - *presented_).nanoseconds) / 1e9F : 0.0F;
            const SceneFrame& kFrame = splitScenes_[at]->queue(camera);
            pictures_.askAll(kFrame);
            region.frame = &kFrame;
            ++splitFrames_;
        }
    }

    /// Each local player's region placed in the window as it is now, and its
    /// camera given its aspect.
    void layOutPlayers() {
        for (std::size_t at = 0; at < regions_.size(); ++at) {
            const world_kest::GameRegion& kRegion = regions_[at];
            const RegionFrame kArea = within(view::Region{});
            const world_kest::RegionPixels kWhole = world_kest::pixelsOf(kRegion, kArea.width, kArea.height);
            const world_kest::RegionPixels kPixels =
                aspect_.has_value() ? world_kest::constrainedTo(kWhole, *aspect_) : kWhole;
            regionFrames_[at] = RegionFrame{
                .x = kArea.x + kPixels.x, .y = kArea.y + kPixels.y, .width = kPixels.width, .height = kPixels.height};
        }
        if (regionFrames_[0].width != 0 && regionFrames_[0].height != 0) {
            camera_.aspect = static_cast<float>(regionFrames_[0].width) / static_cast<float>(regionFrames_[0].height);
            camera_.lines = static_cast<float>(regionFrames_[0].height);
        }
        for (std::size_t at = 0; at < localPlayers_.size(); ++at) {
            const RegionFrame& kRegion = regionFrames_[at + 1];
            if (shown(at)) {
                localPlayers_[at].camera.aspect =
                    static_cast<float>(kRegion.width) / static_cast<float>(kRegion.height);
                localPlayers_[at].camera.lines = static_cast<float>(kRegion.height);
            }
        }
    }

    /// Whether the local player at `at` after the first is drawn this frame.
    [[nodiscard]] bool shown(std::size_t at) const noexcept {
        const RegionFrame& kRegion = regionFrames_[at + 1];
        return localPlayers_[at].extracted && kRegion.width != 0 && kRegion.height != 0;
    }

    /// The other local players' frames.
    void presentPlayers(execution::MonotonicInstant now) {
        for (std::size_t at = 0; at < localPlayers_.size(); ++at) {
            LocalPlayer& each = localPlayers_[at];
            RegionFrame& region = regionFrames_[at + 1];
            if (!shown(at)) {
                each.presented.reset();
                continue;
            }
            each.camera.elapsed =
                each.presented.has_value() ? static_cast<float>((now - *each.presented).nanoseconds) / 1e9F : 0.0F;
            each.presented = now;
            const SceneFrame& kFrame = each.scene->queue(each.camera);
            pictures_.askAll(kFrame);
            region.frame = &kFrame;
            ++playerFrames_;
        }
    }

    /// Each local player's view as this frame derived it, its region and
    /// camera: of those whose player was in its World in this frame, or that a
    /// preview looks through. Any other has none, such as one whose client lost
    /// its server, or has a World no player is in yet.
    void tellViews() {
        if (views_ == nullptr) {
            return;
        }
        const auto kRegionOf = [&](std::size_t at) {
            if (regionFrames_.empty()) {
                return view::Region{};
            }
            const RegionFrame& kRegion = regionFrames_[at];
            const auto kWidth = static_cast<float>(width_);
            const auto kHeight = static_cast<float>(height_);
            return view::Region{.left = static_cast<float>(kRegion.x) / kWidth,
                                .top = static_cast<float>(kRegion.y) / kHeight,
                                .width = static_cast<float>(kRegion.width) / kWidth,
                                .height = static_cast<float>(kRegion.height) / kHeight};
        };
        const auto kTell = [&](std::size_t player, bool seen, const auto& camera) {
            if (seen) {
                views_->tell(player, kRegionOf(player), perspectiveOf(camera));
            } else {
                views_->forgetPerspective(player);
            }
        };
        kTell(0, extracted_ && seen_, camera_);
        for (std::size_t at = 0; at < localPlayers_.size(); ++at) {
            kTell(at + 1, extracted_ && shown(at) && localPlayers_[at].seen, localPlayers_[at].camera);
        }
    }

    /// A catalog the store published since the last: the game's
    /// materials read again where any one's revision changed, and every
    /// scene given them, as the frames from the next draw them. A texture
    /// a material newly names is not read until the game is played again.
    void followMaterials() noexcept {
        if (content_ == nullptr || content_->store().catalog() == catalog_) {
            return;
        }
        catalog_ = content_->store().catalog();
        std::vector<content::ContentDigest> revisions = materialRevisions(content_->store(), *files_);
        if (revisions == revisions_) {
            return;
        }
        revisions_ = std::move(revisions);
        std::vector<SceneMaterial> materials;
        std::vector<ScenePostProcessMaterial> postProcesses;
        std::vector<std::pair<std::string, std::string>> unread;
        readMaterials(content_->store(), *files_, quality_, programs_, materials, postProcesses, unread);
        for (const auto& [kPath, kReason] : unread) {
            emitter_.log(diagnostics::Severity::Warning,
                         kMaterialUnread,
                         "a material could not be read: its models are drawn with none",
                         {diagnostics::field("material", kPath), diagnostics::field("reason", kReason)});
        }
        const auto kGiven = [&materials, &postProcesses](const std::unique_ptr<Scene>& scene) {
            if (scene != nullptr) {
                scene->replaceMaterials(materials, postProcesses);
            }
        };
        kGiven(scene_);
        for (LocalPlayer& each : localPlayers_) {
            kGiven(each.scene);
        }
        for (const std::unique_ptr<Scene>& each : eyeScenes_) {
            kGiven(each);
        }
        textureViews_.replaceMaterials(materials, postProcesses);
        pictures_.follow(*files_, materials, postProcesses);
        ++materialReloads_;
        emitter_.log(diagnostics::Severity::Info,
                     kMaterialsReloaded,
                     "the game's materials were read again from their new revisions",
                     {diagnostics::field("materials", static_cast<std::uint64_t>(materials.size())),
                      diagnostics::field("reloads", materialReloads_)});
        gameMaterials_ = materials.size();
        settings_.materials = std::move(materials);
        settings_.postProcesses = std::move(postProcesses);
    }

    /// The meshes that were read again, for every scene.
    void takeMeshes() noexcept {
        for (AskedMeshes::Answer& answer : askedMeshes_.update(tick_)) {
            if (!answer.mesh.has_value()) {
                emitter_.log(diagnostics::Severity::Warning,
                             kMeshUnread,
                             "a mesh could not be read again: its models are not drawn",
                             {diagnostics::field("mesh", graph::nodeIdText(answer.id)),
                              diagnostics::field("reason", std::string{answer.mesh.error().description()})});
            }
            if (scene_ != nullptr) {
                scene_->giveBack(answer.id, answer.mesh.has_value() ? *std::move(answer.mesh) : nullptr);
            }
        }
    }

    world_replication::ClientWorlds* clients_ = nullptr;
    AskedMeshes askedMeshes_;
    std::optional<std::size_t> client_;
    SceneSettings settings_;
    ShadowSettings shadows_;
    SceneCamera camera_;
    GameCameras cameras_;
    Clearing clearing_;
    const world_kest::ClientStatics* statics_ = nullptr;
    /// Split-screen: the layout's regions, the local players after
    /// the first (whose are `scene_` and `camera_`), each region's frame,
    /// and the frames queued for the others.
    struct LocalPlayer {
        std::size_t client = 0;
        std::unique_ptr<Scene> scene;
        SceneCamera camera;
        std::optional<execution::MonotonicInstant> presented;
        Clearing clearing;
        bool extracted = false;
        /// Its World's figures, for its scene.
        ShownFigures figures;
        /// Whether its player was in its World as that was extracted.
        bool seen = false;
    };
    std::vector<world_kest::GameRegion> regions_;
    /// The game's constrained aspect, each region's view centered between
    /// bars; none fills.
    std::optional<world_kest::GameAspect> aspect_;
    std::vector<LocalPlayer> localPlayers_;
    /// A split preview's other looks: how many this frame, each's
    /// scene and camera, and the frames they drew.
    std::size_t splits_ = 0;
    std::vector<std::unique_ptr<Scene>> splitScenes_;
    std::vector<SceneCamera> splitCameras_;
    std::uint64_t splitFrames_ = 0;
    std::vector<RegionFrame> regionFrames_;
    /// A headset's eyes: where they are told, their scenes, the
    /// eyes extracted for, and their frames.
    view::HeadsetEyes* eyes_ = nullptr;
    /// Where its hands are each frame.
    view::HeadsetHands* held_ = nullptr;
    std::vector<std::unique_ptr<Scene>> eyeScenes_;
    std::size_t eyesSeen_ = 0;
    std::vector<EyeFrame> eyeFrames_;
    std::uint64_t eyeFramesQueued_ = 0;
    std::uint32_t eyeWidth_ = 0;
    std::uint32_t eyeHeight_ = 0;
    std::uint64_t playerFrames_ = 0;
    /// The views into render textures.
    TextureViews textureViews_;
    std::optional<execution::MonotonicInstant> presented_;
    /// Whether the device draws nothing in an iteration; empty for never.
    std::function<bool(const composition::HostFrame&)> resting_;
    std::function<std::uint32_t()> lost_;
    std::size_t gameMeshes_ = 0;
    /// Frames seen through the player's own camera.
    std::uint64_t viewed_ = 0;
    bool seen_ = false;
    bool gone_ = false;
    world_replication::Joining joining_{};
    world_replication::JoiningWait joiningWait_;
    /// Frames seen through a preview's camera.
    std::uint64_t previewed_ = 0;
    std::unique_ptr<Scene> scene_;
    /// The player's World's time as it is shown, which its eyes and its
    /// views show too.
    double shown_ = 0;
    bool stands_ = true;
    /// The wind this client draws in, and how it came to it.
    CarriedWind carried_;
    MovedAir moved_;
    SceneWind wind_;
    /// How far its clouds were carried, in meters.
    CarriedClouds carriedClouds_;
    std::array<double, 2> cloudsWent_{};
    /// The lines the player's view shows.
    std::vector<SceneLine> lines_;
    /// The splines' paths' lines, the preview's paths last seen, and how
    /// many paths it drew.
    std::vector<SceneLine> pathLines_;
    std::uint64_t pathsSeen_ = 0;
    std::uint64_t pathsDrawn_ = 0;
    std::vector<SceneLine> outlineLines_;
    std::uint64_t outlinesSeen_ = 0;
    std::uint64_t outlinesDrawn_ = 0;
    /// Whether the overlays drew the frame before, the bodies they
    /// outline, and the lines they drew.
    bool overlaid_ = false;
    std::optional<world::ColumnQuery> bodies_;
    std::uint64_t overlayLines_ = 0;
    const world_kest::PresentedDrawings* drawings_ = nullptr;
    std::uint64_t drawnRevision_ = 0;
    std::uint32_t debugChannels_ = UINT32_MAX;
    std::uint8_t debugLayers_ = 0;
    std::uint64_t debugLines_ = 0;
    std::uint64_t debugLeftOut_ = 0;
    bool extracted_ = false;
    /// Whether a tool holds the World last extracted.
    bool standing_ = false;
    const SceneFrame* queued_ = nullptr;
    /// Whether a device took this iteration's frames, and how many
    /// iterations' it did not.
    bool taken_ = false;
    std::uint64_t notTaken_ = 0;
    std::uint32_t width_ = 1280;
    std::uint32_t height_ = 720;
    /// The local players' views, told each frame.
    view::PlayerViews* views_ = nullptr;
    composition::ParticipantContext* context_ = nullptr;
    view::PreviewCamera* preview_ = nullptr;
    /// The last frame's description for the preview, kept to reuse.
    std::vector<view::FrameFigure> figures_;
    std::vector<view::FrameStep> steps_;
    const world_animation::PresentedPoses* poses_ = nullptr;

    /// The figures of the first player's World, for every scene that shows it.
    ShownFigures walking_;

    /// The figures of `world` as it stands, taken over into `figures`, if any animation
    /// was presented with it: the frames are queued while the World steps on.
    const world_animation::ShownPoses* posesOf(const world::World& world, ShownFigures& figures, double seconds) const {
        const world_animation::AnimationQueries* const kPoses = poses_ != nullptr ? poses_->posesOf(world) : nullptr;
        if (kPoses == nullptr) {
            figures.leave();
            return nullptr;
        }
        figures.take(*kPoses, seconds);
        return &figures;
    }
    std::uint64_t marksShown_ = 0;
    /// The preview's marks drawn, a point each.
    std::uint64_t marksDrawn_ = 0;
    /// Those drawn with a part lit.
    std::uint64_t marksLit_ = 0;
    /// Each local player's view drawn at this share of its region's pixels
    /// each way.
    RenderScale renderScale_{100, 100};
    std::uint64_t frames_ = 0;
    std::uint64_t drawn_ = 0;
    std::uint64_t placed_ = 0;
    std::uint64_t tracked_ = 0;
    std::uint64_t culled_ = 0;
    std::uint64_t hidden_ = 0;
    std::uint64_t malformed_ = 0;
    std::uint64_t unknownMeshes_ = 0;
    std::uint64_t unknownMaterials_ = 0;
    /// Whether a cover and a stand the game has not were told of: once is
    /// enough.
    bool coverUnknown_ = false;
    bool standUnknown_ = false;
    bool castersOverLimit_ = false;
    bool castingUnknown_ = false;
    bool volumeUnknown_ = false;
    bool volumeUncooked_ = false;
    /// The particles' frames, summed.
    rawframe::particles::Tally particles_;
    std::size_t gameMaterials_ = 0;
    /// What the materials are followed through: the game's content,
    /// its files, the catalog last seen, the materials' revisions in it, and
    /// how often they were read again.
    game_content::GameContent* content_ = nullptr;
    const world_kest::GameFiles* files_ = nullptr;
    std::shared_ptr<const content::ContentCatalog> catalog_;
    std::vector<content::ContentDigest> revisions_;
    std::uint64_t materialReloads_ = 0;
    /// The program materials read, kept while their revisions are.
    Programs programs_;
    /// Materials that could not be read, and why, said at start.
    std::vector<std::pair<std::string, std::string>> unreadMaterials_;
    /// The textures the materials sample and the pictures the World names.
    ScenePictures pictures_;
    std::uint64_t tick_ = 0;
    std::uint64_t overLimit_ = 0;
    std::size_t mostDraws_ = 0;
    std::size_t mostSunCasters_ = 0;
    std::size_t mostLampCasters_ = 0;
    std::uint64_t castersLeftOut_ = 0;
    /// The point and spot lights each frame lit with, culled, and left out
    /// at the limit; a cluster's lights past its limit.
    AntiAliasing antiAliasing_ = AntiAliasing::Taa;
    std::uint32_t multisamples_ = kDefaultMultisamples;
    bool mirrorsRest_ = false;
    material::Quality quality_ = material::Quality::High;
    LightShadowSettings lightShadows_;
    std::uint64_t lightsLit_ = 0;
    std::uint64_t lightsCulled_ = 0;
    std::uint64_t lightsOverLimit_ = 0;
    std::uint64_t clusterOverflow_ = 0;
    /// The punctual shadows' squares each frame drew, and the lights that
    /// asked for shadows past the budget.
    std::uint64_t shadowSquares_ = 0;
    std::uint64_t shadowsEvicted_ = 0;
    /// The decals drawn, and those culled or past the limit.
    std::uint64_t decalsDrawn_ = 0;
    std::uint64_t decalsCulled_ = 0;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<SceneParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.render_scene.scene",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        // The materials' textures are decoded on the CPU executor.
        .executor = {.cpu = true, .quota = {.maximumPendingTasks = 64}},
        // It joins the textures still decoding and frees all it holds of
        // them, as many as `scene.texture_budget_mib` lets it.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(250)},
        .observabilityIdentity = "render_scene.scene",
        .budgetOwner = "render",
        .hostPhases =
            static_cast<std::uint16_t>(composition::hostPhaseBit(composition::HostPhase::PresentationExtract) |
                                       composition::hostPhaseBit(composition::HostPhase::Present)),
    });
}

} // namespace rawframe::render_scene
