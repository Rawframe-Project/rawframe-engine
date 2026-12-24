// A picture that nothing changes in, drawn by a device that compiles its
// pipelines beside the frames: the frames made before they are there lack the
// UI, and it is drawn once they are, though the UI says it stands and no time
// passes that would draw a window again.

#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/render/device.h"
#include "rawframe/render/frame.h"
#include "rawframe/render/registrar.h"
#include "rawframe/render_canvas_gpu/ui.h"
#include "rawframe/test/device.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/test.h"
#include "rawframe/ui/tree.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#if RAWFRAME_THREADS

using namespace rawframe;

namespace {

/// One box, laid out once.
ui::DrawList oneBox() {
    auto tree = *ui::Tree::create(1);
    const ui::Node kBox = *tree->add(1);
    RAWFRAME_EXPECT(tree->setLayout(kBox, {.width = ui::pixels(32), .height = ui::pixels(32)}).has_value());
    RAWFRAME_EXPECT(tree->setLook(kBox, {.fill = 0xFF0000FF}).has_value());
    RAWFRAME_EXPECT(tree->layOut(kBox, 64, 64).has_value());
    ui::DrawList list;
    RAWFRAME_EXPECT(tree->draw(kBox, 1, list).has_value());
    return list;
}

/// How many frames drew the UI, and in how many iterations it was asked for.
std::uint64_t drawn = 0;
std::uint64_t asked = 0;

/// A UI that never changes: said to be new once, and to stand from then on.
class StandingUi final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        RAWFRAME_TRY_ASSIGN(frames_, context.capability(render::kFrames));
        return {};
    }
    void runHostPhase(composition::HostPhase /*phase*/, const composition::HostFrame& /*frame*/) noexcept override {
        if (renderer_ == nullptr && frames_->device() != nullptr) {
            renderer_ = std::move(*render_canvas_gpu::UiRenderer::create(*frames_->device()));
            frames_->join(*renderer_, 0);
        }
        if (renderer_ == nullptr || !frames_->planned().has_value()) {
            return;
        }
        renderer_->prepare(&list_, {});
        if (asked++ == 0) {
            frames_->ready(*renderer_);
        } else {
            frames_->unchanged(*renderer_);
        }
        drawn = renderer_->statistics().frames;
    }
    void stop() noexcept override {
        if (renderer_ != nullptr) {
            frames_->leave(*renderer_);
            renderer_.reset();
        }
    }

private:
    render::Frames* frames_ = nullptr;
    ui::DrawList list_ = oneBox();
    std::unique_ptr<render_canvas_gpu::UiRenderer> renderer_;
};

result::Result<composition::ParticipantOwner> makeUi(composition::ParticipantContext& context) noexcept {
    auto made = std::make_unique<StandingUi>();
    RAWFRAME_TRY(made->load(context));
    return composition::ParticipantOwner{made.release()};
}

constexpr std::string_view kNeeds[] = {render::kFrames.name};

void registerUi(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.standing_ui",
        .factory = &makeUi,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::Present),
    });
}

} // namespace

RAWFRAME_TEST(AUiThatStandsIsDrawnOnceItsPipelinesAreThere) {
    if (test::opened() == nullptr) {
        return;
    }
    constexpr std::array<composition::RegistrarEntry, 2> kRegistrars = {
        composition::RegistrarEntry{"render", &render::registerParticipants, render::kScopes},
        composition::RegistrarEntry{"test", &registerUi, render::kScopes}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kRegistrars,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(5)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value() && problems.empty());
    const auto kConfiguration = composition::Configuration::parse(
        "render.device = any\nrender.offscreen = true\nrender.width = 64\nrender.height = 64\nrender.read_every = 0\n");
    RAWFRAME_EXPECT(kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    // Both workers wait here, so nothing is compiled until they are let go.
    execution::Executor workers{{.kind = execution::ExecutorKind::BlockingIo, .workers = 2}};
    constexpr execution::OwnerId kOwner{0xF00D};
    std::atomic<bool> released = false;
    RAWFRAME_EXPECT(workers.admitOwner(kOwner, {.maximumPendingTasks = 2}).has_value());
    for (int worker = 0; worker < 2; ++worker) {
        RAWFRAME_EXPECT(workers
                            .submit(kOwner,
                                    execution::Priority::Normal,
                                    [&released]() noexcept {
                                        while (!released) {
                                            std::this_thread::yield();
                                        }
                                    })
                            .has_value());
    }
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &workers,
                                                                   .configuration = &*kConfiguration}};
    RAWFRAME_EXPECT(composition.start().has_value());
    std::uint64_t iteration = 0;
    const auto kRun = [&](std::uint64_t until) {
        for (int tries = 0; tries < 5000 && asked < until; ++tries) {
            const composition::HostFrame kFrame{.iteration = ++iteration, .now = {}};
            composition.runHostPhase(composition::HostPhase::PlatformPoll, kFrame);
            composition.runHostPhase(composition::HostPhase::Present, kFrame);
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
    };
    kRun(5);
    RAWFRAME_EXPECT(asked == 5 && drawn == 0);
    released = true;
    for (int tries = 0; tries < 60 && drawn == 0; ++tries) {
        kRun(asked + 100);
    }
    // Drawn, and then no more: what stands is not drawn again.
    const std::uint64_t kDrawn = drawn;
    kRun(asked + 50);
    RAWFRAME_EXPECT(kDrawn > 0 && drawn <= kDrawn + 1);
    composition.stop();
}

#endif
