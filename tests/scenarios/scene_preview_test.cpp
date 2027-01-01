// An editor's World drawn where it is kept: the plaza loaded edited, lent as
// a client's with no player, and its scene queued from where the preview
// looks, as Studio's own viewport draws it. And how a player's camera cuts
// where they jump.

#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/cook/animation.h"
#include "rawframe/cook/audio.h"
#include "rawframe/cook/cook.h"
#include "rawframe/cook/game.h"
#include "rawframe/cook/kest.h"
#include "rawframe/cook/material.h"
#include "rawframe/cook/mesh.h"
#include "rawframe/cook/mod.h"
#include "rawframe/cook/scene.h"
#include "rawframe/cook/text.h"
#include "rawframe/cook/texture.h"
#include "rawframe/diagnostics/record.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/diagnostics/sink.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/time.h"
#include "rawframe/game_content/registrar.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/registrar.h"
#include "rawframe/render_canvas/registrar.h"
#include "rawframe/render_scene/components.h"
#include "rawframe/render_scene/frames.h"
#include "rawframe/render_scene/registrar.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/schema/registry.h"
#include "rawframe/test/executors.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/view/players.h"
#include "rawframe/view/preview.h"
#include "rawframe/view/view.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world_animation/registrar.h"
#include "rawframe/world_kest/registrar.h"
#include "rawframe/world_replication/client_worlds.h"
#include "rawframe/world_replication/registrar.h"
#include "rawframe/world_runtime/registrar.h"
#include "rawframe/world_runtime/simulation.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace rawframe;

namespace {

/// The scene's frames, found through a participant of the test's own.
render_scene::SceneFrames* frames = nullptr;

constexpr std::string_view kNeeds[] = {render_scene::kSceneFrames.name};

result::Result<composition::ParticipantOwner> makeReader(composition::ParticipantContext& context) noexcept {
    RAWFRAME_TRY_ASSIGN(frames, context.capability(render_scene::kSceneFrames));
    struct Reader final : composition::Participant {};
    return composition::ParticipantOwner{new Reader{}};
}

void registerReader(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.scene_reader",
        .factory = &makeReader,
        .scope = composition::LifetimeScope::World,
        .requiredCapabilities = kNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 8> kRegistrars = {
    composition::RegistrarEntry{"game_content", &game_content::registerParticipants, game_content::kScopes},
    composition::RegistrarEntry{"physics3d", &physics3d::registerParticipants, physics3d::kScopes},
    composition::RegistrarEntry{"world_kest", &world_kest::registerParticipants, world_kest::kScopes},
    composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
    composition::RegistrarEntry{"local_view", &world_replication::registerLocalView, world_replication::kScopes},
    composition::RegistrarEntry{"world_animation", &world_animation::registerParticipants, world_animation::kScopes},
    composition::RegistrarEntry{"render_scene", &render_scene::registerParticipants, render_scene::kScopes},
    composition::RegistrarEntry{"test", &registerReader, world_runtime::kScopes},
};

/// The pictures a World named that its game does not declare.
struct Unknown final : diagnostics::Sink {
    void accept(const diagnostics::Record& record) noexcept override {
        for (const diagnostics::Field& kField : record.fields) {
            if (record.identity.code == "picture_unknown" && kField.key.text == "texture") {
                told += std::string{kField.value.text} + " ";
            }
        }
    }
    std::string told;
};

/// How many of the clients below are shown.
std::size_t shownPlayers = 2;

/// Two clients that play side by side, each lent the process's World with the
/// player the test says it has now: a replicating client's World is there from
/// its start to its end, and it is the player that comes and goes with the
/// server.
struct Playing final : composition::Participant, world_replication::ClientWorlds {
    composition::CapabilityObject provide(std::string_view capability) noexcept override {
        return capability == world_replication::kClientWorlds.name ? composition::provideAs<ClientWorlds>(*this)
                                                                   : composition::CapabilityObject{};
    }
    [[nodiscard]] std::size_t clientCount() const noexcept override {
        return owned.size();
    }
    [[nodiscard]] world_replication::ClientView client(std::size_t index) const noexcept override {
        return index < owned.size()
                   ? world_replication::ClientView{.world = simulation->world(), .owned = owned.at(index), .seconds = 0}
                   : world_replication::ClientView{};
    }
    [[nodiscard]] std::optional<std::size_t> playerClient() const noexcept override {
        return 0;
    }
    [[nodiscard]] std::size_t localPlayers() const noexcept override {
        return shownPlayers;
    }

    world_runtime::Simulation* simulation = nullptr;
    std::array<world::EntityHandle, 2> owned{};
};
Playing* playing = nullptr;

constexpr std::string_view kPlayingNeeds[] = {world_runtime::kSimulation.name};
constexpr std::string_view kPlayingProvides[] = {world_replication::kClientWorlds.name};

result::Result<composition::ParticipantOwner> makePlaying(composition::ParticipantContext& context) noexcept {
    auto made = std::make_unique<Playing>();
    RAWFRAME_TRY_ASSIGN(made->simulation, context.capability(world_runtime::kSimulation));
    playing = made.get();
    return composition::ParticipantOwner{made.release()};
}

void registerPlaying(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "test.playing",
        .factory = &makePlaying,
        .scope = composition::LifetimeScope::World,
        .providedCapabilities = kPlayingProvides,
        .requiredCapabilities = kPlayingNeeds,
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(10)},
    });
}

const std::array<composition::RegistrarEntry, 8> kPlayed = {
    composition::RegistrarEntry{"game_content", &game_content::registerParticipants, game_content::kScopes},
    composition::RegistrarEntry{"physics3d", &physics3d::registerParticipants, physics3d::kScopes},
    composition::RegistrarEntry{"world_kest", &world_kest::registerParticipants, world_kest::kScopes},
    composition::RegistrarEntry{"world_runtime", &world_runtime::registerParticipants, world_runtime::kScopes},
    composition::RegistrarEntry{"test", &registerPlaying, world_runtime::kScopes},
    composition::RegistrarEntry{"world_animation", &world_animation::registerParticipants, world_animation::kScopes},
    composition::RegistrarEntry{"render_scene", &render_scene::registerParticipants, render_scene::kScopes},
    composition::RegistrarEntry{"render_canvas", &render_canvas::registerParticipants, render_canvas::kScopes},
};

void registerPlayingReader(composition::ParticipantRegistrar& registrar) noexcept {
    registerPlaying(registrar);
    registerReader(registrar);
}

const std::array<composition::RegistrarEntry, 8> kPlayedAndRead = [] {
    auto made = kPlayed;
    made[4] = composition::RegistrarEntry{"test", &registerPlayingReader, world_runtime::kScopes};
    return made;
}();

void iterate(composition::Composition& composition, std::uint64_t iteration, execution::MonotonicInstant now) {
    for (std::size_t phase = 0; phase < composition::kHostPhaseCount; ++phase) {
        composition.runHostPhase(static_cast<composition::HostPhase>(phase),
                                 composition::HostFrame{.iteration = iteration, .now = now});
    }
}

} // namespace

RAWFRAME_TEST(AnEditorsWorldIsDrawnFromWherePreviewLooks) {
    view::PreviewCamera preview;
    constexpr std::string_view kLent[] = {view::kPreviewCamera.name};
    const std::array<composition::LentCapability, 1> kLending = {
        composition::LentCapability{view::kPreviewCamera.name, composition::provideAs(preview)}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{
            .registrars = kRegistrars, .lent = kLent, .shutdownBudget = execution::MonotonicDuration::fromSeconds(4)},
        problems);
    RAWFRAME_EXPECT(kPlan.has_value());
    for (const composition::Problem& kProblem : problems) {
        std::fprintf(stderr, "problem: %s: %s\n", kProblem.subject.c_str(), kProblem.detail.c_str());
    }
    // The plaza cooked, as Studio cooks a game it opens: its materials are
    // read from its content.
    const std::filesystem::path kBase = test::scratchDirectory("scene_preview");
    std::filesystem::remove_all(kBase);
    static const std::array<cook::Importer, 12> kImporters = {cook::animationImporter(),
                                                              cook::audioImporter(),
                                                              cook::canvasImporter(),
                                                              cook::gameImporter(),
                                                              cook::kestImporter(),
                                                              cook::materialImporter(),
                                                              cook::meshImporter(),
                                                              cook::modImporter(),
                                                              cook::postProcessImporter(),
                                                              cook::sceneImporter(),
                                                              cook::textImporter(),
                                                              cook::textureImporter()};
    const std::filesystem::path kPlaza = std::filesystem::path{RAWFRAME_SAMPLE_GAMES} / "plaza";
    const auto kCooked =
        cook::cookSources(cook::CookRequest{.sources = kPlaza, .output = kBase / "content", .importers = kImporters});
    RAWFRAME_EXPECT(kCooked.has_value() && kCooked->failures.empty());
    const std::string kText = "kest.game = " + (kPlaza / "plaza.game").generic_string() +
                              "\ncontent.root = " + (kBase / "content").generic_string() + "\nworld.edited = true\n";
    const auto kConfiguration = composition::Configuration::parse(kText);
    RAWFRAME_EXPECT(kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration,
                                                                   .lent = kLending}};
    const result::Status kStarted = composition.start();
    RAWFRAME_EXPECT(kStarted.has_value());
    if (!kStarted.has_value()) {
        std::fprintf(stderr,
                     "start: %.*s\n",
                     static_cast<int>(kStarted.error().description().size()),
                     kStarted.error().description().data());
    }
    RAWFRAME_EXPECT(frames != nullptr);
    if (frames == nullptr) {
        composition.stop();
        return;
    }
    // Looked at from above the square, then from beside it: each frame
    // queued is seen from where the preview looks now, with no player.
    const auto kAbove = view::lookingAt({0, 30, 20}, {0, 0, 0}, 1.0F);
    const auto kBeside = view::lookingAt({25, 3, 0}, {0, 2, 0}, 0.8F);
    RAWFRAME_EXPECT(kAbove.has_value() && kBeside.has_value());
    std::uint64_t iteration = 0;
    for (const auto& kLook : {kAbove, kBeside}) {
        preview.look(kLook);
        const render_scene::SceneFrame* queued = nullptr;
        for (int tries = 0; tries < 30 && queued == nullptr; ++tries) {
            clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
            iterate(composition, iteration++, clock.now());
            queued = frames->queued();
        }
        RAWFRAME_EXPECT(queued != nullptr);
        if (queued != nullptr && kLook.has_value()) {
            RAWFRAME_EXPECT(queued->eye == kLook->eye);
        }
    }
    // Placed among an editor's panels, in the middle of a 1280 by 720
    // frame: its view is that part of the frame, shaped as it is.
    preview.placeIn(view::Region{.left = 0.25F, .top = 0.1F, .width = 0.5F, .height = 0.8F}, {18, 19, 23});
    const render_scene::SceneFrame* placed = nullptr;
    for (int tries = 0; tries < 30 && placed == nullptr; ++tries) {
        clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
        iterate(composition, iteration++, clock.now());
        placed = frames->queued();
    }
    RAWFRAME_EXPECT(placed != nullptr);
    RAWFRAME_EXPECT(frames->regionFrames().size() == 1);
    if (!frames->regionFrames().empty()) {
        const render_scene::RegionFrame& kRegion = frames->regionFrames()[0];
        RAWFRAME_EXPECT(kRegion.x == 320 && kRegion.y == 72 && kRegion.width == 640 && kRegion.height == 576);
        RAWFRAME_EXPECT(kRegion.frame == placed);
        // The rest cleared to what lies under the editor's panels.
        RAWFRAME_EXPECT((frames->bars() == std::array<std::uint8_t, 3>{18, 19, 23}));
    }
    // And back over the whole frame.
    preview.placeIn(std::nullopt);
    clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(frames->regionFrames().empty() || frames->regionFrames()[0].width == 0);
    // An iteration that draws nothing queues no frame, and the next one
    // does again.
    RAWFRAME_EXPECT(frames->queued() != nullptr);
    const std::uint64_t kRested = iteration;
    frames->restsWhen([kRested](const composition::HostFrame& frame) {
        return frame.iteration == kRested;
    });
    clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
    iterate(composition, iteration++, clock.now());
    RAWFRAME_EXPECT(frames->queued() == nullptr);
    // It goes on from the frame drawn last, the first here, and begins anew
    // after a long rest, as a covered window's is.
    for (const auto& [kRest, kGoesOn] : {std::pair{17, false}, std::pair{17, true}, std::pair{60'000, false}}) {
        clock.advance(execution::MonotonicDuration::fromMilliseconds(kRest));
        iterate(composition, iteration++, clock.now());
        RAWFRAME_EXPECT(frames->queued() != nullptr);
        if (frames->queued() != nullptr) {
            RAWFRAME_EXPECT(frames->queued()->temporal.history == kGoesOn);
        }
        frames->taken();
    }

    // A mesh of the game's is let go of once a device has it, and read again
    // when one needs it. One that cannot be read is no mesh from then on:
    // nothing waits for it.
    const auto kOfTheGame = [&] {
        for (const render_scene::SceneDraw& kDraw : frames->queued()->draws) {
            frames->sent(kDraw.mesh);
            if (frames->mesh(kDraw.mesh) == nullptr) {
                return kDraw.mesh;
            }
        }
        return std::uint64_t{0};
    };
    const std::uint64_t kMesh = kOfTheGame();
    RAWFRAME_EXPECT(kMesh != 0 && frames->extent(kMesh).has_value());
    const auto kUntil = [&](auto&& done) {
        frames->needs(kMesh);
        while (!done()) {
            clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
            iterate(composition, iteration++, clock.now());
            std::this_thread::yield();
        }
    };
    if (kMesh != 0) {
        kUntil([&] {
            return frames->mesh(kMesh) != nullptr;
        });
        frames->sent(kMesh);
        const std::size_t kKnown = frames->extents().size();
        std::filesystem::remove_all(kBase / "content" / "objects");
        kUntil([&] {
            return !frames->extent(kMesh).has_value();
        });
        RAWFRAME_EXPECT(frames->mesh(kMesh) == nullptr && frames->extents().size() + 1 == kKnown);
    }
    composition.stop();
    frames = nullptr;

    // Where the output is cooked into meanwhile, the revision that is drawn may be
    // gone when it is needed again: it stays, whether or not the new one is followed.
    std::filesystem::remove_all(kBase / "content");
    RAWFRAME_EXPECT(
        cook::cookSources(cook::CookRequest{.sources = kPlaza, .output = kBase / "content", .importers = kImporters})
            .has_value());
    for (const char* const kSetting : {"content.reload_every = 1\n", "content.recooked = true\n"}) {
        const auto kFollowing = composition::Configuration::parse(kText + kSetting);
        RAWFRAME_EXPECT(kFollowing.has_value());
        composition::Composition following{*kPlan,
                                           composition::HostServices{.clock = &clock,
                                                                     .scope = &root,
                                                                     .cpu = &test::cpuExecutor(),
                                                                     .blockingIo = &test::blockingIoExecutor(),
                                                                     .configuration = &*kFollowing,
                                                                     .lent = kLending}};
        RAWFRAME_EXPECT(following.start().has_value() && frames != nullptr);
        if (frames != nullptr) {
            for (int tries = 0; tries < 30 && frames->queued() == nullptr; ++tries) {
                clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
                iterate(following, iteration++, clock.now());
            }
            RAWFRAME_EXPECT(frames->queued() != nullptr && frames->mesh(kMesh) != nullptr);
            frames->sent(kMesh);
            RAWFRAME_EXPECT(frames->mesh(kMesh) != nullptr);
        }
        following.stop();
        frames = nullptr;
    }
    std::filesystem::remove_all(kBase);
}

RAWFRAME_TEST(APlayerThatIsInNoWorldHasNoView) {
    // A game with a model and a sprite, two players side by side.
    const std::filesystem::path kBase = test::scratchDirectory("player_views");
    std::filesystem::remove_all(kBase);
    std::filesystem::create_directories(kBase);
    std::ofstream{kBase / "views.kest", std::ios::binary}
        << "module views\n\nimport rawframe.canvas\nimport rawframe.model\n\n"
           "fn dress(looks: [canvas.Sprite], shapes: [model.Model], glasses: [model.Mirror], "
           "rooms: [model.ReflectionProbe], screens: [model.View]) {\n}\n";
    std::ofstream{kBase / "views.game", std::ios::binary}
        << "program views.kest\n"
           "physics3d\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b01 views.look rawframe.canvas.Sprite\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b02 views.shape rawframe.model.Model\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b03 views.glass rawframe.model.Mirror\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b04 views.room rawframe.model.ReflectionProbe\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b05 views.screen rawframe.model.View\n"
           "rendertexture 00000000000005c7 64 64\n"
           "layout 2 0 0 0.5 1 0.5 0 0.5 1\n";
    view::PlayerViews views;
    views.window({.width = 1280, .height = 720});
    constexpr std::string_view kLent[] = {view::kPlayerViews.name};
    const std::array<composition::LentCapability, 1> kLending = {
        composition::LentCapability{view::kPlayerViews.name, composition::provideAs(views)}};
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kPlayedAndRead,
                                        .lent = kLent,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(4)},
        problems);
    const auto kConfiguration = composition::Configuration::parse(
        "kest.game = " + (kBase / "views.game").generic_string() + "\nscene.render_scale_percent = 50\n");
    RAWFRAME_EXPECT(kPlan.has_value() && kConfiguration.has_value());
    for (const composition::Problem& kProblem : problems) {
        std::fprintf(stderr, "problem: %s: %s\n", kProblem.subject.c_str(), kProblem.detail.c_str());
    }
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    Unknown unknown;
    std::array<diagnostics::Sink*, 1> sinks{&unknown};
    diagnostics::Router router{diagnostics::RouterSettings{.minimumSeverity = diagnostics::Severity::Warning}, sinks};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .emitter = router.emitter(),
                                                                   .configuration = &*kConfiguration,
                                                                   .lent = kLending}};
    const result::Status kStarted = composition.start();
    RAWFRAME_EXPECT(kStarted.has_value() && playing != nullptr);
    if (!kStarted.has_value() || playing == nullptr) {
        std::fprintf(stderr,
                     "start: %.*s\n",
                     static_cast<int>(kStarted.has_value() ? 0 : kStarted.error().description().size()),
                     kStarted.has_value() ? "" : kStarted.error().description().data());
        return;
    }
    // Which of the two players has a view of the scene, and which one of the
    // canvas, after a frame.
    std::uint64_t iteration = 0;
    const auto kViews = [&] {
        clock.advance(execution::MonotonicDuration::fromMilliseconds(17));
        iterate(composition, iteration++, clock.now());
        return std::array<bool, 4>{views.perspective(0).has_value(),
                                   views.perspective(1).has_value(),
                                   views.orthographic(0).has_value(),
                                   views.orthographic(1).has_value()};
    };
    using Seen = std::array<bool, 4>;
    world::World& world = *playing->simulation->world();
    // Admitted by nobody yet; both admitted; the first one's server lost, then
    // the second's; and the first joined anew.
    RAWFRAME_EXPECT((kViews() == Seen{}));
    playing->owned = {*world.create(), *world.create()};
    RAWFRAME_EXPECT((kViews() == Seen{true, true, true, true}));
    // At half of its pixels each way a view has half the lines of its region, by
    // which what is far off is chosen.
    RAWFRAME_EXPECT(frames != nullptr && frames->regionFrames().size() == 2);
    for (const render_scene::RegionFrame& region :
         frames != nullptr ? frames->regionFrames() : std::span<const render_scene::RegionFrame>{}) {
        RAWFRAME_EXPECT(region.height == 720 && region.frame != nullptr &&
                        std::abs((region.frame->halfLine * region.frame->projection[5] * 360) - 1) < 0.001F);
    }
    RAWFRAME_EXPECT(world.destroy(playing->owned[0]).has_value());
    RAWFRAME_EXPECT((kViews() == Seen{false, true, false, true}));
    playing->owned[1] = {};
    RAWFRAME_EXPECT((kViews() == Seen{}));
    playing->owned[0] = *world.create();
    RAWFRAME_EXPECT((kViews() == Seen{true, false, true, false}));
    // A room high over what the first one looks at is not in its view, so its
    // picture is not asked for, until a pool below shows it.
    constexpr auto kShape = schema::ComponentTypeId::fromText("9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b02");
    constexpr auto kGlass = schema::ComponentTypeId::fromText("9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b03");
    constexpr auto kRoom = schema::ComponentTypeId::fromText("9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b04");
    constexpr auto kScreen = schema::ComponentTypeId::fromText("9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b05");
    const auto kPlace = [&world](world::EntityHandle entity, double y, double z) {
        RAWFRAME_EXPECT(
            world.insert(entity, *world.registry().key<physics3d::Pose3D>(), {.y = y, .z = z, .qw = 1}).has_value());
        return entity;
    };
    const auto kGive = [&world](world::EntityHandle entity, schema::ComponentTypeId id, auto value) {
        RAWFRAME_EXPECT(world.insertErased(entity, *world.registry().find(id), &value).has_value());
    };
    render_scene::ReflectionProbe room{.halfX = 1, .halfY = 1, .halfZ = 1, .intensity = 1, .environment = 0x600F};
    kPlace(playing->owned[0], 0, 0);
    kGive(kPlace(*world.create(), 10, -10), kRoom, room);
    RAWFRAME_EXPECT((kViews() == Seen{true, false, true, false}) && unknown.told.empty());
    const world::EntityHandle kPool = kPlace(*world.create(), 0, 0);
    kGive(kPool, kShape, render_scene::Model{.mesh = render_scene::kGrid, .scaleX = 40, .scaleZ = 40});
    kGive(kPool, kGlass, render_scene::Mirror{.resolution = 0.5F});
    RAWFRAME_EXPECT((kViews() == Seen{true, false, true, false}) && unknown.told == "000000000000600f ");
    // Nor is that of one behind it, until a camera looks there and draws into a
    // texture.
    room.environment = 0xBAC;
    kGive(kPlace(*world.create(), 10, 30), kRoom, room);
    RAWFRAME_EXPECT((kViews() == Seen{true, false, true, false}) && unknown.told == "000000000000600f ");
    kGive(kPlace(*world.create(), 10, 40), kScreen, render_scene::View{.target = 0x5C7});
    RAWFRAME_EXPECT((kViews() == Seen{true, false, true, false}) &&
                    unknown.told == "000000000000600f 0000000000000bac ");
    // Nor does one outlive the game that showed it.
    composition.stop();
    playing = nullptr;
    RAWFRAME_EXPECT(!views.perspective(0).has_value() && !views.orthographic(0).has_value());
    frames = nullptr;
    std::filesystem::remove_all(kBase);
}

RAWFRAME_TEST(AJumpThatIsCountedCutsThePictureHoweverNear) {
    const std::filesystem::path kBase = test::scratchDirectory("jumps_cut");
    std::filesystem::remove_all(kBase);
    std::filesystem::create_directories(kBase);
    std::ofstream{kBase / "jumps.kest", std::ios::binary}
        << "module jumps\n\nimport rawframe.model\n\nfn look(views: [model.Camera], shapes: [model.Model]) {\n}\n";
    std::ofstream{kBase / "jumps.game", std::ios::binary}
        << "program jumps.kest\nphysics3d\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b11 jumps.view rawframe.model.Camera\n"
           "component 9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b12 jumps.shape rawframe.model.Model\n"
           "replicate rawframe.physics3d.pose rawframe.world.jumps\n"
           "presentation jumps.view on rawframe.physics3d.pose\n";
    std::vector<composition::Problem> problems;
    const auto kPlan = composition::compose(
        composition::CompositionRequest{.registrars = kPlayedAndRead,
                                        .shutdownBudget = execution::MonotonicDuration::fromSeconds(4)},
        problems);
    const auto kConfiguration =
        composition::Configuration::parse("kest.game = " + (kBase / "jumps.game").generic_string() + "\n");
    RAWFRAME_EXPECT(kPlan.has_value() && kConfiguration.has_value());
    if (!kPlan.has_value() || !kConfiguration.has_value()) {
        return;
    }
    shownPlayers = 1;
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    composition::Composition composition{*kPlan,
                                         composition::HostServices{.clock = &clock,
                                                                   .scope = &root,
                                                                   .cpu = &test::cpuExecutor(),
                                                                   .blockingIo = &test::blockingIoExecutor(),
                                                                   .configuration = &*kConfiguration}};
    const result::Status kStarted = composition.start();
    RAWFRAME_EXPECT(kStarted.has_value() && playing != nullptr && frames != nullptr);
    if (kStarted.has_value() && playing != nullptr && frames != nullptr) {
        world::World& world = *playing->simulation->world();
        const auto kPose = *world.registry().key<physics3d::Pose3D>();
        const auto kCount = *world.registry().key<world::Jumps>();
        const auto kView =
            *world.registry().find(schema::ComponentTypeId::fromText("9d3e61b2-7a4c-4f05-b8e1-2c6a0f9d4b11"));
        const world::EntityHandle kPlayer = *world.create();
        RAWFRAME_EXPECT(world.insert(kPlayer, kPose, physics3d::Pose3D{.qw = 1}).has_value());
        playing->owned = {kPlayer, {}};
        std::uint64_t iteration = 0;
        // Whether the picture before is blended into the next one.
        const auto kBlends = [&] {
            clock.advance(execution::MonotonicDuration{1'000'000'000 / 144});
            iterate(composition, iteration++, clock.now());
            frames->taken();
            const render_scene::SceneFrame* const kFrame = frames->queued();
            return kFrame != nullptr && kFrame->temporal.history;
        };
        // The presentation's own camera has no lens yet, and sees nothing.
        kBlends();
        render_scene::Camera lens{.fovY = 1, .near = 0.1F, .exposure = 15};
        RAWFRAME_EXPECT(world.insertErased(kPlayer, kView, &lens).has_value());
        for (int drawn = 0; drawn < 8; ++drawn) {
            kBlends();
        }
        // Three meters in one frame: a correction is none, a counted jump is one,
        // and the first brings the count itself.
        world.get(kPlayer, kPose)->x += 3;
        RAWFRAME_EXPECT(kBlends());
        world.get(kPlayer, kPose)->x += 3;
        RAWFRAME_EXPECT(world.insert(kPlayer, kCount, world::Jumps{.count = 1}).has_value());
        RAWFRAME_EXPECT(!kBlends());
        RAWFRAME_EXPECT(kBlends());
        // A camera fixed in the World does not go with its player: to go over
        // to it is no jump, though the player has jumped before.
        lens.anchor = render_scene::kCameraFixed;
        RAWFRAME_EXPECT(world.insertErased(kPlayer, kView, &lens).has_value());
        RAWFRAME_EXPECT(kBlends());
        ++world.get(kPlayer, kCount)->count;
        RAWFRAME_EXPECT(kBlends());
        // Nor is the way back to the player one, for a jump it made meanwhile.
        lens.anchor = 0;
        RAWFRAME_EXPECT(world.insertErased(kPlayer, kView, &lens).has_value());
        RAWFRAME_EXPECT(kBlends());
    }
    composition.stop();
    playing = nullptr;
    frames = nullptr;
    shownPlayers = 2;
    std::filesystem::remove_all(kBase);
}
