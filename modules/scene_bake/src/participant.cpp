#include "rawframe/base/files.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/graph/graph.h"
#include "rawframe/render_scene/frames.h"
#include "rawframe/render_scene_gpu/captures.h"
#include "rawframe/scene_bake/bake.h"
#include "rawframe/scene_bake/registrar.h"
#include "rawframe/world_kest/game_files.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace rawframe::scene_bake {

namespace {

constexpr diagnostics::EventIdentity kBaked{"bake", "probe_baked"};
constexpr diagnostics::EventIdentity kNotBaked{"bake", "probe_not_baked"};
constexpr diagnostics::EventIdentity kSummary{"bake", "bake_summary"};
constexpr std::string_view kMaybe[] = {
    render_scene::kSceneFrames.name, render_scene_gpu::kSceneCaptures.name, world_kest::kGameFiles.name};

std::unexpected<result::Error> badConfiguration(std::string_view why) {
    return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                       composition::kCompositionDomain,
                                                       code(composition::CompositionError::BadConfiguration),
                                                       why)
                                              .error()};
}

/// A probe to bake: where its box's middle is, how the box is turned, and
/// the texture its picture is.
struct Wanted {
    world::EntityHandle entity;
    std::array<double, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
    std::uint64_t environment = 0;
    std::string path;
};

/// Bakes the scene's reflection probes, one face a capture: the
/// scene queued from the face's camera, drawn with no probe reflected, so
/// no probe's old picture is baked into another's.
class BakeParticipant final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& configuration = context.configuration();
        const std::optional<std::string> kDirectory = configuration.path("bake.directory");
        RAWFRAME_TRY_ASSIGN(after_, configuration.unsignedInteger("bake.after", 120));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kExposure, configuration.unsignedInteger("bake.exposure", 10));
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kWidth, configuration.unsignedInteger("bake.width", 512));
        if (kExposure > 24) {
            return badConfiguration("bake.exposure is an EV100 from 0 to 24");
        }
        if (kWidth < 16 || kWidth > 8192 || kWidth % 2 != 0) {
            return badConfiguration("bake.width is an even number of texels from 16 to 8192");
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
        return {};
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        if (scene_ == nullptr) {
            return;
        }
        if (presented_ < after_) {
            ++presented_;
            return;
        }
        // The probes the scene has extracted by now, each listed once: one
        // the World gives the client late, as a loaded machine's may, is
        // baked when it comes.
        if (at_ == wanted_.size()) {
            list();
            if (at_ == wanted_.size()) {
                return;
            }
        }
        if (pending_) {
            auto light = captures_->captured();
            if (light.has_value() && !light->has_value()) {
                return;
            }
            pending_ = false;
            if (!light.has_value()) {
                // No picture is better than one with something missing.
                missed(wanted_[at_],
                       "a reflection probe's frame lacked something to the last: its picture is not baked");
                face_ = 0;
                ++at_;
                return;
            }
            faces_[face_].light = std::move(**light);
            if (++face_ == faces_.size()) {
                write(wanted_[at_]);
                face_ = 0;
                ++at_;
            }
            return;
        }
        if (!follow(wanted_[at_])) {
            missed(wanted_[at_], "a reflection probe was gone before its picture was whole: it is not baked");
            face_ = 0;
            ++at_;
            return;
        }
        const float kAspect = static_cast<float>(scene_->width()) / static_cast<float>(std::max(scene_->height(), 1U));
        const render_scene::SceneCamera kCamera = faceCameras(wanted_[at_].position, kAspect, exposure_)[face_];
        const render_scene::SceneFrame* queued = scene_->queueFrom(kCamera);
        if (queued == nullptr) {
            return;
        }
        render_scene::SceneFrame frame = *queued;
        render_scene::asReflected(frame);
        faces_[face_] = BakedFace{.view = along(frame.view, wanted_[at_].rotation), .projection = frame.projection};
        pending_ = captures_->capture(std::move(frame));
    }

    void stop() noexcept override {
        if (scene_ == nullptr) {
            return;
        }
        emitter_.log(diagnostics::Severity::Info,
                     kSummary,
                     "the reflection probes baked",
                     {diagnostics::field("probes", static_cast<std::uint64_t>(wanted_.size())),
                      diagnostics::field("baked", baked_),
                      diagnostics::field("notBaked", notBaked_)});
    }

private:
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
                ++notBaked_;
                emitter_.log(diagnostics::Severity::Warning,
                             kNotBaked,
                             "a reflection probe names a picture the game does not declare: it is not baked",
                             {diagnostics::field("texture", graph::nodeIdText(kId))});
                continue;
            }
            wanted_.push_back(Wanted{.entity = kProbe.entity,
                                     .position = kProbe.position,
                                     .rotation = kProbe.rotation,
                                     .environment = kId,
                                     .path = kDeclared->path});
        }
    }

    /// A room may move while it and those before it are taken, a carriage's
    /// for one: each face looks from where its probe is by then. False for
    /// one that is gone.
    [[nodiscard]] bool follow(Wanted& probe) const {
        const auto& kProbes = scene_->probes();
        const auto kNow = std::ranges::find(kProbes, probe.entity, &render_scene::ProbeInstance::entity);
        if (kNow == kProbes.end()) {
            return false;
        }
        probe.position = kNow->position;
        probe.rotation = kNow->rotation;
        return true;
    }

    /// The probe has no picture from this bake, for `why`.
    void missed(const Wanted& probe, std::string_view why) {
        ++notBaked_;
        emitter_.log(diagnostics::Severity::Warning,
                     kNotBaked,
                     why,
                     {diagnostics::field("texture", graph::nodeIdText(probe.environment)),
                      diagnostics::field("path", (std::filesystem::path{directory_} / probe.path).generic_string())});
    }

    /// The probe's six faces resampled into its picture, written as
    /// Radiance where its texture is.
    void write(const Wanted& probe) {
        const std::optional<texture_import::LightImage> kPicture = pictureOf(faces_, width_);
        const std::filesystem::path kFile = std::filesystem::path{directory_} / probe.path;
        std::error_code error;
        std::filesystem::create_directories(kFile.parent_path(), error);
        bool written = false;
        if (kPicture.has_value()) {
            const std::vector<std::byte> kBytes = texture_import::encodeRadiance(*kPicture);
            written = base::replaceFile(kFile, kBytes);
        }
        if (!written) {
            missed(probe, "a reflection probe's picture could not be written");
            return;
        }
        ++baked_;
        emitter_.log(diagnostics::Severity::Info,
                     kBaked,
                     "a reflection probe's picture baked",
                     {diagnostics::field("texture", graph::nodeIdText(probe.environment)),
                      diagnostics::field("path", kFile.generic_string()),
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
    /// The pictures listed, and the probes to bake.
    std::vector<std::uint64_t> listed_;
    std::vector<Wanted> wanted_;
    /// The probe being baked, its face, and whether that face's capture
    /// is awaited.
    std::size_t at_ = 0;
    std::size_t face_ = 0;
    bool pending_ = false;
    std::array<BakedFace, 6> faces_{};
    std::uint64_t baked_ = 0;
    std::uint64_t notBaked_ = 0;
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
