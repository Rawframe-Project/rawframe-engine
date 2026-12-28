#include "rawframe/base/files.h"
#include "rawframe/base/platform.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/render/air.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene/frames.h"
#include "rawframe/render_scene/still.h"
#include "rawframe/render_scene_gpu/captures.h"
#include "rawframe/render_scene_gpu/errors.h"
#include "rawframe/render_scene_gpu/registrar.h"
#include "rawframe/render_scene_gpu/renderer.h"
#include "rawframe/render_scene_gpu/states.h"
#include "rawframe/view/preview.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::render_scene_gpu {

namespace {

constexpr diagnostics::EventIdentity kDrawingSummary{"scene", "scene_drawing_summary"};
constexpr diagnostics::EventIdentity kEffectsSummary{"scene", "scene_effects_summary"};
constexpr diagnostics::EventIdentity kFailed{"scene", "scene_drawing_failed"};
constexpr diagnostics::EventIdentity kTextureRefused{"scene", "scene_texture_refused"};
constexpr diagnostics::EventIdentity kProgramRefused{"scene", "scene_program_refused"};
constexpr diagnostics::EventIdentity kProgramLate{"scene", "scene_program_late"};
constexpr diagnostics::EventIdentity kProgramsOfAnotherScene{"scene", "scene_programs_of_another_scene"};
constexpr diagnostics::EventIdentity kMeshesPast{"scene", "scene_meshes_past"};
constexpr diagnostics::EventIdentity kMirrorsUnasked{"scene", "scene_mirrors_unasked"};
constexpr diagnostics::EventIdentity kAirRoomsLeftOut{"scene", "scene_air_rooms_left_out"};
constexpr diagnostics::EventIdentity kHeldSummary{"scene", "scene_held_summary"};
constexpr diagnostics::EventIdentity kCoversSummary{"scene", "scene_covers_summary"};
constexpr diagnostics::EventIdentity kLandSummary{"scene", "scene_land_summary"};
constexpr diagnostics::EventIdentity kLocalSummary{"scene", "scene_local_exposure_summary"};
constexpr diagnostics::EventIdentity kStandsSummary{"scene", "scene_stands_summary"};
constexpr diagnostics::EventIdentity kEyesDrawingSummary{"scene", "scene_eyes_drawing_summary"};
constexpr diagnostics::EventIdentity kOverlaySummary{"scene", "scene_overlay_summary"};
constexpr diagnostics::EventIdentity kStatesRefused{"scene", "pipeline_states_refused"};
// Only where there are files to keep the states in.
#if RAWFRAME_FILE_SYSTEM
constexpr diagnostics::EventIdentity kStatesPrewarmed{"scene", "pipeline_states_prewarmed"};
constexpr diagnostics::EventIdentity kStatesKept{"scene", "pipeline_states_kept"};
/// The frames after which what a run's frames wanted is taken as all it
/// wants: ten seconds at 60.
constexpr std::uint64_t kSettledFrames = 600;
#endif
constexpr std::string_view kMaybe[] = {
    render::kFrames.name, render_scene::kSceneFrames.name, view::kPreviewCamera.name};
constexpr std::string_view kProvided[] = {kSceneCaptures.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);
/// The scene's place in a frame: first; split-screen players' views
/// after it, each copied into its region, however late it joined; and its
/// post processes over the composed picture's, after the canvas.
constexpr std::uint32_t kOrder = 0;
constexpr std::uint32_t kRegionOrder = 1;
constexpr std::uint32_t kComposedOrder = 2;

/// Records the scene's frames into the frames `render` makes: in
/// each `present` that plans a frame, the view takes the frame's size and
/// the frame the scene queued is prepared for it, or the frame a tool asks
/// to capture.
class DrawingParticipant final : public composition::Participant, public SceneCaptures {
public:
    result::Status load(composition::ParticipantContext& context) {
        if (!context.has(render::kFrames.name) || !context.has(render_scene::kSceneFrames.name)) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        RAWFRAME_TRY_ASSIGN(scene_, context.capability(render_scene::kSceneFrames));
        // No frame is prepared in an iteration that draws none.
        scene_->restsWhen([frames = frames_](const composition::HostFrame& frame) {
            return frames->resting(frame);
        });
        scene_->lostWhen([frames = frames_] {
            return frames->lost();
        });
        // An editor's preview, whose frames' passes are timed.
        if (context.has(view::kPreviewCamera.name)) {
            RAWFRAME_TRY_ASSIGN(preview_, context.capability(view::kPreviewCamera));
        }
        meshes_ = {[scene = scene_](std::uint64_t id) {
                       std::shared_ptr<const mesh::Mesh> mesh = scene->mesh(id);
                       if (mesh == nullptr) {
                           scene->needs(id);
                       }
                       return mesh;
                   },
                   [scene = scene_](std::uint64_t id) {
                       return scene->extent(id);
                   }};
        textures_ = [scene = scene_](std::uint64_t id) {
            return scene->texture(id);
        };
#if RAWFRAME_FILE_SYSTEM
        statesPath_ = context.configuration().path("scene.pipeline_states");
#endif
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        return {};
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& frame) noexcept override {
        if (frames_ == nullptr || failed_) {
            return;
        }
        // Once an editor asked what the preview's frames hold, their passes
        // are timed, and it is told the last times, each name's together:
        // the canvas's too, in a game with no scene to draw.
        if (preview_ != nullptr) {
            const bool kAsked = preview_->timesAsked();
            frames_->timePasses(kAsked);
            const std::span<const render::PassTime> kTimes = frames_->passTimes();
            if (kAsked && !kTimes.empty()) {
                std::vector<view::PassTiming> timed;
                for (const render::PassTime& kEach : kTimes) {
                    const auto kSame = std::ranges::find(timed, kEach.pass, &view::PassTiming::pass);
                    if (kSame != timed.end()) {
                        kSame->nanoseconds += kEach.nanoseconds;
                    } else {
                        timed.push_back(view::PassTiming{.pass = kEach.pass, .nanoseconds = kEach.nanoseconds});
                    }
                }
                preview_->passesTimed(std::move(timed));
            }
        }
        sayLacking();
        if (static const char* const kInto = std::getenv("RF_PASS_TIMES");
            kInto != nullptr) { // MEASURING, never committed
            frames_->timePasses(true);
            static std::map<std::string, std::vector<double>> kept;
            static std::uint64_t counted = 0;
            static std::uint64_t pictures = 0;
            // A picture's times are told until the next one's: no two are alike to the nanosecond.
            std::uint64_t told = 0;
            for (const render::PassTime& kEach : frames_->passTimes()) {
                told = (told * 31) + kEach.nanoseconds;
            }
            if (told != counted) {
                counted = told;
                ++pictures;
                std::map<std::string, double> now;
                double all = 0;
                for (const render::PassTime& kEach : frames_->passTimes()) {
                    now[std::string{kEach.pass}] += static_cast<double>(kEach.nanoseconds) / 1e6;
                    all += kEach.pass == "WHOLE" ? 0.0 : static_cast<double>(kEach.nanoseconds) / 1e6;
                }
                for (const auto& [kName, kTime] : now) {
                    kept[kName].push_back(kTime);
                }
                if (!now.empty()) {
                    kept["ALL"].push_back(all);
                }
                if (pictures % 100 == 0) {
                    if (std::FILE* into = std::fopen(kInto, "w"); into != nullptr) {
                        for (const auto& [kName, kTimes] : kept) {
                            std::vector<double> last(kTimes.end() - std::min<std::ptrdiff_t>(300, std::ssize(kTimes)),
                                                     kTimes.end());
                            std::ranges::sort(last);
                            std::fprintf(into,
                                         "%-24s median %.3f  p99 %.3f  n %zu\n",
                                         kName.c_str(),
                                         last[last.size() / 2],
                                         last[last.size() * 99 / 100],
                                         last.size());
                        }
                        std::fclose(into);
                    }
                }
            }
        }
        // Joined once the device is ready and there is something to draw,
        // drawing from the next frame planned.
        if (renderer_ == nullptr) {
            render::Device* device = frames_->device();
            if (device == nullptr || scene_->queued() == nullptr) {
                return;
            }
            auto made = SceneRenderer::create(*device);
            if (!made.has_value()) {
                failed_ = true;
                // The reason, and what it names: the device's outcome, the
                // pipeline, Maul RHI's diagnostic.
                std::string detail;
                for (const auto& each : made.error().context()) {
                    detail += (detail.empty() ? "" : ", ") + std::string{each.key} + " " + std::string{each.value};
                }
                emitter_.log(diagnostics::Severity::Error,
                             kFailed,
                             "the scene could not be drawn: nothing more is",
                             {diagnostics::field("reason", std::string{made.error().description()}),
                              diagnostics::field("detail", detail)});
                return;
            }
            renderer_ = std::move(*made);
            // Room for all the game may show, while nothing is drawn yet: asking
            // the system for it at one that comes into view holds a picture up.
            renderer_->expect(scene_->extents(), scene_->textureBytes());
            prewarm();
            // The render textures' views first, so the scene samples what
            // they drew in the same frame.
            for (const render_scene::TextureFrame& kTexture : scene_->textureFrames()) {
                auto view = TextureView::create(*device, *renderer_, kTexture.id, kTexture.width, kTexture.height);
                if (!view.has_value()) {
                    failed_ = true;
                    emitter_.log(diagnostics::Severity::Error,
                                 kFailed,
                                 "a render texture could not be drawn: nothing more is",
                                 {diagnostics::field("reason", std::string{view.error().description()})});
                    return;
                }
                frames_->join(**view, kOrder);
                views_.push_back(std::move(*view));
                viewPointers_.push_back(views_.back().get());
                // What the scene queued for it before the device could draw
                // is drawn again.
                scene_->missed(kTexture.id);
            }
            frames_->join(*renderer_, kOrder);
            frames_->join(renderer_->composed(), kComposedOrder);
            frames_->joinLast(renderer_->ahead());
        }
        // What the frames so far wanted, for the next run.
        keepStates();
        // The render scale follows how the frames keep up.
        if (const render::FramePace kPace = frames_->pace(); kPace.done != paced_) {
            paced_ = kPace.done;
            scene_->paced(kPace.atLeast, kPace.atMost, kPace.budget);
        }
        const auto kPlanned = frames_->planned();
        if (!kPlanned.has_value()) {
            dropViews();
            return;
        }
        // What the device has whole, the scene need not hold.
        for (const std::uint64_t kSent : renderer_->takeSent()) {
            scene_->sent(kSent);
        }
        // What any of the scene's views wanted, the players' of a split too.
        sayRefusedPrograms();
        sayLatePrograms();
        // The view follows the frame from the next one.
        scene_->resize(kPlanned->first, kPlanned->second);
        if (capturing_.has_value()) {
            renderer_->prepare(&*capturing_, meshes_, [this](std::uint64_t id) {
                const auto kOwn = capturePictures_.find(id);
                return kOwn != capturePictures_.end() ? kOwn->second : textures_(id);
            });
            // The first frame of it may be what asks for a pipeline or an
            // upload: its light is read only after one that lacked nothing.
            capturingSince_ = capturingSince_.value_or(frame.now);
            if (!asked_ && renderer_->statistics().frames > drawnBefore_ && renderer_->settled()) {
                renderer_->capture();
                asked_ = true;
            }
            neverWhole_ = !asked_ && frame.now - *capturingSince_ >= kMostCaptureWait;
        } else {
            // In split-screen the players' views draw the scene, as a
            // split preview's do.
            const std::span<const render_scene::RegionFrame> kPlaced = scene_->regionFrames();
            const bool kInRegions = std::ranges::any_of(kPlaced, [](const render_scene::RegionFrame& each) {
                return each.width != 0 && each.height != 0;
            });
            renderer_->prepare(kInRegions ? nullptr : scene_->queued(), meshes_, textures_, viewPointers_);
        }
        sayLeftOut();
        // No frame is made for it alone.
        frames_->unchanged(renderer_->ahead());
        const std::span<const render_scene::TextureFrame> kTextures = scene_->textureFrames();
        // An editor's edited World stands while time alone moves it.
        const bool kTimeHeld = preview_ != nullptr && preview_->edited();
        textureStillness_.resize(views_.size());
        for (std::size_t at = 0; at < views_.size(); ++at) {
            const render_scene::SceneFrame* kFrame = at < kTextures.size() ? kTextures[at].frame : nullptr;
            views_[at]->prepare(kFrame, meshes_, textures_);
            if (views_[at]->missed()) {
                scene_->missed(views_[at]->id());
            }
            // A render texture's picture that has stood is not drawn again,
            // as the scene's is not, nor one given nothing new.
            textureStillness_[at].holdTime(kTimeHeld);
            if (!views_[at]->missed() &&
                (kFrame == nullptr || textureStillness_[at].still(*kFrame, views_[at]->settled()))) {
                views_[at]->stands();
                frames_->unchanged(*views_[at]);
            } else {
                frames_->ready(*views_[at]);
            }
        }
        const std::span<const render_scene::RegionFrame> kRegions = scene_->regionFrames();
        // In split-screen, each local player's view, in the players' order,
        // made as its region is first placed: a split preview's while it
        // splits, a game's players' from their first frame.
        while (regions_.size() < kRegions.size()) {
            const render_scene::RegionFrame& kRegion = kRegions[regions_.size()];
            if (kRegion.width == 0 || kRegion.height == 0) {
                break;
            }
            auto view =
                TextureView::create(*frames_->device(), *renderer_, 0, scaled(kRegion.width), scaled(kRegion.height));
            if (!view.has_value()) {
                failed_ = true;
                emitter_.log(diagnostics::Severity::Error,
                             kFailed,
                             "a local player's view could not be drawn: nothing more is",
                             {diagnostics::field("reason", std::string{view.error().description()})});
                return;
            }
            frames_->join(**view, kRegionOrder);
            regions_.push_back(std::move(*view));
        }
        for (std::size_t at = 0; at < regions_.size() && at < kRegions.size(); ++at) {
            const render_scene::RegionFrame& kRegion = kRegions[at];
            const bool kShown = kRegion.width != 0 && kRegion.height != 0;
            if (kShown) {
                if (auto resized = regions_[at]->resize(scaled(kRegion.width), scaled(kRegion.height));
                    !resized.has_value()) {
                    failed_ = true;
                    emitter_.log(diagnostics::Severity::Error,
                                 kFailed,
                                 "a local player's view could not be drawn: nothing more is",
                                 {diagnostics::field("reason", std::string{resized.error().description()})});
                    return;
                }
            }
            regions_[at]->prepare(kShown ? kRegion.frame : nullptr,
                                  meshes_,
                                  textures_,
                                  viewPointers_,
                                  kShown ? std::optional{Placement{.x = kRegion.x,
                                                                   .y = kRegion.y,
                                                                   .width = kRegion.width,
                                                                   .height = kRegion.height,
                                                                   .bars = scene_->bars()}}
                                         : std::nullopt);
            // A region not shown draws nothing, the same as before.
            if (kShown) {
                frames_->ready(*regions_[at]);
            } else {
                frames_->unchanged(*regions_[at]);
            }
        }
        prepareEyes();
        // A picture that has stood is not drawn again, where the
        // scene is drawn alone: no capture, shown split (a preview keeps
        // its regions' views made while it shows one), or eye; its render
        // textures' views judged each as it is.
        const render_scene::SceneFrame* kQueued = scene_->queued();
        stillness_.holdTime(kTimeHeld);
        const bool kSplit = std::ranges::any_of(scene_->regionFrames(), [](const render_scene::RegionFrame& each) {
            return each.width != 0 && each.height != 0;
        });
        // All are taken, a picture that stands too: a capture draws its own
        // frame in place of the one queued alone, which a region still
        // shows.
        scene_->taken();
        if (!capturing_.has_value() && !kSplit && eyes_.empty() && kQueued != nullptr &&
            stillness_.still(*kQueued, renderer_->settled())) {
            frames_->unchanged(*renderer_);
            frames_->unchanged(renderer_->composed());
            return;
        }
        frames_->ready(*renderer_);
        frames_->ready(renderer_->composed());
    }

    /// Says what each of the scene's views still lacks, whichever of them are
    /// shown: a headset's eyes, the players' of a split, or the one of the
    /// window. A render texture's is none of them, it fills in as it is seen.
    void sayLacking() {
        if (scene_->idle()) {
            return;
        }
        if (const auto kJoining = scene_->joining(); kJoining.awaited > 0) {
            frames_->lacks({.things = kJoining.awaited, .come = kJoining.arrived, .worlds = true});
        }
        if (!scene_->seen() || renderer_ == nullptr) {
            const render::Device* const kDevice = frames_->device();
            frames_->lacks({.things = 1,
                            .come = kDevice != nullptr ? kDevice->pipelinesCome() : 0,
                            .making = kDevice != nullptr && kDevice->pipelinesOpen() > 0,
                            .worlds = !scene_->seen()});
            return;
        }
        bool apart = !eyes_.empty();
        for (const std::unique_ptr<TextureView>& eye : eyes_) {
            frames_->lacks(eye->lacking());
        }
        const std::span<const render_scene::RegionFrame> kRegions = scene_->regionFrames();
        for (std::size_t at = 0; at < kRegions.size() && eyes_.empty(); ++at) {
            if (kRegions[at].width != 0 && kRegions[at].height != 0) {
                apart = true;
                frames_->lacks(at < regions_.size() ? regions_[at]->lacking() : render::Lacking{.things = 1});
            }
        }
        if (!apart) {
            frames_->lacks(renderer_->lacking());
        }
    }

    /// A headset's eyes: each eye's view drawn apart, at its own
    /// size, and laid over its image of the frame's target.
    void prepareEyes() noexcept {
        const std::span<const render_scene::EyeFrame> kEyes = scene_->eyeFrames();
        while (eyes_.size() < kEyes.size()) {
            render::Device* device = frames_->device();
            if (device == nullptr) {
                return;
            }
            auto view =
                TextureView::create(*device, *renderer_, 0, kEyes[eyes_.size()].width, kEyes[eyes_.size()].height);
            if (!view.has_value()) {
                failed_ = true;
                emitter_.log(diagnostics::Severity::Error,
                             kFailed,
                             "a headset's eye could not be drawn: nothing more is",
                             {diagnostics::field("reason", std::string{view.error().description()})});
                return;
            }
            frames_->join(**view, kOrder);
            eyes_.push_back(std::move(*view));
        }
        for (std::size_t at = 0; at < eyes_.size(); ++at) {
            const bool kShown = at < kEyes.size() && kEyes[at].frame != nullptr;
            if (kShown) {
                if (auto resized = eyes_[at]->resize(kEyes[at].width, kEyes[at].height); !resized.has_value()) {
                    failed_ = true;
                    emitter_.log(diagnostics::Severity::Error,
                                 kFailed,
                                 "a headset's eye could not be drawn: nothing more is",
                                 {diagnostics::field("reason", std::string{resized.error().description()})});
                    return;
                }
            }
            eyes_[at]->prepare(kShown ? kEyes[at].frame : nullptr,
                               meshes_,
                               textures_,
                               viewPointers_,
                               std::nullopt,
                               kShown ? std::optional{Covering{.image = at, .viewport = kEyes[at].viewport}}
                                      : std::nullopt);
            frames_->ready(*eyes_[at]);
        }
    }

    /// A local player's region side in the pixels its view is drawn at:
    /// its render scale's share, at least one.
    [[nodiscard]] std::uint32_t scaled(std::uint32_t side) const noexcept {
        return std::max(1U, static_cast<std::uint32_t>(std::lround(static_cast<float>(side) * scene_->renderScale())));
    }

    /// The render textures' frames queued in an iteration no frame draws,
    /// once the device draws, told as missed.
    void dropViews() noexcept {
        if (scene_ == nullptr) {
            return;
        }
        for (const render_scene::TextureFrame& kTexture : scene_->textureFrames()) {
            if (kTexture.frame != nullptr) {
                scene_->missed(kTexture.id);
            }
        }
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kSceneCaptures.name) {
            return composition::provideAs<SceneCaptures>(*this);
        }
        return {};
    }

    bool capture(render_scene::SceneFrame frame, CapturePictures pictures) override {
        // Once nothing more is drawn a capture is taken all the same, so that
        // `captured` can say it will not come.
        if ((renderer_ == nullptr && !failed_) || capturing_.has_value()) {
            return false;
        }
        capturing_ = std::move(frame);
        // Those of the capture before are let go of only now: the frame
        // drawn last is asked for them until then.
        capturePictures_ = std::move(pictures);
        asked_ = false;
        drawnBefore_ = renderer_ != nullptr ? renderer_->statistics().frames : 0;
        capturingSince_.reset();
        return true;
    }

    result::Result<std::optional<LightCapture>> captured() override {
        const bool kNeverWhole = std::exchange(neverWhole_, false);
        if (kNeverWhole || (failed_ && capturing_.has_value())) {
            capturing_.reset();
            asked_ = false;
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::Unavailable,
                             kSceneGpuDomain,
                             code(SceneGpuError::State),
                             kNeverWhole
                                 ? "a frame to capture still lacked something it draws with after the longest wait"
                                 : "a frame to capture will not be drawn: the scene's drawing failed")
                    .error()};
        }
        if (renderer_ == nullptr || !capturing_.has_value() || !asked_) {
            return std::nullopt;
        }
        result::Result<std::optional<LightCapture>> taken = renderer_->captured();
        if (!taken.has_value() || taken->has_value()) {
            capturing_.reset();
            asked_ = false;
        }
        return taken;
    }

    void stop() noexcept override {
        if (frames_ == nullptr) {
            return;
        }
        scene_->restsWhen({});
        scene_->lostWhen({});
        RendererStatistics statistics;
        // In split-screen, the first player's view's.
        const bool kSplit = !regions_.empty();
        // What the device was given and let go is of all views together: the
        // first that draws a thing uploads it for the others.
        RendererStatistics given;
        const auto kGiven = [&given](const RendererStatistics& each) {
            given.meshesUploaded += each.meshesUploaded;
            given.texturesUploaded += each.texturesUploaded;
            given.uploadBytes += each.uploadBytes;
            given.meshesLetGo += each.meshesLetGo;
            given.uploadsAhead += each.uploadsAhead;
            given.framesNoRoomAhead += each.framesNoRoomAhead;
            given.meshBytesHeld = std::max(given.meshBytesHeld, each.meshBytesHeld);
            given.meshBlockBytes = std::max(given.meshBlockBytes, each.meshBlockBytes);
            given.meshBlocksLate = std::max(given.meshBlocksLate, each.meshBlocksLate);
            given.slowestMeshBlock = std::max(given.slowestMeshBlock, each.slowestMeshBlock);
            given.textureBytesHeld = std::max(given.textureBytesHeld, each.textureBytesHeld);
        };
        std::uint64_t regionFrames = 0;
        for (const std::unique_ptr<TextureView>& region : regions_) {
            regionFrames += region->statistics().frames;
            kGiven(region->statistics());
        }
        if (kSplit) {
            statistics = regions_.front()->statistics();
        }
        for (const std::unique_ptr<TextureView>& region : regions_) {
            frames_->leave(*region);
        }
        regions_.clear();
        // A headset's eyes', apart: the summary is at its fields'
        // limit.
        std::uint64_t eyeFrames = 0;
        for (const std::unique_ptr<TextureView>& eye : eyes_) {
            eyeFrames += eye->statistics().frames;
            kGiven(eye->statistics());
            frames_->leave(*eye);
        }
        if (!eyes_.empty()) {
            emitter_.log(diagnostics::Severity::Info,
                         kEyesDrawingSummary,
                         "what the device drew of a headset's eyes",
                         {diagnostics::field("eyes", static_cast<std::uint64_t>(eyes_.size())),
                          diagnostics::field("frames", eyeFrames)});
        }
        eyes_.clear();
        if (renderer_ != nullptr) {
            if (!kSplit) {
                statistics = renderer_->statistics();
            }
            kGiven(renderer_->statistics());
            frames_->leave(renderer_->ahead());
            frames_->leave(renderer_->composed());
            frames_->leave(*renderer_);
            renderer_.reset();
        }
        std::uint64_t viewFrames = 0;
        for (const std::unique_ptr<TextureView>& view : views_) {
            viewFrames += view->statistics().frames;
            kGiven(view->statistics());
            frames_->leave(*view);
        }
        views_.clear();
        textureStillness_.clear();
        viewPointers_.clear();
        emitter_.log(
            diagnostics::Severity::Info,
            kDrawingSummary,
            "what the device drew of one client's scene in the window, or for the first of several players; what "
            "was uploaded, for all its views",
            {diagnostics::field("frames", statistics.frames),
             diagnostics::field("framesWaiting", statistics.framesWaiting),
             diagnostics::field("models", statistics.models),
             diagnostics::field("modelsSkinned", statistics.modelsSkinned),
             diagnostics::field("drawCalls", statistics.drawCalls),
             diagnostics::field("modelsLeftOut", statistics.modelsLeftOut),
             diagnostics::field("meshesUploaded", given.meshesUploaded),
             diagnostics::field("texturesUploaded", given.texturesUploaded),
             diagnostics::field("uploadBytes", given.uploadBytes),
             diagnostics::field("uploadsDeferred", statistics.uploadsDeferred),
             diagnostics::field("decalsDrawn", statistics.decalsDrawn),
             diagnostics::field("probesDrawn", statistics.probesDrawn),
             diagnostics::field("emittersDrawn", statistics.emittersDrawn),
             diagnostics::field("particlesDrawn", statistics.particlesDrawn),
             diagnostics::field("particlesLeftOut", statistics.particlesLeftOut),
             diagnostics::field("ribbonsDrawn", statistics.ribbonsDrawn),
             diagnostics::field("viewFrames", viewFrames),
             diagnostics::field("regionFrames", regionFrames)});
        emitter_.log(diagnostics::Severity::Info,
                     kEffectsSummary,
                     "in how many of those frames each effect was drawn, and the post processes run in them",
                     {diagnostics::field("framesResolved", statistics.framesResolved),
                      diagnostics::field("historyReused", statistics.historyReused),
                      diagnostics::field("framesMetered", statistics.framesMetered),
                      diagnostics::field("framesSmoothed", statistics.framesSmoothed),
                      diagnostics::field("framesMultisampled", statistics.framesMultisampled),
                      diagnostics::field("framesSoftlyLit", statistics.framesSoftlyLit),
                      diagnostics::field("framesOccluded", statistics.framesOccluded),
                      diagnostics::field("framesBloomed", statistics.framesBloomed),
                      diagnostics::field("framesReflected", statistics.framesReflected),
                      diagnostics::field("framesMirrored", statistics.framesMirrored),
                      diagnostics::field("framesMotionBlurred", statistics.framesMotionBlurred),
                      diagnostics::field("framesFocused", statistics.framesFocused),
                      diagnostics::field("framesStoodIn", statistics.framesStoodIn),
                      diagnostics::field("framesContactShadowed", statistics.framesContactShadowed),
                      diagnostics::field("postProcessesRun", statistics.postProcessesRun),
                      diagnostics::field("postProcessesLeftOut", statistics.postProcessesLeftOut)});
        const render::DeviceMemory kMemory =
            frames_->device() != nullptr ? frames_->device()->memory() : render::DeviceMemory{};
        emitter_.log(diagnostics::Severity::Info,
                     kHeldSummary,
                     "what of one client's scene lay on the device at the end, for all its views together, what was "
                     "given before a view drew it, and what was let go",
                     {diagnostics::field("meshBytesHeld", given.meshBytesHeld),
                      diagnostics::field("meshBlockBytes", given.meshBlockBytes),
                      diagnostics::field("meshBlocksLate", given.meshBlocksLate),
                      diagnostics::field("slowestMeshBlock",
                                         std::chrono::duration<double, std::micro>(given.slowestMeshBlock).count()),
                      diagnostics::field("textureBytesHeld", given.textureBytesHeld),
                      diagnostics::field("textureBlockBytes", kMemory.textureBlockBytes),
                      diagnostics::field("textureBlockBytesUsed", kMemory.textureBytes),
                      diagnostics::field("bufferBlockBytes", kMemory.bufferBlockBytes),
                      diagnostics::field("bufferBlockBytesUsed", kMemory.bufferBytes),
                      diagnostics::field("uploadsAhead", given.uploadsAhead),
                      diagnostics::field("framesNoRoomAhead", given.framesNoRoomAhead),
                      diagnostics::field("meshesLetGo", given.meshesLetGo)});
        if (statistics.framesLandShadowed > 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kLandSummary,
                         "how often the far land shaded one client's scene, and how often its map was made for it",
                         {diagnostics::field("framesLandShadowed", statistics.framesLandShadowed),
                          diagnostics::field("landShadowsMade", statistics.landShadowsMade)});
        }
        if (statistics.clumpDraws + statistics.clumpsLeftOut + statistics.coverGroundsLeftOut > 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kCoversSummary,
                         "what the device drew of what grows on one client's grounds",
                         {diagnostics::field("clumpDraws", statistics.clumpDraws),
                          diagnostics::field("clumpsLeftOut", statistics.clumpsLeftOut),
                          diagnostics::field("coverGroundsLeftOut", statistics.coverGroundsLeftOut)});
        }
        if (statistics.plantDraws + statistics.plantsLeftOut > 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kStandsSummary,
                         "what the device drew of the plants of one client's stands",
                         {diagnostics::field("plantDraws", statistics.plantDraws),
                          diagnostics::field("plantsLeftOut", statistics.plantsLeftOut)});
        }
        if (statistics.framesLocallyExposed > 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kLocalSummary,
                         "one client's frames in which each place was exposed by its own light",
                         {diagnostics::field("framesLocallyExposed", statistics.framesLocallyExposed)});
        }
        if (statistics.framesOverlaid > 0) {
            emitter_.log(diagnostics::Severity::Info,
                         kOverlaySummary,
                         "what the device drew over one client's picture",
                         {diagnostics::field("frames", statistics.framesOverlaid),
                          diagnostics::field("pieces", statistics.overlayPieces),
                          diagnostics::field("grounded", statistics.framesGrounded)});
        }
    }

private:
    /// The effects the last run's views wanted, read from
    /// `scene.pipeline_states`, asked for as the renderer is made, while
    /// the game loads. A file missing, or not their canonical spelling
    /// (said so), asks for nothing.
    void prewarm() noexcept {
#if RAWFRAME_FILE_SYSTEM
        if (!statesPath_.has_value()) {
            return;
        }
        std::error_code error;
        const std::uintmax_t kSize = std::filesystem::file_size(*statesPath_, error);
        if (error) {
            return;
        }
        // One past the bound is not read.
        if (kSize > kMostPipelineStatesBytes) {
            refusedStates("the pipeline states are too long");
            return;
        }
        const std::optional<std::string> kText = base::readWholeFile(*statesPath_);
        if (!kText.has_value()) {
            return;
        }
        auto states = readPipelineStates(*kText);
        if (!states.has_value()) {
            refusedStates(states.error().description());
            return;
        }
        kept_ = *states;
        if (const result::Status kAsked = renderer_->prewarm(*states); !kAsked.has_value()) {
            refusedStates(kAsked.error().description());
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kStatesPrewarmed,
                     "the last run's pipeline states were asked for as the game loads",
                     {diagnostics::field("states", writePipelineStates(*states)),
                      diagnostics::field("effectsAsked", renderer_->statistics().effectsPrewarmed)});
#endif
    }

    /// Says what the views' last frames went without, once whichever of them
    /// it was: a texture cooked in a format this device cannot sample, past
    /// those held, or that it could not make, sampled as white; the meshes a
    /// frame had no room for; and why it could not be asked which mirrors are
    /// seen.
    void sayLeftOut() {
        const auto kSay = [this](auto& view) {
            render::sayRefused(emitter_, kTextureRefused, view.refusedTextures(), texturesSaid_);
            if (const std::optional<MeshesPast> kPast = view.meshesPast(); kPast.has_value() && !meshesSaid_) {
                meshesSaid_ = true;
                char id[17];
                std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(kPast->mesh));
                emitter_.log(diagnostics::Severity::Error,
                             kMeshesPast,
                             "a frame draws more meshes than there is room for: the models of those past them are "
                             "not drawn",
                             {diagnostics::field("mesh", std::string_view{id}),
                              diagnostics::field("leftOut", kPast->count),
                              diagnostics::field("drawn", kPast->drawn)});
            }
            if (const std::optional<result::Error> kWhy = view.mirrorsUnasked(); kWhy.has_value() && !mirrorsSaid_) {
                mirrorsSaid_ = true;
                std::string detail;
                for (const result::ContextField& field : kWhy->context()) {
                    detail += (detail.empty() ? "" : ", ") + std::string{field.key} + " " + std::string{field.value};
                }
                emitter_.log(diagnostics::Severity::Warning,
                             kMirrorsUnasked,
                             "the device could not be asked which mirrors are seen: each in view is drawn",
                             {diagnostics::field("reason", std::string{kWhy->description()}),
                              diagnostics::field("detail", detail)});
            }
            if (view.statistics().airRoomsLeftOut > 0 && !airRoomsSaid_) {
                airRoomsSaid_ = true;
                emitter_.log(diagnostics::Severity::Warning,
                             kAirRoomsLeftOut,
                             "too many rooms of a view reach into one another: the haze in some has the light around "
                             "them",
                             {diagnostics::field("mostAsked", static_cast<std::uint64_t>(render::kMostAirAsked))});
            }
        };
        kSay(*renderer_);
        for (const auto* kViews : {&views_, &regions_, &eyes_}) {
            for (const auto& kView : *kViews) {
                kSay(*kView);
            }
        }
    }

    /// Says which materials' programs the device refused, each once; those
    /// linked with another engine's scene, which are a whole game's at once,
    /// together, once a run, after a frame that brought no more of them.
    void sayRefusedPrograms() {
        const std::vector<RefusedProgram> kAll = renderer_->refusedPrograms();
        const auto kStrange = std::ranges::find_if(kAll, [](const RefusedProgram& refused) {
            return refused.scene.has_value();
        });
        if (kStrange != kAll.end()) {
            strangers_ += static_cast<std::uint64_t>(std::ranges::count_if(kAll, [](const RefusedProgram& refused) {
                return refused.scene.has_value();
            }));
            strangersScene_ = *kStrange->scene;
        } else if (strangers_ > 0 && !strangersTold_) {
            strangersTold_ = true;
            const auto kText = [](const base::Bits128& digest) {
                std::array<char, base::kBits128HexDigits> text{};
                base::formatBits128Hex(digest, text);
                return std::string{text.data(), text.size()};
            };
            emitter_.log(diagnostics::Severity::Warning,
                         kProgramsOfAnotherScene,
                         "materials were cooked with another engine's scene shaders, so their models are drawn as if "
                         "they had no program of their own: cook the game again with this engine's",
                         {diagnostics::field("materials", strangers_),
                          diagnostics::field("cookedWith", kText(strangersScene_)),
                          diagnostics::field("engine", kText(programScene()))});
        }
        for (const RefusedProgram& kRefused : kAll) {
            if (kRefused.scene.has_value()) {
                continue;
            }
            char id[17];
            std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(kRefused.material));
            emitter_.log(
                diagnostics::Severity::Error,
                kProgramRefused,
                "the graphics device refused a material's own program, so its models are drawn as if it had "
                "none: cook the game again with this engine's shaders",
                {diagnostics::field("material", std::string_view{id}), diagnostics::field("reason", kRefused.reason)});
        }
    }

    /// Says once it is over for how many frames in a row a model was drawn as if
    /// its material had no program of its own, since that was not compiled yet.
    void sayLatePrograms() {
        const RendererStatistics& kCounts = renderer_->statistics();
        if (kCounts.framesStoodIn != stoodIn_) {
            stoodIn_ = kCounts.framesStoodIn;
            return;
        }
        if (stoodIn_ == stoodInTold_) {
            return;
        }
        char id[17];
        std::snprintf(id, sizeof id, "%016llx", static_cast<unsigned long long>(kCounts.stoodInFor));
        emitter_.log(diagnostics::Severity::Info,
                     kProgramLate,
                     "a model came into view before its material's own program was compiled, and was drawn as if it "
                     "had none: name the view ahead (model.Coming)",
                     {diagnostics::field("material", std::string_view{id}),
                      diagnostics::field("frames", stoodIn_ - stoodInTold_)});
        stoodInTold_ = stoodIn_;
    }

    void refusedStates(std::string_view why) noexcept {
        emitter_.log(diagnostics::Severity::Warning,
                     kStatesRefused,
                     "the last run's pipeline states were not used",
                     {diagnostics::field("reason", std::string{why})});
    }

    /// What this run's frames wanted, put in place whole for the next
    /// whenever it differs from what the file holds: at once when a frame
    /// wants something the file lacks, a few times a run, mostly as the
    /// game loads; once the frames have settled when they want less, so an
    /// effect a game stopped using drops out without the file shrinking
    /// to what the first frames happened to want. Never on stopping, whose
    /// budget is for letting go.
    void keepStates() noexcept {
#if RAWFRAME_FILE_SYSTEM
        if (!statesPath_.has_value()) {
            return;
        }
        const PipelineStates kNow = renderer_->pipelineStates();
        if (kept_ == kNow) {
            return;
        }
        const bool kLess = kept_.has_value() && (kNow.effects & ~kept_->effects) == 0 &&
                           (kNow.samples == 0 || kNow.samples == kept_->samples);
        if (kLess && renderer_->statistics().frames < kSettledFrames) {
            return;
        }
        // Tried once for each change, kept or not.
        kept_ = kNow;
        const std::string kText = writePipelineStates(kNow);
        const bool kKept = base::replaceFile(*statesPath_, std::as_bytes(std::span{kText.data(), kText.size()}));
        emitter_.log(kKept ? diagnostics::Severity::Info : diagnostics::Severity::Warning,
                     kStatesKept,
                     kKept ? "this run's pipeline states were kept for the next"
                           : "this run's pipeline states could not be kept",
                     {diagnostics::field("states", kText)});
#endif
    }

    std::optional<std::string> statesPath_;
    /// What the states file holds, as far as this run knows.
    std::optional<PipelineStates> kept_;
    render::Frames* frames_ = nullptr;
    view::PreviewCamera* preview_ = nullptr;
    render_scene::SceneFrames* scene_ = nullptr;
    MeshSource meshes_;
    TextureSource textures_;
    CapturePictures capturePictures_;
    std::unique_ptr<SceneRenderer> renderer_;
    /// The render textures' views, drawn before the scene.
    std::vector<std::unique_ptr<TextureView>> views_;
    std::vector<TextureView*> viewPointers_;
    /// In split-screen, the local players' views, drawn after them.
    std::vector<std::unique_ptr<TextureView>> regions_;
    /// A headset's eyes' views.
    std::vector<std::unique_ptr<TextureView>> eyes_;
    /// The textures any of the views said it goes without, and whether one
    /// said that a frame had no room for its meshes, or that its mirrors could
    /// not be asked about.
    std::set<std::uint64_t> texturesSaid_;
    bool meshesSaid_ = false;
    bool mirrorsSaid_ = false;
    bool airRoomsSaid_ = false;
    /// Whether the scene's picture has stood.
    render_scene::Stillness stillness_;
    /// And each render texture's view's.
    std::vector<render_scene::Stillness> textureStillness_;
    /// The frame a tool asked to capture, and whether the renderer was
    /// asked to read it; the frames drawn before it, when it was first
    /// drawn, and whether it lacked something for the longest wait.
    std::optional<render_scene::SceneFrame> capturing_;
    bool asked_ = false;
    std::uint64_t drawnBefore_ = 0;
    std::optional<execution::MonotonicInstant> capturingSince_;
    bool neverWhole_ = false;
    bool failed_ = false;
    /// The frames done the scene was told of.
    std::uint64_t paced_ = 0;
    /// The materials linked with another engine's scene, that scene, and
    /// whether the run's log was told.
    std::uint64_t strangers_ = 0;
    /// The frames that drew a model without its program as of the last one, and
    /// those told of.
    std::uint64_t stoodIn_ = 0;
    std::uint64_t stoodInTold_ = 0;
    base::Bits128 strangersScene_;
    bool strangersTold_ = false;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<DrawingParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.render_scene_gpu.drawing",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        // Stopping waits for nothing: the frames' owner waits for the last.
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "render_scene_gpu.drawing",
        .budgetOwner = "render",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
    });
}

} // namespace rawframe::render_scene_gpu
