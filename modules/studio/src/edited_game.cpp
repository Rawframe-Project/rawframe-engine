#include "edited_game.h"

#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/game_content/registrar.h"
#include "rawframe/physics2d/registrar.h"
#include "rawframe/physics3d/registrar.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene/registrar.h"
#include "rawframe/render_scene_gpu/registrar.h"
#include "rawframe/studio/errors.h"
#include "rawframe/view/control.h"
#include "rawframe/view/tooling.h"
#include "rawframe/world_animation/registrar.h"
#include "rawframe/world_kest/registrar.h"
#include "rawframe/world_replication/registrar.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_tooling/preview.h"
#include "rawframe/world_tooling/registrar.h"
#include "viewport_pace.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rawframe::studio {

namespace {

/// The game's runtime set, each module's own registrar: what a client
/// draws its World with, the World kept here instead of mirrored, and the
/// tooling the session's preview speaks to, in this process with no
/// socket, as it would to a client's and a server's endpoints.
constexpr std::array<composition::RegistrarEntry, 10> kGameRegistrars = {
    composition::RegistrarEntry{"game_content", &game_content::registerParticipants, game_content::kScopes},
    composition::RegistrarEntry{"physics2d", &physics2d::registerParticipants, physics2d::kScopes},
    composition::RegistrarEntry{"physics3d", &physics3d::registerParticipants, physics3d::kScopes},
    composition::RegistrarEntry{"world_kest", &world_kest::registerParticipants, world_kest::kScopes},
    composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
    composition::RegistrarEntry{"world_replication", &world_replication::registerLocalView, world_replication::kScopes},
    composition::RegistrarEntry{"world_animation", &world_animation::registerParticipants, world_animation::kScopes},
    composition::RegistrarEntry{"render_scene", &render_scene::registerParticipants, render_scene::kScopes},
    composition::RegistrarEntry{"render_scene_gpu", &render_scene_gpu::registerParticipants, render_scene_gpu::kScopes},
    composition::RegistrarEntry{"world_tooling", &world_tooling::registerParticipants, world_tooling::kScopes},
};

/// What the game's set is lent: Studio's frames, which its scene draws
/// into first, the preview camera it is seen through, the preview's
/// tooling over that camera, which its endpoint answers with, and where
/// that endpoint is reached in this process.
constexpr std::string_view kLentWithFrames[] = {render::kFrames.name,
                                                view::kPreviewCamera.name,
                                                world_tooling::kPreviewer.name,
                                                world_tooling::kDirectTooling.name};
constexpr std::string_view kLentAlone[] = {
    view::kPreviewCamera.name, world_tooling::kPreviewer.name, world_tooling::kDirectTooling.name};

constexpr diagnostics::EventIdentity kPaced{"studio", "edited_viewport_pace"};

constexpr std::string_view kProvided[] = {kEditedGame.name};
constexpr std::string_view kMaybe[] = {render::kFrames.name};

/// The game's set stops within this, its participants' budgets together
/// (its saves' a second, its content's and checkpoints' half a second
/// each, its scene's a quarter, and the rest's tenths: 3.19 seconds), and the participant within a
/// little more. It serves no socket, so no transport's stop is among them.
constexpr auto kGameStopBudget = execution::MonotonicDuration::fromMilliseconds(3300);
constexpr auto kStopBudget = execution::MonotonicDuration::fromMilliseconds(3400);

/// Every phase, as the game's set runs in each.
constexpr auto kEveryPhase = static_cast<std::uint16_t>((1U << composition::kHostPhaseCount) - 1U);

class EditedGameParticipant final : public composition::Participant, public EditedGame {
public:
    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == kEditedGame.name) {
            return composition::provideAs<EditedGame>(*this);
        }
        return {};
    }

    result::Status load(composition::ParticipantContext& context) {
        context_ = &context;
        if (context.has(render::kFrames.name)) {
            RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        }
        return {};
    }

    result::Status open(const EditedGameSettings& settings) override {
        close();
        // An editor's World: nothing plays, and the scenes the session
        // writes reach it as a running server's do, its sources looked at
        // ten times a second at Studio's 60 iterations. Kept however far
        // behind a busy machine leaves it: an author's view, not a
        // player's game.
        std::string text = "kest.game = " + settings.game.generic_string() +
                           "\nworld.edited = true\nkest.reload_every = 6\nworld.overload_ms = 0\n";
        std::error_code error;
        if (!settings.content.empty() &&
            std::filesystem::is_regular_file(settings.content / "content.manifest", error)) {
            // Studio cooks into it as the author works.
            text += "content.root = " + settings.content.generic_string() + "\ncontent.recooked = true\n";
        }
        text += settings.settings;
        auto configuration = composition::Configuration::parse(text);
        if (!configuration.has_value()) {
            return std::unexpected<result::Error>{std::move(configuration).error()};
        }
        auto game = std::make_unique<Game>();
        game->configuration.emplace(std::move(*configuration));
        const std::span<const std::string_view> kLent = frames_ != nullptr
                                                            ? std::span<const std::string_view>{kLentWithFrames}
                                                            : std::span<const std::string_view>{kLentAlone};
        std::vector<composition::Problem> problems;
        auto plan = composition::compose(composition::CompositionRequest{.registrars = kGameRegistrars,
                                                                         .role = composition::TargetRole::Tool,
                                                                         .lent = kLent,
                                                                         .shutdownBudget = kGameStopBudget},
                                         problems);
        if (!plan.has_value()) {
            // The plan's own error says only that it was refused: what
            // refused it is in its problems, said where Studio says why.
            std::string why = "the edited game's set cannot be composed:";
            for (const composition::Problem& kProblem : problems) {
                why += " " + kProblem.subject + ": " + kProblem.detail + ";";
            }
            return std::unexpected<result::Error>{
                result::fail(result::ErrorClass::Unavailable, kStudioDomain, code(StudioError::PlayFailed), why)
                    .error()};
        }
        game->plan.emplace(std::move(*plan));
        game->lending.push_back(
            composition::LentCapability{view::kPreviewCamera.name, composition::provideAs(previewer_.camera)});
        game->lending.push_back(composition::LentCapability{
            world_tooling::kPreviewer.name, composition::provideAs<world_tooling::Previewer>(previewer_)});
        game->lending.push_back(
            composition::LentCapability{world_tooling::kDirectTooling.name, composition::provideAs(direct_)});
        if (frames_ != nullptr) {
            game->lending.push_back(
                composition::LentCapability{render::kFrames.name, composition::provideAs(*frames_)});
        }
        game->composition.emplace(*game->plan,
                                  composition::HostServices{.clock = &context_->clock(),
                                                            .scope = &context_->scope(),
                                                            .cpu = context_->cpuExecutor(),
                                                            .blockingIo = context_->blockingIoExecutor(),
                                                            .emitter = context_->emitter(),
                                                            .configuration = &*game->configuration,
                                                            .files = context_->heldFiles(),
                                                            .lent = game->lending});
        RAWFRAME_TRY(game->composition->start());
        game_ = std::move(game);
        return {};
    }

    void close() noexcept override {
        if (game_ != nullptr) {
            game_->composition->stop();
            game_.reset();
            // What its viewport took while it ran, for the run's records
            // and the edit viewport's benchmark.
            const ViewportPaceSummary kPace = pace_.summary();
            context_->emitter().log(diagnostics::Severity::Info,
                                    kPaced,
                                    "how the edited game's viewport kept up",
                                    {diagnostics::field("iterations", kPace.iterations),
                                     diagnostics::field("iterationMedianUs", kPace.iterationMedianUs),
                                     diagnostics::field("iterationP95Us", kPace.iterationP95Us),
                                     diagnostics::field("flights", kPace.flights),
                                     diagnostics::field("submittedMedianUs", kPace.submittedMedianUs),
                                     diagnostics::field("submittedP95Us", kPace.submittedP95Us),
                                     diagnostics::field("doneMedianUs", kPace.doneMedianUs),
                                     diagnostics::field("doneP95Us", kPace.doneP95Us),
                                     diagnostics::field("doneMostUs", kPace.doneMostUs)});
            pace_ = ViewportPace{};
        }
    }

    [[nodiscard]] bool running() const noexcept override {
        return game_ != nullptr;
    }

    [[nodiscard]] view::PreviewCamera& camera() noexcept override {
        return previewer_.camera;
    }

    world_tooling::DirectTooling& direct() noexcept override {
        return direct_;
    }

    bool steer(const world_tooling::WindowInput& input, view::ViewSize size) override {
        steered_ = size;
        const view::Steering kBefore = previewer_.camera.steering();
        const bool kTaken = control_.take(previewer_.camera, input, size);
        // What turns, pans, orbits or wheels the view is a flight, timed to
        // the frame that shows it.
        const view::Steering& kAfter = previewer_.camera.steering();
        if (context_ != nullptr && (kAfter.turn != kBefore.turn || kAfter.pan != kBefore.pan ||
                                    kAfter.orbit != kBefore.orbit || kAfter.wheel != kBefore.wheel)) {
            pace_.moved(context_->clock().now());
        }
        return kTaken;
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (game_ == nullptr) {
            return;
        }
        // Flown by what the viewport's input asked, before the scene is
        // extracted: the view moves in the frame this iteration draws.
        if (phase == composition::HostPhase::PresentationExtract) {
            const double kSeconds =
                flown_.has_value() ? static_cast<double>((frame.now - *flown_).nanoseconds) / 1e9 : 0.0;
            flown_ = frame.now;
            previewer_.camera.fly(kSeconds, static_cast<double>(steered_.height));
        }
        game_->composition->runHostPhase(phase, frame);
        if (phase == composition::HostPhase::FrameEnd && frames_ != nullptr) {
            pace_.ended(frame.now, context_->clock().now(), frames_->pace());
        }
    }

    void stop() noexcept override {
        close();
    }

private:
    /// A running game's set, held at one address: its composition holds
    /// its plan, its configuration and what it is lent.
    struct Game {
        std::optional<composition::Configuration> configuration;
        std::optional<composition::Plan> plan;
        std::vector<composition::LentCapability> lending;
        std::optional<composition::Composition> composition;
    };

    composition::ParticipantContext* context_ = nullptr;
    render::Frames* frames_ = nullptr;
    /// The preview camera and the tooling over it, kept from game to game:
    /// a view moved stays where it was moved.
    view::PreviewTooling previewer_;
    /// Where its tooling is reached in this process, kept from game to
    /// game: its participant reaches it as it starts and lets go as it
    /// stops, so it outlives every link the session holds.
    world_tooling::DirectTooling direct_;
    /// Steered as an editor's viewport camera is flown, the viewport last
    /// `steered_` large; when it was last flown.
    view::PreviewControl control_{true};
    view::ViewSize steered_{.width = 1280, .height = 720};
    std::optional<execution::MonotonicInstant> flown_;
    /// How its viewport keeps up while a game runs.
    ViewportPace pace_;
    std::unique_ptr<Game> game_;
};

result::Result<composition::ParticipantOwner> makeEditedGame(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<EditedGameParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerEditedGame(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.studio.edited_game",
        .factory = &makeEditedGame,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        // Handed on to the game's set, whose content, saves and
        // checkpoints read and write files and whose World works on the
        // CPU's workers.
        .executor = {.cpu = true, .blockingIo = true, .quota = {.maximumPendingTasks = 64}},
        .lifecycle = {.stopBudget = kStopBudget},
        .observabilityIdentity = "studio.edited_game",
        .budgetOwner = "ui",
        .hostPhases = kEveryPhase,
    });
}

} // namespace rawframe::studio
