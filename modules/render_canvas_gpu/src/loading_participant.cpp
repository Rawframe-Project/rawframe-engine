#include "loading_participant.h"

#include "rawframe/composition/composition.h"
#include "rawframe/diagnostics/emitter.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_canvas_gpu/loading.h"
#include "rawframe/render_canvas_gpu/ui.h"
#include "rawframe/texture/errors.h"
#include "rawframe/texture/texture.h"
#include "rawframe/view/covering.h"
#include "rawframe/view/preview.h"
#include "rawframe/world_kest/loading_picture.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace rawframe::render_canvas_gpu {

namespace {

constexpr std::string_view kMaybe[] = {
    render::kFrames.name, view::kPreviewCamera.name, view::kCovering.name, world_kest::kLoadingPlace.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);
/// Its place in a frame: over the UI.
constexpr std::uint32_t kOrder = 4;
constexpr diagnostics::EventIdentity kUnread{"canvas", "loading_picture_unread"};

/// Draws how far a game's loading is over everything, from the device's first
/// frame to the game's first whole picture. It starts ahead, so it is there
/// while the game is still read.
class LoadingParticipant final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& settings = context.configuration();
        RAWFRAME_TRY_ASSIGN(const bool kWanted, settings.truth("render.loading_screen", true));
        if (context.has(view::kCovering.name)) {
            RAWFRAME_TRY_ASSIGN(covering_, context.capability(view::kCovering));
        }
        if (context.has(render::kFrames.name)) {
            RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        }
        // Where a device draws a game. A run that keeps its pictures keeps the
        // game's alone.
        const bool kDrawsGame =
            settings.text("render.device").has_value() &&
            (settings.text("kest.game").has_value() || settings.text("kest.game_resource").has_value());
        if (!kWanted || !kDrawsGame || frames_ == nullptr || settings.path("render.capture").has_value() ||
            settings.path("render.film").has_value()) {
            return {};
        }
        emitter_ = context.emitter();
        if (context.has(view::kPreviewCamera.name)) {
            RAWFRAME_TRY_ASSIGN(preview_, context.capability(view::kPreviewCamera));
        }
        if (context.has(world_kest::kLoadingPlace.name)) {
            RAWFRAME_TRY_ASSIGN(place_, context.capability(world_kest::kLoadingPlace));
            place_->ask({.type = content::ResourceTypeId{texture::kTextureType},
                         .representation = *content::RepresentationId::parse(texture::kTextureRepresentation)});
        }
        screen_.emplace();
        if (place_ == nullptr) {
            screen_->shows(nullptr);
        }
        tell(true);
        return {};
    }

    bool showsLoading() const noexcept override {
        return screen_.has_value();
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& frame) noexcept override {
        if (!screen_.has_value()) {
            // It covers nothing, which counts from where it would have ended: the
            // window has the loading's color until the game's first picture.
            if (covering_ != nullptr && !covering_->told() && frames_ != nullptr && frames_->loading().over()) {
                tell(false);
            }
            return;
        }
        // Not on a headset's panel, nor over what an editor looks at: the game
        // is there already when it is played after that.
        if (frames_->plannedPanel().has_value() || (preview_ != nullptr && preview_->looking().has_value())) {
            leave();
            return;
        }
        // From where it fades the player sees what a press lands on.
        tell(!frames_->loading().over() || (renderer_ != nullptr && !screen_->fades()));
        if (renderer_ == nullptr) {
            render::Device* device = frames_->device();
            if (device == nullptr) {
                return;
            }
            auto made = UiRenderer::create(*device);
            if (!made.has_value()) {
                // The game is seen without it, as it comes.
                leave();
                return;
            }
            renderer_ = std::move(*made);
            renderer_->meanwhile(kLoadingGround);
            frames_->join(*renderer_, kOrder);
        }
        const auto kPlanned = frames_->planned();
        if (!kPlanned.has_value()) {
            return;
        }
        if (place_ != nullptr) {
            if (auto answer = place_->take(); answer.has_value()) {
                take(std::move(*answer));
                place_ = nullptr;
            }
        }
        const auto kWidth = static_cast<float>(kPlanned->first);
        const auto kHeight = static_cast<float>(kPlanned->second);
        const float kScale = std::max(kHeight / 1080, 1.0F);
        const ui::DrawList* drawn = screen_->at(
            frame.now, frames_->loading().left(), frames_->loading().over(), kWidth / kScale, kHeight / kScale, kScale);
        if (drawn == nullptr) {
            leave();
            return;
        }
        renderer_->fade(screen_->strength());
        renderer_->prepare(drawn, [this](std::uint64_t id) {
            const auto kImage = images_.find(id);
            return kImage != images_.end() ? kImage->second : nullptr;
        });
        frames_->ready(*renderer_);
    }

    void stop() noexcept override {
        leave();
    }

private:
    /// The game's picture from here on, its images read and their files let go
    /// of; the engine's own, and why, where the game's cannot be shown.
    void take(world_kest::LoadingPlace::Answer answer) {
        std::map<std::uint64_t, float> shapes;
        std::shared_ptr<const world_kest::LoadingPicture> picture;
        result::Status read;
        if (answer.has_value()) {
            picture = *std::move(answer);
        } else {
            read = std::unexpected<result::Error>{std::move(answer).error()};
        }
        for (std::size_t at = 0; picture != nullptr && at < picture->images.size() && read.has_value(); ++at) {
            read = readImage(picture->images[at], shapes);
        }
        if (!read.has_value()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kUnread,
                         "the game's loading picture cannot be shown: the engine's own bar is",
                         {diagnostics::field("reason", std::string{read.error().description()})});
            images_.clear();
            screen_->shows(nullptr);
            return;
        }
        screen_->shows(picture != nullptr ? std::make_shared<const world_kest::LoadingLayers>(picture->layers)
                                          : nullptr,
                       std::move(shapes));
    }

    result::Status readImage(const std::pair<std::uint64_t, std::string>& image,
                             std::map<std::uint64_t, float>& shapes) {
        RAWFRAME_TRY_ASSIGN(texture::Texture made,
                            texture::decode(std::as_bytes(std::span{image.second.data(), image.second.size()}),
                                            {.maximumSide = world_kest::kMaximumLoadingSide,
                                             .maximumBytes = world_kest::kMaximumLoadingBytes}));
        // It is bound where the UI's shader reads a flat picture.
        if (made.faces != 1 || made.depth != 1) {
            return result::fail(result::ErrorClass::InvalidArgument,
                                texture::kTextureDomain,
                                code(texture::TextureError::BadTexture),
                                "a loading's image is a flat picture");
        }
        const texture::Level& kWhole = made.levels.front();
        shapes.emplace(image.first, static_cast<float>(kWhole.width) / static_cast<float>(kWhole.height));
        images_.emplace(image.first, std::make_shared<const texture::Texture>(std::move(made)));
        return {};
    }

    void leave() noexcept {
        if (renderer_ != nullptr) {
            frames_->leave(*renderer_);
            renderer_.reset();
        }
        if (place_ != nullptr) {
            place_->leave();
            place_ = nullptr;
        }
        images_.clear();
        screen_.reset();
        tell(false);
    }

    void tell(bool covers) noexcept {
        if (covering_ != nullptr) {
            covering_->tell(covers, screen_.has_value() ? screen_->share() : 1);
        }
    }

    diagnostics::Emitter emitter_;
    render::Frames* frames_ = nullptr;
    view::PreviewCamera* preview_ = nullptr;
    view::Covering* covering_ = nullptr;
    /// Until the game's picture is taken from it.
    world_kest::LoadingPlace* place_ = nullptr;
    std::map<std::uint64_t, std::shared_ptr<const texture::Texture>> images_;
    std::unique_ptr<UiRenderer> renderer_;
    std::optional<LoadingScreen> screen_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<LoadingParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerLoading(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.render_canvas_gpu.loading",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "render_canvas_gpu.loading",
        .budgetOwner = "render",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
        .ahead = true,
    });
}

} // namespace rawframe::render_canvas_gpu
