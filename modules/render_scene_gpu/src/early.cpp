#include "early.h"

#include "rawframe/base/files.h"
#include "rawframe/base/platform.h"
#include "rawframe/base/threads.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene/frames.h"

#include <cstdlib>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::render_scene_gpu {

namespace {

constexpr diagnostics::EventIdentity kStatesRefused{"scene", "pipeline_states_refused"};
constexpr diagnostics::EventIdentity kStatesPrewarmed{"scene", "pipeline_states_prewarmed"};
constexpr std::string_view kMaybe[] = {render::kFrames.name};
constexpr std::string_view kProvided[] = {render_scene::kMaterialsAhead.name, kEarlyRenderers.name};
constexpr std::uint32_t kServer = composition::only(composition::TargetRole::DedicatedServer);

/// Makes the scene's renderer once the device is open and the game's materials
/// are read, and asks for their programs' pipelines, while the loading's screen
/// is shown and the rest of the game is still read.
class EarlyParticipant final : public composition::Participant,
                               public render_scene::MaterialsAhead,
                               public EarlyRenderers {
public:
    result::Status load(composition::ParticipantContext& context) {
        if (context.has(render::kFrames.name)) {
            RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        }
#if RAWFRAME_FILE_SYSTEM
        statesPath_ = context.configuration().path("scene.pipeline_states");
#endif
        return {};
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        return {};
    }

    void expect(std::span<const render_scene::SceneMaterial> materials) override {
        const std::lock_guard kLock{mutex_};
        told_.assign(materials.begin(), materials.end());
    }

    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        render::Device* const kDevice = frames_ != nullptr && !done_ ? frames_->device() : nullptr;
        static const bool kLate = std::getenv("RF_LATE") != nullptr; // the trial's alone
        if (kDevice == nullptr || kLate) {
            return;
        }
        if (made_.renderer == nullptr) {
            {
                const std::lock_guard kLock{mutex_};
                materials_.swap(told_);
            }
            if (materials_.empty()) {
                return;
            }
            // One that cannot be made is refused, and told, as the scene is drawn.
            auto made = SceneRenderer::create(*kDevice);
            if (!made.has_value()) {
                done_ = true;
                return;
            }
            device_ = kDevice;
            made_.renderer = std::move(*made);
            if (statesPath_.has_value()) {
                made_.kept = prewarm(*made_.renderer, *statesPath_, emitter_);
            }
        }
        done_ = made_.renderer->expect(materials_);
    }

    EarlyRenderer take(const render::Device& device) noexcept override {
        done_ = true;
        materials_.clear();
        EarlyRenderer taken = std::exchange(made_, {});
        // One of a device that was lost meanwhile draws nothing.
        return &device == device_ ? std::move(taken) : EarlyRenderer{};
    }

    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        if (capability == render_scene::kMaterialsAhead.name) {
            return composition::provideAs<render_scene::MaterialsAhead>(*this);
        }
        if (capability == kEarlyRenderers.name) {
            return composition::provideAs<EarlyRenderers>(*this);
        }
        return {};
    }

    void stop() noexcept override {
        made_ = {};
    }

private:
    render::Frames* frames_ = nullptr;
    std::optional<std::filesystem::path> statesPath_;
    /// Told on the thread that reads the game.
    std::mutex mutex_;
    std::vector<render_scene::SceneMaterial> told_;
    std::vector<render_scene::SceneMaterial> materials_;
    const render::Device* device_ = nullptr;
    EarlyRenderer made_;
    /// Whether nothing more is to be asked for here.
    bool done_ = false;
    diagnostics::Emitter emitter_;
};

result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<EarlyParticipant>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

std::optional<PipelineStates>
prewarm(SceneRenderer& renderer, const std::filesystem::path& path, diagnostics::Emitter& emitter) noexcept {
#if RAWFRAME_FILE_SYSTEM
    const auto kRefused = [&emitter](std::string_view why) {
        emitter.log(diagnostics::Severity::Warning,
                    kStatesRefused,
                    "the last run's pipeline states were not used",
                    {diagnostics::field("reason", std::string{why})});
    };
    std::error_code error;
    const std::uintmax_t kSize = std::filesystem::file_size(path, error);
    if (error) {
        return std::nullopt;
    }
    // One past the bound is not read.
    if (kSize > kMostPipelineStatesBytes) {
        kRefused("the pipeline states are too long");
        return std::nullopt;
    }
    const std::optional<std::string> kText = base::readWholeFile(path);
    if (!kText.has_value()) {
        return std::nullopt;
    }
    auto states = readPipelineStates(*kText);
    if (!states.has_value()) {
        kRefused(states.error().description());
        return std::nullopt;
    }
    if (const result::Status kAsked = renderer.prewarm(*states); !kAsked.has_value()) {
        kRefused(kAsked.error().description());
        return *states;
    }
    emitter.log(diagnostics::Severity::Info,
                kStatesPrewarmed,
                "the last run's pipeline states were asked for as the game loads",
                {diagnostics::field("states", writePipelineStates(*states)),
                 diagnostics::field("effectsAsked", renderer.statistics().effectsPrewarmed)});
    return *states;
#else
    static_cast<void>(renderer);
    static_cast<void>(path);
    static_cast<void>(emitter);
    return std::nullopt;
#endif
}

void registerEarly(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.render_scene_gpu.early",
        .factory = &make,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kProvided,
        .optionalCapabilities = kMaybe,
        .eligibility = {.roles = ~kServer},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .observabilityIdentity = "render_scene_gpu.early",
        .budgetOwner = "render",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
        .ahead = true,
    });
}

} // namespace rawframe::render_scene_gpu
