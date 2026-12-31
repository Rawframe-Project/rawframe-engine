// rawframe.render_scene_gpu.drawing composed over a scene and frames of
// the test's own: it takes every iteration's frames while the view's
// picture stands, so a burst in a render texture is drawn once; one whose
// frame was not planned is in the next; and so while a tool's frame is drawn in
// place of the view's. A tool's frame is captured once it is whole, or never.
// A material's program that the device refuses is said once. Skips where no
// adapter answers, unless RAWFRAME_REQUIRE_GPU is set.

#include "fixture.h"
#include "rawframe/composition/composition.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/diagnostics/sink.h"
#include "rawframe/material/material.h"
#include "rawframe/particles/particles.h"
#include "rawframe/render/frame.h"
#include "rawframe/render_scene/frames.h"
#include "rawframe/render_scene_gpu/captures.h"
#include "rawframe/render_scene_gpu/registrar.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::scene_fixture;

namespace {

/// The frames a device makes: one each iteration unless told not to, drawn
/// by all that joined it, in their order.
class PlannedFrames final : public render::Frames {
public:
    explicit PlannedFrames(render::Device& device)
        : device_(&device), framer_(std::move(*render::Framer::create(device))) {
    }

    /// The iteration's frame, drawn whole.
    void draw() {
        RAWFRAME_EXPECT(framer_->make(joined_.recorders(), {.width = kSide, .height = kSide}).has_value());
        RAWFRAME_EXPECT(framer_->finish(kFrameWait).has_value());
    }

    render::Device* device() noexcept override {
        return device_;
    }
    bool resting(const composition::HostFrame& /*frame*/) noexcept override {
        return false;
    }
    std::optional<std::pair<std::uint32_t, std::uint32_t>> planned() noexcept override {
        return plans ? std::optional{std::pair{kSide, kSide}} : std::nullopt;
    }
    std::optional<std::pair<std::uint32_t, std::uint32_t>> plannedPanel() noexcept override {
        return std::nullopt;
    }
    std::span<const render::FrameTarget::Aside> plannedAsides() noexcept override {
        return {};
    }
    void join(render::FrameRecorder& recorder, std::uint32_t order) override {
        joined_.join(recorder, order);
    }
    void joinLast(render::FrameRecorder& recorder) override {
        joined_.joinLast(recorder);
    }
    void leave(render::FrameRecorder& recorder) noexcept override {
        joined_.leave(recorder);
    }
    void ready(render::FrameRecorder& /*recorder*/) noexcept override {
    }
    void unchanged(render::FrameRecorder& /*recorder*/) noexcept override {
        ++stood;
    }
    void lacks(const render::Lacking& lacking) noexcept override {
        waited += lacking.things > 0 ? 1 : 0;
        views += 1;
    }
    const render::Loading& loading() const noexcept override {
        return loading_;
    }
    render::FramePace pace() const noexcept override {
        return {};
    }
    std::uint32_t lost() const noexcept override {
        return 0;
    }
    void timePasses(bool /*timed*/) noexcept override {
    }
    std::span<const render::PassTime> passTimes() const noexcept override {
        return {};
    }

    bool plans = true;
    std::uint64_t stood = 0;
    std::uint64_t waited = 0;
    std::uint64_t views = 0;

private:
    render::Loading loading_;
    render::Device* device_;
    std::unique_ptr<render::Framer> framer_;
    render::RecorderOrder joined_;
};

/// A mesh whose upload takes more than one frame, and a texture the scene gives
/// anew each time it is asked for it, so no frame that samples it is ever whole.
constexpr std::uint64_t kLarge = 0xB1;
constexpr std::uint64_t kNeverTheSame = 0xB2;

/// A tool's frame of a box of `mesh` that glows in no other light, its color
/// `texture`'s.
render_scene::SceneFrame glowing(std::uint64_t mesh, std::uint64_t texture) {
    render_scene::SceneFrame frame = looking();
    frame.shadows.count = 0;
    frame.lights.sun = frame.lights.sky = frame.lights.ground = {0, 0, 0};
    render_scene::MaterialBlob glows = render_scene::noMaterial();
    glows[8] = 1000;
    frame.draws = {box(4, 1.5F, {1, 1, 1, 1}, mesh)};
    frame.draws.front().material = 1;
    frame.materials = {render_scene::noMaterial(), glows};
    frame.textures.resize(2);
    frame.textures[1].base.id = texture;
    return frame;
}

/// A view that shows nothing moving, and a render texture whose view sees
/// an emitter.
class StillScene final : public render_scene::SceneFrames {
public:
    /// The next iteration's frames.
    void queue() {
        took = false;
        particles_.update(seen_.particles,
                          emitters,
                          {},
                          {},
                          {},
                          particles::Viewer{.sees =
                                                [](const particles::Vector&, float) {
                                                    return true;
                                                }},
                          {},
                          {},
                          1.0F / 128);
        textures_[0].frame = &seen_;
    }

    const render_scene::SceneFrame* queued() const noexcept override {
        return queues ? &still_ : nullptr;
    }
    bool idle() const noexcept override {
        return hasNoModels;
    }
    bool seen() const noexcept override {
        return hasPlayer;
    }
    world_replication::Joining joining() const noexcept override {
        return {};
    }
    std::span<const render_scene::TextureFrame> textureFrames() const noexcept override {
        return textures_;
    }
    std::span<const render_scene::RegionFrame> regionFrames() const noexcept override {
        return regions_;
    }
    std::span<const render_scene::EyeFrame> eyeFrames() const noexcept override {
        return {};
    }
    void restsWhen(std::function<bool(const composition::HostFrame&)> /*resting*/) override {
    }
    void whenChosen(std::function<void(const render_scene::SceneFrame&)> /*chosen*/) override {
    }
    void lostWhen(std::function<std::uint32_t()> /*lost*/) override {
    }
    void taken() noexcept override {
        took = true;
    }
    std::array<std::uint8_t, 3> bars() const noexcept override {
        return {};
    }
    float renderScale() const noexcept override {
        return 1;
    }
    void paced(execution::MonotonicDuration /*atLeast*/,
               execution::MonotonicDuration /*atMost*/,
               execution::MonotonicDuration /*budget*/) noexcept override {
    }
    void missed(std::uint64_t /*id*/) noexcept override {
    }
    std::uint32_t width() const noexcept override {
        return kSide;
    }
    std::uint32_t height() const noexcept override {
        return kSide;
    }
    void resize(std::uint32_t /*width*/, std::uint32_t /*height*/) noexcept override {
    }
    const render_scene::SceneFrame* queueFrom(const render_scene::SceneCamera& /*camera*/) noexcept override {
        return nullptr;
    }
    void hold(bool /*holds*/) noexcept override {
    }

    std::optional<std::uint64_t> reading() const noexcept override {
        return std::nullopt;
    }
    std::span<const render_scene::LightInstance> lamps() const noexcept override {
        return {};
    }

    std::span<const render_scene::ProbeInstance> probes() const noexcept override {
        return {};
    }
    std::shared_ptr<const mesh::Mesh> mesh(std::uint64_t id) const override {
        return id == kLarge ? large_ : render_scene::engineMesh(id);
    }
    std::uint64_t textureBytes() const noexcept override {
        return 0;
    }
    std::optional<mesh::Extent> extent(std::uint64_t id) const override {
        const auto kMesh = mesh(id);
        return kMesh != nullptr ? std::optional{mesh::extentOf(*kMesh)} : std::nullopt;
    }
    std::vector<mesh::Extent> extents() const override {
        return {};
    }
    void sent(std::uint64_t /*id*/) noexcept override {
    }
    void needs(std::uint64_t /*id*/) override {
    }
    std::shared_ptr<const texture::Texture> texture(std::uint64_t id) const override {
        return id == kNeverTheSame ? cubeOf({}) : nullptr;
    }

    /// The view's frame, whose box is drawn by a program of no shader at all,
    /// a material's of the identity `id`, linked with `linked`; as a split
    /// player's with `region`.
    void refuse(std::uint64_t id, bool region = false, base::Bits128 linked = render_scene_gpu::programScene()) {
        auto made = std::make_shared<material::ProgramMaterial>();
        made->scene = linked;
        for (std::size_t driver = 0; driver < material::kProgramContainers; ++driver) {
            made->containers.at(driver) = made->shadows.at(driver) = std::vector<std::byte>(64, std::byte{0x5A});
        }
        still_.draws = {box(4, 1, {1, 1, 1, 1})};
        still_.materials = {render_scene::noMaterial()};
        still_.programs = {std::move(made)};
        still_.materialIds = {id};
        regions_.clear();
        if (region) {
            regions_.push_back({.width = kSide, .height = kSide, .frame = &still_});
        }
    }

    std::vector<particles::EmitterInstance> emitters;
    bool hasPlayer = true;
    bool queues = true;
    bool hasNoModels = false;
    /// Whether this iteration's frames were taken.
    bool took = false;

    /// The particles this iteration's frame of the render texture holds.
    [[nodiscard]] std::size_t held() const noexcept {
        return seen_.particles.records.size();
    }

private:
    /// A box with more vertices than one frame uploads, none of them drawn.
    static std::shared_ptr<const mesh::Mesh> larger() {
        auto made = std::make_shared<mesh::Mesh>(*render_scene::engineMesh(render_scene::kBox));
        const std::size_t kVertices = render::kFrameUploadBytes / sizeof(mesh::Vector3);
        made->positions.resize(kVertices, made->positions.front());
        made->shading.resize(kVertices, made->shading.front());
        return made;
    }

    std::shared_ptr<const mesh::Mesh> large_ = larger();
    particles::Particles particles_;
    render_scene::SceneFrame still_ = looking();
    render_scene::SceneFrame seen_ = looking();
    std::vector<render_scene::RegionFrame> regions_;
    std::array<render_scene::TextureFrame, 1> textures_ = {
        render_scene::TextureFrame{.id = 0xd1, .width = 32, .height = 32}};
};

/// The materials whose refused programs were told of, one after another, and
/// how many of another engine's scene were, each time that was told.
class Refusals final : public diagnostics::Sink {
public:
    void accept(const diagnostics::Record& record) noexcept override {
        if (record.identity.code == "scene_programs_of_another_scene") {
            for (const diagnostics::Field& kField : record.fields) {
                if (kField.key.text == "materials") {
                    strangers.push_back(kField.value.integer);
                }
            }
        }
        if (record.identity.code != "scene_program_refused") {
            return;
        }
        for (const diagnostics::Field& kField : record.fields) {
            if (kField.key.text == "material") {
                told += std::string{kField.value.text} + " ";
            }
        }
    }
    std::string told;
    std::vector<std::int64_t> strangers;
};

/// The participant's captures, found through one of the test's own.
render_scene_gpu::SceneCaptures* captures = nullptr;

constexpr std::string_view kNeeds[] = {render_scene_gpu::kSceneCaptures.name};

result::Result<composition::ParticipantOwner> makeReader(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(captures, context.capability(render_scene_gpu::kSceneCaptures));
    struct Reader final : composition::Participant {};
    return composition::ParticipantOwner{new Reader{}};
}

void registerReader(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.captures_reader",
        .factory = &makeReader,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 2> kRegistrars = {
    composition::RegistrarEntry{"render_scene_gpu", &render_scene_gpu::registerParticipants, render_scene_gpu::kScopes},
    composition::RegistrarEntry{"test", &registerReader, render_scene_gpu::kScopes},
};

} // namespace

RAWFRAME_TEST(AStandingViewsFramesAreTakenSoATexturesBurstSpawnsOnce) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    PlannedFrames planned{*kDevice};
    StillScene scene;
    scene.emitters = {
        particles::EmitterInstance{.entity = {.slot = 1, .generation = 1},
                                   .emitter = {.lifetime = 1, .sizeStart = 0.1F, .sizeEnd = 0.1F, .burstCount = 10},
                                   .position = {0, 0, -5}}};
    constexpr std::string_view kLent[] = {render::kFrames.name, render_scene::kSceneFrames.name};
    const std::array<composition::LentCapability, 2> kLending = {
        composition::LentCapability{render::kFrames.name, composition::provideAs<render::Frames>(planned)},
        composition::LentCapability{render_scene::kSceneFrames.name,
                                    composition::provideAs<render_scene::SceneFrames>(scene)}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{
            .registrars = kRegistrars, .lent = kLent, .shutdownBudget = execution::MonotonicDuration::fromSeconds(1)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value() && problems.empty());
    if (!kPlan.has_value()) {
        return;
    }
    Refusals refusals;
    std::array<diagnostics::Sink*, 1> sinks{&refusals};
    diagnostics::Router router{diagnostics::RouterSettings{.minimumSeverity = diagnostics::Severity::Warning}, sinks};
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .emitter = router.emitter(),
                                                                   .lent = kLending}};
    RAWFRAME_EXPECT(composition.start().has_value() && captures != nullptr);
    std::uint64_t iteration = 0;
    execution::MonotonicInstant now;
    // The particles in the last of `frames` iterations' frames, and whether
    // the device took every one.
    const auto kRun = [&](int frames) {
        bool took = true;
        for (int frame = 0; frame < frames; ++frame) {
            scene.queue();
            composition.runHostPhase(composition::HostPhase::Present,
                                     composition::HostFrame{.iteration = ++iteration, .now = now});
            took = took && scene.took;
            if (planned.plans) {
                planned.draw();
            }
        }
        return std::pair{scene.held(), took};
    };
    // An iteration that queues no frame is waited for as well, for want of a
    // device or while it is busy; a game that never queues one is not.
    planned.plans = scene.queues = false;
    static_cast<void>(kRun(1));
    RAWFRAME_EXPECT(planned.waited == 1);
    scene.hasNoModels = true;
    static_cast<void>(kRun(1));
    RAWFRAME_EXPECT(planned.waited == 1);
    scene.hasNoModels = false;
    planned.plans = scene.queues = true;
    // Drawn until its pipelines are made, the view's picture stands: taken
    // all the same.
    for (int frame = 0; frame < 1000 && planned.stood == 0; ++frame) {
        RAWFRAME_EXPECT(kRun(1).second);
    }
    RAWFRAME_EXPECT(kRun(8) == (std::pair{std::size_t{0}, true}) && planned.stood > 0);
    // The frames before the scene was drawn waited for it, none since; and
    // each does whose World is not seen.
    const std::uint64_t kWaited = planned.waited;
    RAWFRAME_EXPECT(kWaited > 0 && kRun(8).second && planned.waited == kWaited);
    scene.hasPlayer = false;
    RAWFRAME_EXPECT(kRun(3).second && planned.waited == kWaited + 3);
    scene.hasPlayer = true;
    ++scene.emitters[0].emitter.bursts;
    RAWFRAME_EXPECT(kRun(8) == (std::pair{std::size_t{10}, true}));
    // No frame planned: not taken, and the burst is in the next that is.
    planned.plans = false;
    ++scene.emitters[0].emitter.bursts;
    RAWFRAME_EXPECT(!kRun(3).second);
    planned.plans = true;
    RAWFRAME_EXPECT(kRun(4) == (std::pair{std::size_t{20}, true}));
    // A box whose material's program the device refuses, for many frames;
    // then another's in its place, and one of a split player's view.
    RAWFRAME_EXPECT(refusals.told.empty());
    scene.refuse(0xA1);
    RAWFRAME_EXPECT(kRun(8) == (std::pair{std::size_t{20}, true}) && refusals.told == "00000000000000a1 ");
    scene.refuse(0xA2);
    static_cast<void>(kRun(8));
    // A split's views are judged in place of the window's own.
    scene.refuse(0xA3, true);
    const std::uint64_t kViews = planned.views;
    static_cast<void>(kRun(8));
    RAWFRAME_EXPECT(planned.views == kViews + 8);
    RAWFRAME_EXPECT(refusals.told == "00000000000000a1 00000000000000a2 00000000000000a3 ");
    // Two linked with another engine's scene, one frame after the other: told
    // once, together, as what they are.
    RAWFRAME_EXPECT(refusals.strangers.empty());
    scene.refuse(0xA4, false, {.high = 1, .low = 2});
    static_cast<void>(kRun(1));
    scene.refuse(0xA5, false, {.high = 1, .low = 2});
    static_cast<void>(kRun(8));
    scene.refuse(0xA6, false, {.high = 1, .low = 2});
    static_cast<void>(kRun(8));
    RAWFRAME_EXPECT(refusals.strangers == std::vector<std::int64_t>{2} && !refusals.told.contains("a4"));
    scene.refuse(0xA3);
    // A tool's frame in place of the view's: the render texture's is taken.
    RAWFRAME_EXPECT(captures != nullptr && captures->capture(looking()));
    ++scene.emitters[0].emitter.bursts;
    RAWFRAME_EXPECT(kRun(4) == (std::pair{std::size_t{30}, true}));
    // Its light is read, and the next is of a mesh whose upload takes more
    // than a frame: it shows the mesh all the same. One that never has all it
    // draws with is given up, and the next is captured as ever.
    const auto kCaptured = [&] {
        auto taken = captures->captured();
        for (int second = 0; second < 130 && taken.has_value() && !taken->has_value(); ++second) {
            static_cast<void>(kRun(1));
            now = now + execution::MonotonicDuration::fromSeconds(1);
            taken = captures->captured();
        }
        return taken;
    };
    RAWFRAME_EXPECT(kCaptured().value_or(std::nullopt).has_value());
    for (const auto& [kMesh, kTexture] : {std::pair{kLarge, std::uint64_t{0}},
                                          std::pair{render_scene::kBox, kNeverTheSame},
                                          std::pair{render_scene::kBox, std::uint64_t{0}}}) {
        RAWFRAME_EXPECT(captures->capture(glowing(kMesh, kTexture)));
        const auto kTaken = kCaptured();
        RAWFRAME_EXPECT(kTaken.has_value() == (kTexture == 0));
        if (kTexture == 0 && kTaken.has_value() && kTaken->has_value()) {
            const float kLight = (*kTaken)->light[((std::size_t{kSide} / 2 * kSide) + (kSide / 2)) * 3];
            std::printf("captured %.0f\n", static_cast<double>(kLight));
            RAWFRAME_EXPECT(kLight > 900);
        }
    }
    composition.stop();
    captures = nullptr;
}
