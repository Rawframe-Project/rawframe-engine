#include "loading_participant.h"

#include "rawframe/composition/composition.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_canvas_gpu/loading.h"
#include "rawframe/render_canvas_gpu/ui.h"
#include "rawframe/view/covering.h"
#include "rawframe/view/preview.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace rawframe::render_canvas_gpu {

namespace {

constexpr std::string_view kMaybe[] = {render::kFrames.name, view::kPreviewCamera.name, view::kCovering.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);
/// Its place in a frame: over the UI.
constexpr std::uint32_t kOrder = 4;

/// Draws how far a game's loading is over everything, from the device's first
/// frame to the game's first whole picture. It starts ahead, so it is there
/// while the game is still read.
class LoadingParticipant final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& settings = context.configuration();
        RAWFRAME_TRY_ASSIGN(const bool kWanted, settings.truth("render.loading_screen", true));
        // Where a device draws a game. A run that keeps its pictures keeps the
        // game's alone.
        const bool kDrawsGame =
            settings.text("render.device").has_value() &&
            (settings.text("kest.game").has_value() || settings.text("kest.game_resource").has_value());
        if (!kWanted || !kDrawsGame || !context.has(render::kFrames.name) ||
            settings.path("render.capture").has_value()) {
            return {};
        }
        RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        if (context.has(view::kPreviewCamera.name)) {
            RAWFRAME_TRY_ASSIGN(preview_, context.capability(view::kPreviewCamera));
        }
        if (context.has(view::kCovering.name)) {
            RAWFRAME_TRY_ASSIGN(covering_, context.capability(view::kCovering));
        }
        screen_.emplace();
        tell(true);
        return {};
    }

    bool showsLoading() const noexcept override {
        return screen_.has_value();
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& frame) noexcept override {
        if (!screen_.has_value()) {
            return;
        }
        // Not on a headset's panel, nor over what an editor looks at: the game
        // is there already when it is played after that.
        if (frames_->plannedPanel().has_value() || (preview_ != nullptr && preview_->looking().has_value())) {
            leave();
            return;
        }
        // From where it fades the player sees what a press lands on.
        tell(!frames_->loading().over());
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
        const auto kWidth = static_cast<float>(kPlanned->first);
        const auto kHeight = static_cast<float>(kPlanned->second);
        const float kScale = std::max(kHeight / 1080, 1.0F);
        const ui::DrawList* drawn = screen_->at(
            frame.now, frames_->loading().left(), frames_->loading().over(), kWidth / kScale, kHeight / kScale, kScale);
        if (drawn == nullptr) {
            leave();
            return;
        }
        renderer_->prepare(drawn, {}, {});
        frames_->ready(*renderer_);
    }

    void stop() noexcept override {
        leave();
    }

private:
    void leave() noexcept {
        if (renderer_ != nullptr) {
            frames_->leave(*renderer_);
            renderer_.reset();
        }
        screen_.reset();
        tell(false);
    }

    void tell(bool covers) noexcept {
        if (covering_ != nullptr) {
            covering_->tell(covers);
        }
    }

    render::Frames* frames_ = nullptr;
    view::PreviewCamera* preview_ = nullptr;
    view::Covering* covering_ = nullptr;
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
