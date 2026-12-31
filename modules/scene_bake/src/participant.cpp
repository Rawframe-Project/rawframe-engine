#include "rawframe/base/files.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/content/named_path.h"
#include "rawframe/graph/graph.h"
#include "rawframe/render_scene/frames.h"
#include "rawframe/render_scene_gpu/captures.h"
#include "rawframe/scene_bake/bake.h"
#include "rawframe/scene_bake/registrar.h"
#include "rawframe/texture/texture.h"
#include "rawframe/texture_import/import.h"
#include "rawframe/world_kest/game_files.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace rawframe::scene_bake {

namespace {

constexpr diagnostics::EventIdentity kBaked{"bake", "probe_baked"};
constexpr diagnostics::EventIdentity kNotBaked{"bake", "probe_not_baked"};
constexpr diagnostics::EventIdentity kStrays{"bake", "lamp_strays"};
constexpr diagnostics::EventIdentity kLampsNotAsked{"bake", "lamps_not_asked"};
constexpr diagnostics::EventIdentity kSummary{"bake", "bake_summary"};
/// The most lamps asked whether a closed box parts them from what they light:
/// each is seen from six ways.
constexpr std::size_t kMostLamps = 128;
/// The least share of a lamp's light worth a word.
constexpr double kStraysAtAll = 0.01;
constexpr std::string_view kMaybe[] = {
    render_scene::kSceneFrames.name, render_scene_gpu::kSceneCaptures.name, world_kest::kGameFiles.name};

std::unexpected<result::Error> badConfiguration(std::string_view why) {
    return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                       composition::kCompositionDomain,
                                                       code(composition::CompositionError::BadConfiguration),
                                                       why)
                                              .error()};
}

/// A probe to bake: where its box's middle is and how the box is turned, the
/// rooms it stands in, its own among them, and the texture its picture is.
struct Wanted {
    world::EntityHandle entity;
    std::array<double, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    std::vector<BakedRoom> rooms;
    std::uint64_t environment = 0;
    std::string path;
    /// The turns taken, or given up: its light with one bounce more each.
    std::uint64_t turns = 0;
    /// What it saw in the last turn, and in the one before as the others see
    /// it now; none before its first, and for one that was missed.
    std::shared_ptr<const texture::Texture> taken;
    std::shared_ptr<const texture::Texture> shown;
};

/// The identity a probe's picture has in a frame, by how often what the
/// probes show has changed: another each time, for the light of a picture is
/// taken once for each identity.
std::uint64_t identityOf(std::uint64_t environment, std::uint64_t changes) noexcept {
    return environment ^ (0x9E3779B97F4A7C15ULL * changes);
}

/// Bakes the scene's reflection probes, one face a capture: the
/// scene queued from the face's camera, drawn with no probe reflected, so
/// no probe's old picture is baked into another's. Then again, lit by what
/// the probes saw in the turn before: the light that comes back from walls
/// lights walls, one bounce more each turn.
class BakeParticipant final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& configuration = context.configuration();
        const std::optional<std::string> kDirectory = configuration.path("bake.directory");
        RAWFRAME_TRY_ASSIGN(after_, configuration.unsignedInteger("bake.after", 120));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kExposure, configuration.unsignedInteger("bake.exposure", 10));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kWidth, configuration.unsignedInteger("bake.width", 512));
        RAWFRAME_TRY_ASSIGN(bounces_, configuration.unsignedInteger("bake.bounces", 4));
        if (kExposure > 24) {
            return badConfiguration("bake.exposure is an EV100 from 0 to 24");
        }
        if (kWidth < 16 || kWidth > 8192 || kWidth % 2 != 0) {
            return badConfiguration("bake.width is an even number of texels from 16 to 8192");
        }
        if (bounces_ < 1 || bounces_ > 16) {
            return badConfiguration("bake.bounces is from 1 to 16");
        }
        if (!kDirectory.has_value()) {
            return {};
        }
        if (!context.has(render_scene::kSceneFrames.name) || !context.has(render_scene_gpu::kSceneCaptures.name) ||
            !context.has(world_kest::kGameFiles.name)) {
            return badConfiguration("bake.directory needs a game's scene drawn on a device");
        }
        directory_ = *kDirectory;
        exposure_ = static_cast<float>(kExposure);
        width_ = static_cast<std::uint32_t>(kWidth);
        RAWFRAME_TRY_ASSIGN(scene_, context.capability(render_scene::kSceneFrames));
        RAWFRAME_TRY_ASSIGN(captures_, context.capability(render_scene_gpu::kSceneCaptures));
        RAWFRAME_TRY_ASSIGN(const world_kest::GameFiles* files, context.capability(world_kest::kGameFiles));
        textures_ = files->textures();
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        context_ = &context;
        // It lists what the scene extracted and asks for the next capture as it
        // draws.
        context.keepInRow(scene_ != nullptr);
        return {};
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& hostFrame) noexcept override {
        if (scene_ == nullptr) {
            return;
        }
        if (presented_ < after_) {
            ++presented_;
            return;
        }
        // The probes the scene has extracted by now, each listed once. All
        // their sides, in every turn, are of one moment: the scene is held
        // at it. Then it is let go, since the World may give the client
        // more of them late, as a loaded machine's does.
        if (!next()) {
            if (held_) {
                if (askingLamp(hostFrame)) {
                    return;
                }
                held_ = false;
                scene_->hold(false);
                return;
            }
            list();
            if (!next()) {
                return;
            }
            held_ = true;
            scene_->hold(true);
        }
        Wanted& probe = wanted_[at_];
        std::optional<std::uint64_t> lacking;
        const result::Result<bool> kWhole = seenFrom(probe.position, probe.rotation, hostFrame, lacking);
        if (!kWhole.has_value()) {
            // No picture is better than one with something missing.
            missed(probe, kWhole.error().description(), lacking);
        } else if (*kWhole) {
            write(probe);
        }
    }

    void stop() noexcept override {
        if (scene_ == nullptr) {
            return;
        }
        // One still waiting as the run ends has too few turns, or none.
        const auto kUnfinished = static_cast<std::uint64_t>(std::ranges::count_if(wanted_, [this](const Wanted& each) {
            return each.turns < bounces_;
        }));
        emitter_.log(diagnostics::Severity::Info,
                     kSummary,
                     "the reflection probes baked",
                     {diagnostics::field("probes", static_cast<std::uint64_t>(wanted_.size())),
                      diagnostics::field("baked", static_cast<std::uint64_t>(wanted_.size()) - missed_ - kUnfinished),
                      diagnostics::field("notBaked", missed_ + undeclared_),
                      diagnostics::field("unfinished", kUnfinished),
                      diagnostics::field("bounces", bounces_),
                      diagnostics::field("lampsAsked", lampsAsked_),
                      diagnostics::field("lampsStraying", lampsStraying_)});
        // A client that never saw its World has no probes either.
        if (listed_.empty() || missed_ + undeclared_ + kUnfinished > 0) {
            context_->reportUndone(listed_.empty() ? "no_probe_seen" : "not_baked");
        }
    }

private:
    /// Takes the scene six ways from `eye` into `faces_`, a step each call:
    /// whether all six are there now. What went wrong is the error, and the
    /// texture it was for is `lacking`.
    result::Result<bool> seenFrom(const std::array<double, 3>& eye,
                                  const std::array<float, 4>& rotation,
                                  const composition::HostFrame& hostFrame,
                                  std::optional<std::uint64_t>& lacking) {
        if (pending_) {
            auto light = captures_->captured();
            if (light.has_value() && !light->has_value()) {
                return false;
            }
            pending_ = false;
            if (!light.has_value()) {
                face_ = 0;
                return std::unexpected<result::Error>{std::move(light.error())};
            }
            faces_[face_].light = std::move(**light);
            if (++face_ == faces_.size()) {
                face_ = 0;
                return true;
            }
            return false;
        }
        const float kAspect = static_cast<float>(scene_->width()) / static_cast<float>(std::max(scene_->height(), 1U));
        const render_scene::SceneCamera kCamera = faceCameras(eye, kAspect, exposure_)[face_];
        const render_scene::SceneFrame* queued = scene_->queueFrom(kCamera);
        if (queued == nullptr) {
            return false;
        }
        // A texture still being read would be missing without a word.
        if (const std::optional<std::uint64_t> kReading = scene_->reading(); kReading.has_value()) {
            readingSince_ = readingSince_.value_or(hostFrame.now);
            if (hostFrame.now - *readingSince_ >= render_scene_gpu::kMostCaptureWait) {
                readingSince_.reset();
                face_ = 0;
                lacking = kReading;
                return result::fail(result::ErrorClass::Unavailable,
                                    composition::kCompositionDomain,
                                    code(composition::CompositionError::Stopped),
                                    "a texture was still being read after the longest wait");
            }
            return false;
        }
        readingSince_.reset();
        render_scene::SceneFrame frame = *queued;
        render_scene::asReflected(frame);
        // What the turn before saw, as bright as it was: the picture is of
        // the light there is now, which nothing dims.
        render_scene_gpu::CapturePictures pictures;
        for (std::size_t at = 0; at < frame.probes.size(); ++at) {
            const auto kSeen = std::ranges::find(wanted_, queued->probes[at].environment, &Wanted::environment);
            if (kSeen != wanted_.end() && kSeen->shown != nullptr) {
                frame.probes[at].environment = identityOf(kSeen->environment, changes_);
                frame.probes[at].intensity = 1;
                pictures[frame.probes[at].environment] = kSeen->shown;
            }
        }
        faces_[face_] = BakedFace{.view = along(frame.view, rotation), .projection = frame.projection};
        pending_ = captures_->capture(std::move(frame), std::move(pictures));
        return false;
    }

    /// The probe to take next is `at_`: the first with the fewest turns. None
    /// once each has had all of them. As a turn begins, what the one before
    /// saw is what the probes show.
    [[nodiscard]] bool next() {
        const auto kLeast = std::ranges::min_element(wanted_, {}, &Wanted::turns);
        if (kLeast == wanted_.end() || kLeast->turns >= bounces_) {
            return false;
        }
        if (kLeast->turns + 1 != turn_) {
            turn_ = kLeast->turns + 1;
            ++changes_;
            for (Wanted& each : wanted_) {
                each.shown = each.taken;
            }
        }
        at_ = static_cast<std::size_t>(kLeast - wanted_.begin());
        return true;
    }

    /// Whether a lamp that a closed box parts from what it would light is being
    /// asked for, once the pictures are taken: one whose light goes past the
    /// box's sides is told, since there it is not drawn. A lamp that cannot be
    /// asked spoils no picture.
    [[nodiscard]] bool askingLamp(const composition::HostFrame& hostFrame) {
        if (!parted_.has_value()) {
            parted_ = partedLamps(scene_->lamps(), scene_->probes());
            // A room that stands in many places is asked in one, as it is baked.
            std::erase_if(*parted_, [this](const PartedLamp& each) {
                return !std::ranges::contains(wanted_, each.room.entity, &Wanted::entity);
            });
            if (parted_->size() > kMostLamps) {
                emitter_.log(diagnostics::Severity::Warning,
                             kLampsNotAsked,
                             "too many lamps by closed boxes: whether the last ones stray is not known",
                             {diagnostics::field("lamps", static_cast<std::uint64_t>(parted_->size())),
                              diagnostics::field("asked", static_cast<std::uint64_t>(kMostLamps))});
                parted_->resize(kMostLamps);
            }
        }
        if (parted_->empty()) {
            return false;
        }
        const PartedLamp& kLamp = parted_->back();
        std::optional<std::uint64_t> lacking;
        const result::Result<bool> kWhole = seenFrom(kLamp.lamp.position, {0, 0, 0, 1}, hostFrame, lacking);
        if (kWhole.has_value() && !*kWhole) {
            return true;
        }
        if (!kWhole.has_value()) {
            emitter_.log(diagnostics::Severity::Warning, kLampsNotAsked, kWhole.error().description(), {});
        } else {
            ++lampsAsked_;
            const double kShare = strayingShare(kLamp, faces_);
            if (kShare >= kStraysAtAll) {
                ++lampsStraying_;
                emitter_.log(diagnostics::Severity::Warning,
                             kStrays,
                             kLamp.within
                                 ? "a lamp in a closed box would light what lies outside it, through an opening "
                                   "or past a wall: it `crosses`, or the light ends at the box"
                                 : "a lamp outside a closed box would light what lies in it, through an opening "
                                   "or past a wall: it `crosses`, or the light ends at the box",
                             {diagnostics::field("texture", graph::nodeIdText(kLamp.room.probe.environment)),
                              diagnostics::field("x", kLamp.lamp.position[0]),
                              diagnostics::field("y", kLamp.lamp.position[1]),
                              diagnostics::field("z", kLamp.lamp.position[2]),
                              diagnostics::field("share", kShare)});
            }
        }
        parted_->pop_back();
        return true;
    }

    /// The probes the scene extracted, one for each picture not listed
    /// before, those whose picture the game declares.
    void list() {
        for (const render_scene::ProbeInstance& kProbe : scene_->probes()) {
            const std::uint64_t kId = kProbe.probe.environment;
            if (kId == 0 || std::ranges::contains(listed_, kId)) {
                continue;
            }
            listed_.push_back(kId);
            const auto kDeclared = std::ranges::find(textures_, kId, &world_kest::GameTextureResource::id);
            if (kDeclared == textures_.end()) {
                ++undeclared_;
                emitter_.log(diagnostics::Severity::Warning,
                             kNotBaked,
                             "a reflection probe names a picture the game does not declare: it is not baked",
                             {diagnostics::field("texture", graph::nodeIdText(kId))});
                continue;
            }
            wanted_.push_back(Wanted{.entity = kProbe.entity,
                                     .position = kProbe.position,
                                     .rotation = kProbe.rotation,
                                     .rooms = roomsAbout(scene_->probes(), kProbe),
                                     .environment = kId,
                                     .path = kDeclared->path});
        }
    }

    /// The probe has no picture from this bake, for `why`; `lacking` names
    /// the texture it lacked, if one is to blame.
    void missed(Wanted& probe, std::string_view why, std::optional<std::uint64_t> lacking = std::nullopt) {
        ++missed_;
        face_ = 0;
        probe.turns = bounces_;
        probe.taken = nullptr;
        emitter_.log(
            diagnostics::Severity::Warning,
            kNotBaked,
            why,
            {diagnostics::field("texture", graph::nodeIdText(probe.environment)),
             diagnostics::field("path", probe.path),
             diagnostics::field("lacking", lacking.has_value() ? graph::nodeIdText(*lacking) : std::string{})});
    }

    /// The probe's six faces resampled into its picture: what it shows in
    /// the next turn, and written as Radiance where its texture is after the
    /// last.
    void write(Wanted& probe) {
        // The turns light one another by all a probe sees; the picture a game
        // has keeps the room alone, and the hour's own light comes through its
        // windows.
        const bool kLast = probe.turns + 1 == bounces_;
        const std::optional<texture_import::LightImage> kPicture =
            pictureOf(faces_, width_, kLast ? std::span<const BakedRoom>{probe.rooms} : std::span<const BakedRoom>{});
        if (!kPicture.has_value()) {
            missed(probe, "a reflection probe's sides hold no light: it is not baked");
            return;
        }
        if (bounces_ > 1) {
            auto cube = texture_import::cookEnvironment(*kPicture);
            if (!cube.has_value()) {
                missed(probe, cube.error().description());
                return;
            }
            probe.taken = std::make_shared<const texture::Texture>(std::move(*cube));
        }
        face_ = 0;
        if (probe.turns + 1 < bounces_) {
            ++probe.turns;
            return;
        }
        std::error_code error;
        std::filesystem::create_directories(directory_, error);
        const auto kFile = content::fileWithin(directory_, probe.path);
        if (!kFile) {
            missed(probe, "a reflection probe's picture is written within the game's directory alone");
            return;
        }
        std::filesystem::create_directories(kFile->parent_path(), error);
        if (!base::replaceFile(*kFile, texture_import::encodeRadiance(*kPicture))) {
            missed(probe, "a reflection probe's picture could not be written");
            return;
        }
        probe.turns = bounces_;
        emitter_.log(diagnostics::Severity::Info,
                     kBaked,
                     "a reflection probe's picture baked",
                     {diagnostics::field("texture", graph::nodeIdText(probe.environment)),
                      diagnostics::field("path", kFile->generic_string()),
                      diagnostics::field("width", std::uint64_t{width_})});
    }

    render_scene::SceneFrames* scene_ = nullptr;
    render_scene_gpu::SceneCaptures* captures_ = nullptr;
    std::vector<world_kest::GameTextureResource> textures_;
    std::string directory_;
    float exposure_ = 10;
    std::uint32_t width_ = 512;
    std::uint64_t after_ = 120;
    std::uint64_t presented_ = 0;
    /// Whether the scene stands still for the probes listed.
    bool held_ = false;
    /// The pictures listed, and the probes to bake.
    std::vector<std::uint64_t> listed_;
    std::vector<Wanted> wanted_;
    /// The probe being baked, its face, and whether that face's capture
    /// is awaited.
    std::size_t at_ = 0;
    std::size_t face_ = 0;
    bool pending_ = false;
    std::array<BakedFace, 6> faces_{};
    /// The turn being taken, from one, and how many there are to be.
    std::uint64_t turn_ = 0;
    /// How often a turn began: a probe that comes late begins them again.
    std::uint64_t changes_ = 0;
    std::uint64_t bounces_ = 4;
    std::uint64_t missed_ = 0;
    std::uint64_t undeclared_ = 0;
    /// The lamps still to ask, once they are listed; and what came of the others.
    std::optional<std::vector<PartedLamp>> parted_;
    std::uint64_t lampsAsked_ = 0;
    std::uint64_t lampsStraying_ = 0;
    /// Since when a texture being read has held the next side up.
    std::optional<execution::MonotonicInstant> readingSince_;
    composition::ParticipantContext* context_ = nullptr;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<BakeParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.scene_bake.probes",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = composition::only(composition::TargetRole::Tool)},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "scene_bake.probes",
        .budgetOwner = "render",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
    });
}

} // namespace rawframe::scene_bake
