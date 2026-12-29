// A client's presentation of the World it mirrors: each presentation
// component attached to the entities that have its `on` component, or to
// the client's own player alone, the present systems run over the
// mirror in line order, telling the client's own player from others,
// a refused one changing nothing, and a new mirror bound afresh;
// and a component started as a document says, and started again in
// the fields an edit changed; what the platform covers of the player's
// view read by a present system; a program reloaded as the game plays;
// the server's tick the mirror is shown at; and the frame systems, run in
// every frame drawn, told its time and refused what happens once; and what
// rides in another entity, shown in its seat.

#include "../src/presentation.h"
#include "rawframe/diagnostics/router.h"
#include "rawframe/diagnostics/sink.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/test/test.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/persistent.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/ui_queries.h"
#include "rawframe/world_kest/view_doors.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::world_kest;

namespace {

constexpr auto kStickId = schema::ComponentTypeId::fromText("51a3c0de-1111-4a2b-8c3d-4e5f60718293");
constexpr auto kLookId = schema::ComponentTypeId::fromText("51a3c0de-2222-4a2b-8c3d-4e5f60718293");
constexpr auto kViewId = schema::ComponentTypeId::fromText("51a3c0de-3333-4a2b-8c3d-4e5f60718293");
constexpr auto kKeptId = schema::ComponentTypeId::fromText("51a3c0de-4444-4a2b-8c3d-4e5f60718293");

/// A game whose clients give each stick a look, the player's its own, then
/// size it by the stick's run, then check it, failing once a look is too wide; and the player's
/// view, framed a meter further each tick.
constexpr std::string_view kProgram = R"(module shown

import rawframe.canvas
import rawframe.replication
import rawframe.world

struct Stick {
    run: f32
}

fn dress(count: i32, sticks: [Stick], looks: [canvas.Sprite], entities: [world.Entity]) {
    let me = replication.player()
    let i = 0
    while i < count {
        looks[i].texture = u64(7)
        if entities[i] == me {
            looks[i].texture = u64(8)
        }
        i = i + 1
    }
}

fn size(count: i32, sticks: [Stick], looks: [canvas.Sprite]) {
    let i = 0
    while i < count {
        looks[i].width = looks[i].width + sticks[i].run
        i = i + 1
    }
}

fn frame(count: i32, views: [canvas.Camera]) {
    let i = 0
    while i < count {
        views[i].height = 8.0
        views[i].offsetX = views[i].offsetX + 1.0
        i = i + 1
    }
}

fn check(count: i32, looks: [canvas.Sprite]) {
    let i = 0
    while i < count {
        looks[i].height = 1.0
        // Past ten meters it never ends, and runs out of fuel.
        while looks[i].width > 10.0 {
            looks[i].height = looks[i].height + 1.0
        }
        i = i + 1
    }
}
)";

constexpr std::string_view kGame = "program shown.kest\n"
                                   "component 51a3c0de-1111-4a2b-8c3d-4e5f60718293 shown.stick Stick\n"
                                   "component 51a3c0de-2222-4a2b-8c3d-4e5f60718293 shown.look rawframe.canvas.Sprite\n"
                                   "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                                   "presentation shown.look on shown.stick\n"
                                   "presentation shown.view on player\n"
                                   "present shown.frame frame write shown.view\n"
                                   "present shown.dress dress read shown.stick write shown.look entities\n"
                                   "present shown.size size read shown.stick write shown.look\n"
                                   "present shown.check check write shown.look\n";

struct Stick {
    float run = 0;
};

struct Sprite {
    std::uint64_t texture = 0;
    std::array<float, 8> placed{};
    std::uint32_t color = 0;
    std::int32_t layer = 0;
    std::uint32_t frame = 0;
    std::uint32_t columns = 0;
    std::uint64_t material = 0;
};

struct Camera {
    float offsetX = 0;
    float offsetY = 0;
    float height = 0;
};

} // namespace

RAWFRAME_TEST(AClientPresentsTheWorldItMirrors) {
    const auto kFiles =
        GameFiles::fromHeld("shown.game", {{"shown.game", std::string{kGame}}, {"shown.kest", std::string{kProgram}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("shown.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kStickId, .name = "shown.stick", .size = sizeof(Stick), .alignment = alignof(Stick), .plainData = true},
        {.id = kLookId, .name = "shown.look", .size = sizeof(Sprite), .alignment = alignof(Sprite), .plainData = true},
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    RAWFRAME_EXPECT(presentation.has_value() && *presentation != nullptr);
    if (!presentation.has_value() || *presentation == nullptr) {
        return;
    }
    schema::RegistryBuilder builder;
    for (const schema::ComponentDescriptor& descriptor : kDescriptors) {
        builder.add(descriptor);
    }
    // rawframe.world's persistent identity, which a World registers itself
    // and a program importing rawframe.world may insert.
    builder.add({.id = world::Persistent::kComponentTypeId,
                 .name = world::Persistent::kComponentName,
                 .size = sizeof(world::Persistent),
                 .alignment = alignof(world::Persistent),
                 .plainData = true});
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const auto kStick = *kRegistry->find(kStickId);
    const auto kLook = *kRegistry->find(kLookId);
    const auto kView = *kRegistry->find(kViewId);
    const auto kSpawn = [&](float run) {
        const world::EntityHandle kEntity = *mirror.create();
        Stick stick{.run = run};
        RAWFRAME_EXPECT(mirror.insertErased(kEntity, kStick, &stick).has_value());
        return kEntity;
    };
    const auto kLookOf = [&](world::EntityHandle entity) {
        return static_cast<const Sprite*>(mirror.getErased(entity, kLook));
    };
    const auto kViewOf = [&](world::EntityHandle entity) {
        return static_cast<const Camera*>(mirror.getErased(entity, kView));
    };
    const world::EntityHandle kRunner = kSpawn(2.0F);
    const world::EntityHandle kLevel = *mirror.create();
    // The look attached, zeroed, to what has a stick, then dressed (the
    // player's its own) and sized in line order, and checked; the player's
    // view framed.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kRunner, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kLookOf(kRunner) != nullptr && kLookOf(kRunner)->texture == 8 &&
                    kLookOf(kRunner)->placed[4] == 2.0F && kLookOf(kRunner)->placed[5] == 1.0F &&
                    kLookOf(kLevel) == nullptr && kViewOf(kRunner) != nullptr && kViewOf(kRunner)->height == 8.0F &&
                    kViewOf(kRunner)->offsetX == 1.0F);
    // A runner that joins gets its look the next tick, but no view: it is
    // not this client's player. Nothing is attached twice.
    const world::EntityHandle kLate = kSpawn(1.0F);
    RAWFRAME_EXPECT((*presentation)->present(mirror, kRunner, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kLookOf(kLate) != nullptr && kLookOf(kLate)->texture == 7 && kLookOf(kLate)->placed[4] == 1.0F &&
                    kLookOf(kRunner)->placed[4] == 4.0F && kViewOf(kLate) == nullptr &&
                    kViewOf(kRunner)->offsetX == 2.0F && (*presentation)->statistics().attached == 3);
    // Past ten meters wide, the check runs out of fuel: its writes are
    // discarded, the others' stand.
    for (int tick = 0; tick < 4; ++tick) {
        RAWFRAME_EXPECT((*presentation)->present(mirror, kRunner, {}, 0, *world::TickRate::of(60)).has_value());
    }
    RAWFRAME_EXPECT(kLookOf(kRunner)->placed[4] == 12.0F && kLookOf(kRunner)->placed[5] == 1.0F &&
                    (*presentation)->statistics().systemsFailed >= 1);
    // A new mirror (a client that made its World again) is bound afresh;
    // before its player arrives, no view is attached, and no stick is the
    // player's.
    world::World again{kRegistry};
    const world::EntityHandle kAgain = *again.create();
    Stick stick{.run = 1.0F};
    RAWFRAME_EXPECT(again.insertErased(kAgain, kStick, &stick).has_value());
    RAWFRAME_EXPECT((*presentation)->present(again, {}, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT((*presentation)->statistics().bound == 2 &&
                    static_cast<const Sprite*>(again.getErased(kAgain, kLook))->texture == 7 &&
                    again.getErased(kAgain, kView) == nullptr);
    // Without its stick a look goes, all but one that was there before it, and
    // comes anew with the next stick.
    const auto kPresent = [&] {
        RAWFRAME_EXPECT((*presentation)->present(again, {}, {}, 0, *world::TickRate::of(60)).has_value());
        return static_cast<const Sprite*>(again.getErased(kAgain, kLook));
    };
    const world::EntityHandle kPainted = *again.create();
    Sprite paint{.texture = 3};
    RAWFRAME_EXPECT(again.insertErased(kPainted, kLook, &paint).has_value() &&
                    again.insertErased(kPainted, kStick, &stick).has_value());
    RAWFRAME_EXPECT(kPresent()->placed[4] == 2.0F);
    RAWFRAME_EXPECT(again.removeErased(kAgain, kStick).has_value() && again.removeErased(kPainted, kStick).has_value());
    RAWFRAME_EXPECT(kPresent() == nullptr && again.getErased(kPainted, kLook) != nullptr);
    RAWFRAME_EXPECT(again.insertErased(kAgain, kStick, &stick).has_value());
    RAWFRAME_EXPECT(kPresent() != nullptr && kPresent()->placed[4] == 2.0F);
    // A game that presents nothing has no presentation.
    const auto kPlain = GameFiles::fromHeld(
        "plain.game", {{"plain.game", "program shown.kest\n"}, {"shown.kest", std::string{kProgram}}});
    RAWFRAME_EXPECT(kPlain.has_value());
    if (kPlain.has_value()) {
        const auto kNone = ClientPresentation::create(
            PresentationSettings{.program = *kCompiled, .game = &kPlain->description(), .descriptors = kDescriptors});
        RAWFRAME_EXPECT(kNone.has_value() && *kNone == nullptr);
    }
}

namespace {

/// The view starting part framed, and the look as many bytes as no
/// component has.
class Starts final : public PresentationStarts {
public:
    std::span<const std::byte> startOf(schema::ComponentTypeId component) const noexcept override {
        if (component == kViewId) {
            return std::as_bytes(std::span{&view, 1});
        }
        return component == kLookId ? std::as_bytes(std::span{wrong}) : std::span<const std::byte>{};
    }

    std::uint64_t revision() const noexcept override {
        return edits;
    }

    Camera view{.offsetX = 0, .offsetY = 5, .height = 3};
    std::array<float, 3> wrong{1, 2, 3};
    std::uint64_t edits = 0;
};

} // namespace

RAWFRAME_TEST(APresentationComponentStartsAsItsDocumentSays) {
    const auto kFiles =
        GameFiles::fromHeld("shown.game", {{"shown.game", std::string{kGame}}, {"shown.kest", std::string{kProgram}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("shown.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kStickId, .name = "shown.stick", .size = sizeof(Stick), .alignment = alignof(Stick), .plainData = true},
        {.id = kLookId, .name = "shown.look", .size = sizeof(Sprite), .alignment = alignof(Sprite), .plainData = true},
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    if (!presentation.has_value() || *presentation == nullptr) {
        RAWFRAME_EXPECT(false);
        return;
    }
    Starts starts;
    (*presentation)->startWith(&starts);
    schema::RegistryBuilder builder;
    for (const schema::ComponentDescriptor& descriptor : kDescriptors) {
        builder.add(descriptor);
    }
    builder.add({.id = world::Persistent::kComponentTypeId,
                 .name = world::Persistent::kComponentName,
                 .size = sizeof(world::Persistent),
                 .alignment = alignof(world::Persistent),
                 .plainData = true});
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kRunner = *mirror.create();
    Stick stick{.run = 2.0F};
    RAWFRAME_EXPECT(mirror.insertErased(kRunner, *kRegistry->find(kStickId), &stick).has_value());
    RAWFRAME_EXPECT((*presentation)->present(mirror, kRunner, {}, 0, *world::TickRate::of(60)).has_value());
    // The view starts as the document says and the frame writes over what
    // it writes; what it leaves stays as started.
    const auto* view = static_cast<const Camera*>(mirror.getErased(kRunner, *kRegistry->find(kViewId)));
    RAWFRAME_EXPECT(view != nullptr && view->offsetY == 5.0F && view->height == 8.0F && view->offsetX == 1.0F);
    // A start of another size is no start: the look starts at nought.
    const auto* look = static_cast<const Sprite*>(mirror.getErased(kRunner, *kRegistry->find(kLookId)));
    RAWFRAME_EXPECT(look != nullptr && look->texture == 8 && look->placed[0] == 0.0F && look->placed[4] == 2.0F);
    // The document edited while the game plays: the field whose start
    // changed and no present system writes takes its new start, the one
    // the frame writes is written again, and the one whose start stayed
    // keeps what the frame made of it.
    starts.view = Camera{.offsetX = 0, .offsetY = 7, .height = 4};
    ++starts.edits;
    RAWFRAME_EXPECT((*presentation)->present(mirror, kRunner, {}, 0, *world::TickRate::of(60)).has_value());
    view = static_cast<const Camera*>(mirror.getErased(kRunner, *kRegistry->find(kViewId)));
    RAWFRAME_EXPECT(view != nullptr && view->offsetY == 7.0F && view->height == 8.0F && view->offsetX == 2.0F);
    RAWFRAME_EXPECT((*presentation)->statistics().restarted == 1);
    // Unedited, nothing is started again.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kRunner, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT((*presentation)->statistics().restarted == 1);
}

RAWFRAME_TEST(APresentSystemSetsThePlayersVolume) {
    // The effects at -12 decibels, paused brought in and under water taken
    // out, and two of the mixer's controls set, each tick the same; and calls that
    // change nothing.
    constexpr std::string_view kQuiet = R"(module quiet

import rawframe.canvas
import rawframe.sound

fn quiet(count: i32, views: [canvas.Camera]) {
    sound.volume(sound.EFFECTS, -12.0)
    sound.volume(u32(0), -12.0)
    sound.volume(u32(9), -12.0)
    sound.snapshot("paused", 0.5)
    sound.release("under_water", 1.0)
    sound.snapshot("paused", -1.0)
    sound.headphones(true)
    sound.control("tension", 0.5)
    sound.control("speed", 120.0)
    sound.control("", 1.0)
    sound.control("a_name_longer_than_any_mixer_document_gives_a_control_name_at_all", 1.0)
    sound.control("speed", 0.0 / 0.0)
}
)";
    const auto kFiles =
        GameFiles::fromHeld("quiet.game",
                            {{"quiet.game",
                              "program quiet.kest\n"
                              "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                              "presentation shown.view on player\n"
                              "present quiet.quiet quiet write shown.view\n"},
                             {"quiet.kest", std::string{kQuiet}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("quiet.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    if (!presentation.has_value() || *presentation == nullptr) {
        RAWFRAME_EXPECT(false);
        return;
    }
    PresentedVolumes volumes;
    (*presentation)->setVolumesIn(&volumes);
    schema::RegistryBuilder builder;
    builder.add(kDescriptors[0]);
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    // The effects' role set once; none's and one past the roles changed
    // nothing; each snapshot sent once, a negative time changing nothing;
    // the same again moves no revision.
    RAWFRAME_EXPECT(volumes.decibels[3] == -12.0F && volumes.decibels[0] == 0 && volumes.headphones == true &&
                    volumes.revision == 6);
    RAWFRAME_EXPECT(volumes.snapshots.size() == 2);
    if (volumes.snapshots.size() == 2) {
        const PresentedSnapshot& kPaused = volumes.snapshots[0];
        const PresentedSnapshot& kUnder = volumes.snapshots[1];
        RAWFRAME_EXPECT(kPaused.name == "paused" && kPaused.active && kPaused.seconds == 0.5F && kPaused.revision == 2);
        RAWFRAME_EXPECT(kUnder.name == "under_water" && !kUnder.active && kUnder.seconds == 1.0F &&
                        kUnder.revision == 3);
    }
    RAWFRAME_EXPECT(volumes.controls.size() == 2);
    if (volumes.controls.size() == 2) {
        RAWFRAME_EXPECT(volumes.controls[0].name == "tension" && volumes.controls[0].value == 0.5F &&
                        volumes.controls[1].name == "speed" && volumes.controls[1].value == 120);
    }
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(volumes.revision == 6);
}

namespace {

/// What a present system `entry` of `source`, run one tick, asked of the
/// player's sound; none if the game does not compile or present.
std::optional<PresentedVolumes> heardOnce(std::string_view source) {
    const auto kFiles =
        GameFiles::fromHeld("heard.game",
                            {{"heard.game",
                              "program heard.kest\n"
                              "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                              "presentation shown.view on player\n"
                              "present heard.heard heard write shown.view\n"},
                             {"heard.kest", std::string{source}}});
    if (!kFiles.has_value()) {
        return std::nullopt;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("heard.kest", {}, &report);
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return std::nullopt;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    if (!presentation.has_value() || *presentation == nullptr) {
        return std::nullopt;
    }
    PresentedVolumes volumes;
    (*presentation)->setVolumesIn(&volumes);
    schema::RegistryBuilder builder;
    builder.add(kDescriptors[0]);
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    if (!(*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value()) {
        return std::nullopt;
    }
    return volumes;
}

const PresentedStem* stemOf(const PresentedVolumes& volumes, std::string_view name) {
    const auto kFound = std::ranges::find(volumes.stems, name, &PresentedStem::name);
    return kFound != volumes.stems.end() ? &*kFound : nullptr;
}

} // namespace

RAWFRAME_TEST(APresentSystemPicksTheMusicAndItsStems) {
    // Calm asked twice, its grid from tick 10; the drums set, set again
    // the same, then set otherwise; a stem with no name or over negative
    // time changing nothing.
    const auto kPlayed = heardOnce(R"(module heard

import rawframe.canvas
import rawframe.sound

fn heard(count: i32, views: [canvas.Camera]) {
    sound.music("chase", u64(3))
    sound.music("calm", u64(10))
    sound.music("calm", u64(10))
    sound.music("", u64(10))
    sound.stem("drums", -6.0, 0.5)
    sound.stem("drums", -6.0, 0.5)
    sound.stem("drums", -3.0, 0.25)
    sound.stem("", -3.0, 0.25)
    sound.stem("pads", -3.0, -1.0)
}
)");
    RAWFRAME_EXPECT(kPlayed.has_value());
    if (kPlayed.has_value()) {
        RAWFRAME_EXPECT(kPlayed->music.name == "calm" && kPlayed->music.from == 10 && kPlayed->music.revision == 2);
        const PresentedStem* const kDrums = stemOf(*kPlayed, "drums");
        RAWFRAME_EXPECT(kDrums != nullptr && kDrums->decibels == -3.0F && kDrums->seconds == 0.25F &&
                        kDrums->revision == 4);
        RAWFRAME_EXPECT(kPlayed->stems.size() == 1 && kPlayed->revision == 4);
    }

    // Silence over two seconds, then again: the second changes nothing.
    const auto kSilent = heardOnce(R"(module heard

import rawframe.canvas
import rawframe.sound

fn heard(count: i32, views: [canvas.Camera]) {
    sound.music("calm", u64(0))
    sound.silence(2.0)
    sound.silence(3.0)
    sound.silence(-1.0)
}
)");
    RAWFRAME_EXPECT(kSilent.has_value() && kSilent->music.name.empty() && kSilent->music.seconds == 2.0F &&
                    kSilent->music.revision == 2 && kSilent->revision == 2);
}

RAWFRAME_TEST(BeatAtCountsBarsFromTicks) {
    // At 120 beats a minute, four to the bar, 60 ticks a second, from tick
    // 10: tick 225 is 7 1/6 beats on, bar 1, beat 3; before the grid and
    // with no tempo, the start. Each read back through a stem's level.
    const auto kBeat = heardOnce(R"(module heard

import rawframe.canvas
import rawframe.sound

fn heard(count: i32, views: [canvas.Camera]) {
    let on = sound.beatAt(u64(225), u64(10), u32(60), 120.0, u32(4))
    sound.stem("bar", f32(on.bar), 0.0)
    sound.stem("beat", f32(on.beat), 0.0)
    sound.stem("fraction", f32(on.fraction), 0.0)
    let early = sound.beatAt(u64(5), u64(10), u32(60), 120.0, u32(4))
    sound.stem("early", f32(early.bar) + f32(early.beat) + f32(early.fraction) + 1.0, 0.0)
    let still = sound.beatAt(u64(225), u64(10), u32(60), 0.0, u32(4))
    sound.stem("still", f32(still.bar) + f32(still.beat) + f32(still.fraction) + 1.0, 0.0)
}
)");
    RAWFRAME_EXPECT(kBeat.has_value());
    if (kBeat.has_value()) {
        const PresentedStem* const kBar = stemOf(*kBeat, "bar");
        const PresentedStem* const kOn = stemOf(*kBeat, "beat");
        const PresentedStem* const kFraction = stemOf(*kBeat, "fraction");
        RAWFRAME_EXPECT(kBar != nullptr && kBar->decibels == 1.0F);
        RAWFRAME_EXPECT(kOn != nullptr && kOn->decibels == 3.0F);
        RAWFRAME_EXPECT(kFraction != nullptr && kFraction->decibels > 0.1666F && kFraction->decibels < 0.1667F);
        const PresentedStem* const kEarly = stemOf(*kBeat, "early");
        const PresentedStem* const kStill = stemOf(*kBeat, "still");
        RAWFRAME_EXPECT(kEarly != nullptr && kEarly->decibels == 1.0F);
        RAWFRAME_EXPECT(kStill != nullptr && kStill->decibels == 1.0F);
    }
}

RAWFRAME_TEST(APresentSystemReadsWhatThePlayerHears) {
    // Each level read back through a role's volume: the music bus's peak,
    // its root mean square, its band on 1 kHz; a band past the last, and
    // a bus the mixer lacks, read silence.
    constexpr std::string_view kListening = R"(module listening

import rawframe.canvas
import rawframe.sound

fn listening(count: i32, views: [canvas.Camera]) {
    sound.volume(sound.MUSIC, sound.peak("music"))
    sound.volume(sound.EFFECTS, sound.rms("music"))
    sound.volume(sound.VOICE, sound.band("music", u32(5)))
    sound.volume(sound.INTERFACE, sound.band("music", sound.BANDS))
    sound.volume(sound.AMBIENCE, sound.peak("nothing"))
}
)";
    const auto kFiles =
        GameFiles::fromHeld("listening.game",
                            {{"listening.game",
                              "program listening.kest\n"
                              "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                              "presentation shown.view on player\n"
                              "present listening.listening listening write shown.view\n"},
                             {"listening.kest", std::string{kListening}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("listening.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    if (!presentation.has_value() || *presentation == nullptr) {
        RAWFRAME_EXPECT(false);
        return;
    }
    PresentedVolumes volumes;
    (*presentation)->setVolumesIn(&volumes);
    schema::RegistryBuilder builder;
    builder.add(kDescriptors[0]);
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    // Heard nothing yet: every read is silence.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(volumes.decibels[2] == kHeardSilence && volumes.decibels[4] == kHeardSilence);
    HeardLevels heard;
    heard.buses.push_back(HeardBus{.name = "master"});
    heard.buses.push_back(HeardBus{.name = "music", .peak = -6, .rms = -9});
    heard.buses[1].bands[5] = -3;
    (*presentation)->hearLevelsIn(&heard);
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(volumes.decibels[2] == -6.0F && volumes.decibels[3] == -9.0F && volumes.decibels[4] == -3.0F &&
                    volumes.decibels[5] == kHeardSilence && volumes.decibels[6] == kHeardSilence);
    // Its bands asked for, the music bus's alone.
    RAWFRAME_EXPECT(heard.buses[1].banded && !heard.buses[0].banded);
}

RAWFRAME_TEST(APresentSystemDrawsToDebugTheGame) {
    // Each tick: a line for that tick, a box until cleared, and a sphere
    // for a twentieth of a second; on its fourth tick the boxes cleared,
    // and a shape on a channel past the last.
    constexpr std::string_view kDrawing = R"(module drawing

import rawframe.canvas
import rawframe.debug

fn draw(count: i32, views: [canvas.Camera]) {
    let i = 0
    while i < count {
        views[i].offsetX = views[i].offsetX + 1.0
        debug.line(0.0, 0.0, 0.0, 1.0, 0.0, 0.0, u32(0xff0000ff), 0.0, u32(0))
        if views[i].offsetX < 2.0 {
            debug.box(0.0, 0.0, 0.0, -1.0, 2.0, 3.0, u32(0x00ff00ff), debug.FOREVER, u32(1))
            debug.sphere(5.0, 0.0, 0.0, 2.0, u32(0x0000ffff), 0.05, u32(2))
        }
        if views[i].offsetX > 3.5 {
            debug.clear(u32(1))
            debug.arrow(0.0, 0.0, 0.0, 0.0, 1.0, 0.0, u32(0xffffffff), 0.0, u32(40))
        }
        i = i + 1
    }
}
)";
    const auto kFiles =
        GameFiles::fromHeld("drawing.game",
                            {{"drawing.game",
                              "program drawing.kest\n"
                              "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                              "presentation shown.view on player\n"
                              "present drawing.draw draw write shown.view\n"},
                             {"drawing.kest", std::string{kDrawing}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("drawing.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    if (!presentation.has_value() || *presentation == nullptr) {
        RAWFRAME_EXPECT(false);
        return;
    }
    schema::RegistryBuilder builder;
    builder.add(kDescriptors[0]);
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    using Kind = DebugShape::Kind;
    const auto kCount = [](const PresentedDrawings& drawings, Kind kind) {
        return std::ranges::count(drawings.shapes, kind, &DebugShape::kind);
    };
    // Drawing nowhere, as a simulation does, draws nothing.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    PresentedDrawings drawings;
    (*presentation)->drawIn(&drawings);
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    // The line alone: the view's offset is past the box's and sphere's.
    RAWFRAME_EXPECT(kCount(drawings, Kind::Line) == 1 && drawings.shapes.size() == 1 && drawings.tick == 1);
    auto* view = static_cast<Camera*>(mirror.writeErased(kPlayer, *kRegistry->find(kViewId)));
    RAWFRAME_EXPECT(view != nullptr);
    if (view == nullptr) {
        return;
    }
    view->offsetX = 0;
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kCount(drawings, Kind::Line) == 1 && kCount(drawings, Kind::Box) == 1 &&
                    kCount(drawings, Kind::Sphere) == 1);
    // The box's corners as least and greatest; the sphere's radius.
    const auto kBox = std::ranges::find(drawings.shapes, Kind::Box, &DebugShape::kind);
    RAWFRAME_EXPECT(kBox->a[0] == -1 && kBox->b[0] == 0 && kBox->b[2] == 3 && kBox->until == kDebugForever &&
                    kBox->color == 0x00FF00FF && kBox->channel == 1);
    // The next tick: the line drawn again, the box kept, the sphere's
    // three ticks not up.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kCount(drawings, Kind::Line) == 1 && kCount(drawings, Kind::Box) == 1 &&
                    kCount(drawings, Kind::Sphere) == 1);
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    // The sphere's time up, the box cleared, the arrow on no channel left out.
    RAWFRAME_EXPECT(kCount(drawings, Kind::Line) == 1 && kCount(drawings, Kind::Box) == 0 &&
                    kCount(drawings, Kind::Sphere) == 0 && kCount(drawings, Kind::Arrow) == 0 && drawings.leftOut == 1);
}

RAWFRAME_TEST(APresentSystemReadsItsOwnPlayersView) {
    // The view framed from what is covered: its offsets the top and the
    // bottom, its height the left and the right; and to the offsets where a
    // point of the view lies for a node.
    constexpr std::string_view kClear = R"(module clear

import rawframe.canvas
import rawframe.ui
import rawframe.view

fn clear(count: i32, views: [canvas.Camera]) {
    let covered = ui.safeArea()
    let shown = view.worldToPoint(1.0, 2.0, 3.0)
    let there = ui.fromView(shown.x, shown.y)
    let i = 0
    while i < count {
        views[i].offsetX = covered.top + there.x
        views[i].offsetY = covered.bottom + there.y
        views[i].height = covered.left + covered.right + f32(shown.failure) * 1000.0
        i = i + 1
    }
}
)";
    const auto kFiles =
        GameFiles::fromHeld("clear.game",
                            {{"clear.game",
                              "program clear.kest\n"
                              "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                              "presentation shown.view on player\n"
                              "present clear.clear clear write shown.view\n"},
                             {"clear.kest", std::string{kClear}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("clear.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    if (!presentation.has_value() || *presentation == nullptr) {
        RAWFRAME_EXPECT(false);
        return;
    }
    schema::RegistryBuilder builder;
    builder.add(kDescriptors[0]);
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    const auto kView = [&] {
        return static_cast<const Camera*>(mirror.getErased(kPlayer, *kRegistry->find(kViewId)));
    };
    // No UI asked and no view told, as in a client before its first picture:
    // nothing is covered, and the World is nowhere to be seen.
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kView() != nullptr && kView()->offsetX == 0 && kView()->offsetY == 0 && kView()->height == 1000);
    // A phone's notch above, its home indicator below, the second
    // player's view covered on the left.
    struct Covered final : UiQueries {
        std::int64_t hovered() const override {
            return 0;
        }
        std::optional<float> valueOf(std::size_t /*player*/, std::int64_t /*press*/) const override {
            return std::nullopt;
        }
        std::array<float, 4> safeAreaOf(std::size_t player) const override {
            return player == 0 ? std::array<float, 4>{59, 0, 34, 0} : std::array<float, 4>{0, 0, 0, 21};
        }
        std::array<float, 2> fromViewOf(std::size_t player, const std::array<float, 2>& point) const override {
            return player == 0 ? std::array<float, 2>{point[0] / 2, point[1] / 4} : point;
        }
    } covered;
    // Each player's camera shows the World its own way.
    struct Seen final : ViewQueries {
        ViewPlace scenePlace(std::size_t /*player*/) const noexcept override {
            return {};
        }
        ViewPlace canvasPlace(std::size_t /*player*/) const noexcept override {
            return {};
        }
        ViewRay pointToRay(std::size_t /*player*/, const std::array<float, 2>& /*point*/) const noexcept override {
            return {};
        }
        ViewPoint worldToPoint(std::size_t player, const std::array<double, 3>& world) const noexcept override {
            const auto kBy = static_cast<float>(player + 1);
            return {.x = static_cast<float>(world[0] * 8) * kBy, .y = static_cast<float>(world[1] * 8) * kBy};
        }
        ViewPoint2D pointToWorld2D(std::size_t /*player*/,
                                   const std::array<float, 2>& /*point*/) const noexcept override {
            return {};
        }
        ViewPoint world2DToPoint(std::size_t /*player*/,
                                 const std::array<double, 2>& /*world*/) const noexcept override {
            return {};
        }
        bool loading() const noexcept override {
            return false;
        }
    } seen;
    (*presentation)->askUi(&covered, 0);
    (*presentation)->seeThrough(&seen, 0);
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kView()->offsetX == 59 + 4 && kView()->offsetY == 34 + 4 && kView()->height == 0);
    (*presentation)->askUi(&covered, 1);
    (*presentation)->seeThrough(&seen, 1);
    RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kView()->offsetX == 16 && kView()->offsetY == 32 && kView()->height == 21);
}

RAWFRAME_TEST(APresentationRunsAReloadedProgram) {
    // The game's sources changed as it plays (kest.reload_every): the dress
    // gives another stick another texture from the next tick, made before
    // or after the presentation was bound; a program that changes a type
    // the mirror holds is refused, and the running one draws on.
    std::string other{kProgram};
    other.replace(other.find("u64(7)"), 6, "u64(9)");
    std::string reshaped{kProgram};
    reshaped.replace(reshaped.find("    run: f32\n"), 13, "    run: f32\n    rise: f32\n");
    const auto kFiles =
        GameFiles::fromHeld("shown.game", {{"shown.game", std::string{kGame}}, {"shown.kest", std::string{kProgram}}});
    const auto kOtherFiles =
        GameFiles::fromHeld("shown.game", {{"shown.game", std::string{kGame}}, {"shown.kest", other}});
    const auto kReshapedFiles =
        GameFiles::fromHeld("shown.game", {{"shown.game", std::string{kGame}}, {"shown.kest", reshaped}});
    RAWFRAME_EXPECT(kFiles.has_value() && kOtherFiles.has_value() && kReshapedFiles.has_value());
    if (!kFiles.has_value() || !kOtherFiles.has_value() || !kReshapedFiles.has_value()) {
        return;
    }
    const auto kCompiled = kFiles->compile("shown.kest");
    const auto kOther = kOtherFiles->compile("shown.kest");
    const auto kReshaped = kReshapedFiles->compile("shown.kest");
    RAWFRAME_EXPECT(kCompiled.has_value() && kOther.has_value() && kReshaped.has_value());
    if (!kCompiled.has_value() || !kOther.has_value() || !kReshaped.has_value()) {
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kStickId, .name = "shown.stick", .size = sizeof(Stick), .alignment = alignof(Stick), .plainData = true},
        {.id = kLookId, .name = "shown.look", .size = sizeof(Sprite), .alignment = alignof(Sprite), .plainData = true},
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true}};
    const auto kMake = [&] {
        return ClientPresentation::create(
            PresentationSettings{.program = *kCompiled,
                                 .game = &kFiles->description(),
                                 .descriptors = kDescriptors,
                                 .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    };
    auto bound = kMake();
    auto unbound = kMake();
    RAWFRAME_EXPECT(bound.has_value() && *bound != nullptr && unbound.has_value() && *unbound != nullptr);
    if (!bound.has_value() || *bound == nullptr || !unbound.has_value() || *unbound == nullptr) {
        return;
    }
    schema::RegistryBuilder builder;
    for (const schema::ComponentDescriptor& descriptor : kDescriptors) {
        builder.add(descriptor);
    }
    builder.add({.id = world::Persistent::kComponentTypeId,
                 .name = world::Persistent::kComponentName,
                 .size = sizeof(world::Persistent),
                 .alignment = alignof(world::Persistent),
                 .plainData = true});
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kStick = *mirror.create();
    Stick stick{.run = 1.0F};
    RAWFRAME_EXPECT(mirror.insertErased(kStick, *kRegistry->find(kStickId), &stick).has_value());
    const auto kTexture = [&] {
        return static_cast<const Sprite*>(mirror.getErased(kStick, *kRegistry->find(kLookId)))->texture;
    };
    RAWFRAME_EXPECT((*bound)->present(mirror, {}, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kTexture() == 7);
    RAWFRAME_EXPECT((*bound)->reload(*kOther).has_value());
    RAWFRAME_EXPECT((*bound)->present(mirror, {}, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kTexture() == 9 && (*bound)->statistics().bound == 1);
    RAWFRAME_EXPECT(!(*bound)->reload(*kReshaped).has_value());
    RAWFRAME_EXPECT((*bound)->present(mirror, {}, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(kTexture() == 9 && (*bound)->statistics().systemsFailed == 0);
    // Reloaded before it is bound, it binds the new program.
    world::World again{kRegistry};
    const world::EntityHandle kAgain = *again.create();
    RAWFRAME_EXPECT(again.insertErased(kAgain, *kRegistry->find(kStickId), &stick).has_value());
    RAWFRAME_EXPECT((*unbound)->reload(*kOther).has_value());
    RAWFRAME_EXPECT((*unbound)->present(again, {}, {}, 0, *world::TickRate::of(60)).has_value());
    RAWFRAME_EXPECT(static_cast<const Sprite*>(again.getErased(kAgain, *kRegistry->find(kLookId)))->texture == 9);
}

RAWFRAME_TEST(APresentSystemReadsTheTickItIsShown) {
    // A client that joined an hour into the game: its present systems read
    // the server's tick, not how many they ran for; the same again while
    // the mirror is shown at the same one, and on past those skipped.
    // One looks up a component that stays with the server, which is told once.
    std::string telling{kProgram};
    telling.replace(telling.find("u64(7)"), 6, "world.tick()");
    const auto kFiles =
        GameFiles::fromHeld("shown.game",
                            {{"shown.game",
                              std::string{kGame} + "component 51a3c0de-4444-4a2b-8c3d-4e5f60718293 shown.kept Stick\n"
                                                   "replicate shown.stick\n"
                                                   "present shown.asks check write shown.look lookup shown.kept lookup "
                                                   "shown.stick\n"},
                             {"shown.kest", telling}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    const auto kCompiled = kFiles->compile("shown.kest");
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kStickId, .name = "shown.stick", .size = sizeof(Stick), .alignment = alignof(Stick), .plainData = true},
        {.id = kLookId, .name = "shown.look", .size = sizeof(Sprite), .alignment = alignof(Sprite), .plainData = true},
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true},
        {.id = kKeptId, .name = "shown.kept", .size = sizeof(Stick), .alignment = alignof(Stick), .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    RAWFRAME_EXPECT(presentation.has_value() && *presentation != nullptr);
    if (!presentation.has_value() || *presentation == nullptr) {
        return;
    }
    schema::RegistryBuilder builder;
    for (const schema::ComponentDescriptor& descriptor : kDescriptors) {
        builder.add(descriptor);
    }
    builder.add({.id = world::Persistent::kComponentTypeId,
                 .name = world::Persistent::kComponentName,
                 .size = sizeof(world::Persistent),
                 .alignment = alignof(world::Persistent),
                 .plainData = true});
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kStick = *mirror.create();
    Stick stick{.run = 1.0F};
    RAWFRAME_EXPECT(mirror.insertErased(kStick, *kRegistry->find(kStickId), &stick).has_value());
    struct Told final : diagnostics::Sink {
        std::string lookups;
        void accept(const diagnostics::Record& record) noexcept override {
            if (record.identity.code == "present_looks_up_nothing") {
                lookups +=
                    std::string{record.fields[0].value.text} + " " + std::string{record.fields[1].value.text} + ";";
            }
        }
    } told;
    std::array<diagnostics::Sink*, 1> sinks = {&told};
    diagnostics::Router router({}, sinks);
    (*presentation)->tellEmptyLookups(router.emitter());
    for (const std::uint64_t kShown : {216'000U, 216'000U, 216'007U}) {
        RAWFRAME_EXPECT((*presentation)->present(mirror, {}, {}, kShown, *world::TickRate::of(60)).has_value());
        const auto* look = static_cast<const Sprite*>(mirror.getErased(kStick, *kRegistry->find(kLookId)));
        RAWFRAME_EXPECT(look != nullptr && look->texture == kShown);
    }
    RAWFRAME_EXPECT((*presentation)->statistics().systemsFailed == 0);
    RAWFRAME_EXPECT(told.lookups == "shown.asks shown.kept;");
}

RAWFRAME_TEST(AFrameSystemGoesWithEveryFrameDrawn) {
    // A camera that follows what is blended in every frame, on a screen of
    // 144 a second over 60 ticks: across as a present system has it, up as a
    // frame system does. And systems that ask for what is not theirs.
    constexpr std::string_view kFollow = R"(module follow

import rawframe.canvas
import rawframe.frame
import rawframe.sound
import rawframe.world

struct Stick {
    run: f32
}

struct Told {
    seconds: f32
    tick: f64
}

fn tick(count: i32, sticks: [Stick], views: [canvas.Camera]) {
    views[0].offsetX = sticks[0].run
}

fn asks(count: i32, views: [canvas.Camera]) {
    views[0].height = frame.seconds()
}

fn follow(count: i32, sticks: [Stick], views: [canvas.Camera], tolds: [Told]) {
    views[0].offsetY = sticks[0].run
    tolds[0].seconds = frame.seconds()
    tolds[0].tick = frame.tick()
}

fn speaks(count: i32, views: [canvas.Camera]) {
    views[0].height = 7.0
    sound.volume(sound.EFFECTS, -12.0)
}

fn makes(count: i32, views: [canvas.Camera]) {
    views[0].height = 8.0
    let made = world.create()
}
)";
    constexpr auto kToldId = schema::ComponentTypeId::fromText("51a3c0de-4444-4a2b-8c3d-4e5f60718293");
    struct Told {
        float seconds = 0;
        double tick = 0;
    };
    const auto kFiles =
        GameFiles::fromHeld("follow.game",
                            {{"follow.game",
                              "program follow.kest\n"
                              "component 51a3c0de-1111-4a2b-8c3d-4e5f60718293 shown.stick Stick\n"
                              "component 51a3c0de-3333-4a2b-8c3d-4e5f60718293 shown.view rawframe.canvas.Camera\n"
                              "component 51a3c0de-4444-4a2b-8c3d-4e5f60718293 shown.told Told\n"
                              "presentation shown.view shown.told on player\n"
                              "present follow.tick tick read shown.stick write shown.view\n"
                              "present follow.asks asks write shown.view\n"
                              "frame follow.follow follow read shown.stick write shown.view write shown.told\n"
                              "frame follow.speaks speaks write shown.view\n"
                              "frame follow.makes makes write shown.view\n"},
                             {"follow.kest", std::string{kFollow}}});
    RAWFRAME_EXPECT(kFiles.has_value());
    if (!kFiles.has_value()) {
        return;
    }
    std::string report;
    const auto kCompiled = kFiles->compile("follow.kest", {}, &report);
    RAWFRAME_EXPECT(kCompiled.has_value());
    if (!kCompiled.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return;
    }
    const std::vector<schema::ComponentDescriptor> kDescriptors = {
        {.id = kStickId, .name = "shown.stick", .size = sizeof(Stick), .alignment = alignof(Stick), .plainData = true},
        {.id = kViewId, .name = "shown.view", .size = sizeof(Camera), .alignment = alignof(Camera), .plainData = true},
        {.id = kToldId, .name = "shown.told", .size = sizeof(Told), .alignment = alignof(Told), .plainData = true},
        // What `rawframe.world` writes a created entity's identity into.
        {.id = world::Persistent::kComponentTypeId,
         .name = world::Persistent::kComponentName,
         .size = sizeof(world::Persistent),
         .alignment = alignof(world::Persistent),
         .plainData = true}};
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = kDescriptors,
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    RAWFRAME_EXPECT(presentation.has_value() && *presentation != nullptr);
    if (!presentation.has_value() || *presentation == nullptr) {
        return;
    }
    PresentedVolumes volumes;
    (*presentation)->setVolumesIn(&volumes);
    schema::RegistryBuilder builder;
    for (const schema::ComponentDescriptor& descriptor : kDescriptors) {
        builder.add(descriptor);
    }
    const auto kRegistry = *builder.freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kPlayer = *mirror.create();
    Stick stick;
    RAWFRAME_EXPECT(mirror.insertErased(kPlayer, *kRegistry->find(kStickId), &stick).has_value());
    const world::TickRate kRate = *world::TickRate::of(60);
    Camera before;
    int stoodByTick = 0;
    int stoodByFrame = 0;
    int uneven = 0;
    std::uint64_t ticks = 0;
    constexpr int kFrames = 288;
    for (int drawn = 0; drawn < kFrames; ++drawn) {
        // A meter a second, blended to this frame.
        const double kNow = drawn / 144.0;
        static_cast<Stick*>(mirror.writeErased(kPlayer, *kRegistry->find(kStickId)))->run = static_cast<float>(kNow);
        for (; static_cast<double>(ticks) / 60 <= kNow; ++ticks) {
            RAWFRAME_EXPECT((*presentation)->present(mirror, kPlayer, {}, ticks, kRate).has_value());
        }
        RAWFRAME_EXPECT((*presentation)
                            ->frame(mirror,
                                    kPlayer,
                                    {.tick = ticks - 1, .at = kNow * 60, .seconds = drawn == 100 ? 9.0F : 1 / 144.0F},
                                    kRate)
                            .has_value());
        const auto* view = static_cast<const Camera*>(mirror.getErased(kPlayer, *kRegistry->find(kViewId)));
        const auto* told = static_cast<const Told*>(mirror.getErased(kPlayer, *kRegistry->find(kToldId)));
        RAWFRAME_EXPECT(view != nullptr && told != nullptr);
        if (view == nullptr || told == nullptr) {
            return;
        }
        // Nought in the first, and a halt is no longer than the most.
        const float kSeconds = drawn == 0 ? 0 : drawn == 100 ? 0.25F : 1 / 144.0F;
        RAWFRAME_EXPECT(told->seconds == kSeconds && told->tick == kNow * 60);
        if (drawn > 0) {
            stoodByTick += view->offsetX == before.offsetX ? 1 : 0;
            stoodByFrame += view->offsetY == before.offsetY ? 1 : 0;
            uneven += std::abs(view->offsetY - before.offsetY - (1 / 144.0F)) > 1e-5F ? 1 : 0;
        }
        // Each that did what is not a frame's, or asked in a tick for a
        // frame's time, changed nothing.
        RAWFRAME_EXPECT(view->height == 0);
        before = *view;
    }
    std::printf(
        "of %d frames the view stood in %d by the tick, in %d by the frame\n", kFrames, stoodByTick, stoodByFrame);
    RAWFRAME_EXPECT(stoodByTick > kFrames / 2 && stoodByFrame == 0 && uneven == 0);
    RAWFRAME_EXPECT(volumes.revision == 0);
    RAWFRAME_EXPECT((*presentation)->statistics().frames == kFrames &&
                    (*presentation)->statistics().systemsFailed == ticks + (2U * kFrames));
}

RAWFRAME_TEST(ARiderIsShownInItsSeat) {
    // A coach at 18 m/s, shown six ticks behind, and a player by their own
    // clock: 1.8 m ahead of the seat they get into and out of again. A lamp is
    // attached to the player, and two things to one another. A lantern hangs on
    // the coach and is let go; its place is heard once each time and never again:
    // the last one where it was shown. At last the player jumps back in, and out
    // again a hundred meters away.
    const auto kFiles = GameFiles::fromHeld("ride.game",
                                            {{"ride.game",
                                              "program ride.kest\n"
                                              "physics3d\n"
                                              "replicate rawframe.physics3d.pose rawframe.physics3d.attach\n"},
                                             {"ride.kest", "module ride\n"}});
    RAWFRAME_EXPECT(kFiles.has_value());
    const auto kCompiled = kFiles->compile("ride.kest", {});
    RAWFRAME_EXPECT(kCompiled.has_value());
    auto presentation = ClientPresentation::create(
        PresentationSettings{.program = *kCompiled,
                             .game = &kFiles->description(),
                             .descriptors = {},
                             .limits = {.heapBytes = std::size_t{1} << 20U, .fuelPerCall = 100'000}});
    RAWFRAME_EXPECT(presentation.has_value() && *presentation != nullptr);
    if (!presentation.has_value() || *presentation == nullptr) {
        return;
    }
    using physics3d::Attach3D;
    using physics3d::Pose3D;
    const auto kRegistry =
        *schema::RegistryBuilder{}.add<Pose3D>().add<Attach3D>().add<physics3d::Body3D>().add<world::Jumps>().freeze();
    world::World mirror{kRegistry};
    const world::EntityHandle kCoach = *mirror.create();
    const world::EntityHandle kPlayer = *mirror.create();
    const world::EntityHandle kLamp = *mirror.create();
    const world::EntityHandle kLantern = *mirror.create();
    const world::EntityHandle kRound = *mirror.create();
    const world::EntityHandle kAbout = *mirror.create();
    const auto kPose = *kRegistry->key<Pose3D>();
    const auto kAttach = *kRegistry->key<Attach3D>();
    const auto kCount = *kRegistry->key<world::Jumps>();
    for (const world::EntityHandle kEach : {kCoach, kPlayer, kLamp, kLantern, kRound, kAbout}) {
        RAWFRAME_EXPECT(mirror.insert(kEach, kPose, Pose3D{.qw = 1}).has_value());
    }
    RAWFRAME_EXPECT(mirror.insert(kLamp, kAttach, Attach3D{.parent = kPlayer, .y = 0.5F}).has_value());
    RAWFRAME_EXPECT(mirror.insert(kLantern, kAttach, Attach3D{.parent = kCoach, .y = 3}).has_value());
    RAWFRAME_EXPECT(mirror.insert(kRound, kAttach, Attach3D{.parent = kAbout, .y = 1}).has_value());
    RAWFRAME_EXPECT(mirror.insert(kAbout, kAttach, Attach3D{.parent = kRound, .y = 1}).has_value());
    // The coach stands a quarter turn to the left.
    const float kHalf = std::sqrt(0.5F);
    constexpr int kFrames = 144;
    constexpr int kIn = 48;
    constexpr int kOut = 96;
    constexpr int kJumpsIn = 124;
    constexpr int kJumpsOut = 132;
    constexpr double kStep = 18.0 / kFrames;
    // As long as getting in and out takes, and a frame.
    constexpr int kBoards = 23;
    double besideSeat = 0;
    double besideOwn = 0;
    double besideLamp = 0;
    double longest = 0;
    double unsaid = 0;
    double before = 0;
    world_replication::ShownInstead instead;
    Pose3D hung;
    Attach3D seat;
    for (int drawn = 0; drawn < kFrames; ++drawn) {
        // What is heard next finds each one's own.
        hung = drawn <= kOut ? *mirror.get(kLantern, kPose) : hung;
        instead.putBack(mirror);
        const bool kJumps = drawn == kJumpsIn || drawn == kJumpsOut;
        if (drawn == kIn) {
            RAWFRAME_EXPECT(
                mirror.insert(kPlayer, kAttach, Attach3D{.parent = kCoach, .x = 1, .y = 2, .z = 3}).has_value());
        } else if (drawn == kJumpsIn) {
            RAWFRAME_EXPECT(mirror.insert(kPlayer, kAttach, seat).has_value());
            RAWFRAME_EXPECT(mirror.insert(kPlayer, kCount, world::Jumps{1}).has_value());
        } else if (drawn == kJumpsOut) {
            mirror.get(kPlayer, kAttach)->parent = kPlayer;
            mirror.get(kPlayer, kCount)->count = 2;
        } else if (drawn == kOut) {
            // Out by the component taken off, and later by one that names itself.
            seat = *mirror.get(kPlayer, kAttach);
            RAWFRAME_EXPECT(mirror.remove(kPlayer, kAttach).has_value());
            RAWFRAME_EXPECT(mirror.remove(kLantern, kAttach).has_value());
            // Put down where it was last shown.
            *mirror.get(kLantern, kPose) = hung;
        }
        const double kSeat = (kStep * drawn) + 3;
        *mirror.get(kCoach, kPose) = Pose3D{.x = kStep * drawn, .qy = kHalf, .qw = kHalf};
        const double kAhead = drawn < kJumpsOut ? 1.8 : 100;
        *mirror.get(kPlayer, kPose) = Pose3D{.x = kSeat + kAhead, .y = 2, .z = -1, .qw = 1};
        *mirror.get(kLamp, kPose) = Pose3D{.qw = 1};
        ShownRiders shown;
        RAWFRAME_EXPECT((*presentation)->carry(mirror, instead, 1.0F / kFrames, shown).has_value());
        const Pose3D& kPlace = *mirror.get(kPlayer, kPose);
        if ((drawn >= kIn + kBoards && drawn < kOut) || (drawn >= kJumpsIn && drawn < kJumpsOut)) {
            besideSeat = std::max({besideSeat,
                                   std::abs(kPlace.x - kSeat),
                                   std::abs(kPlace.y - 2),
                                   std::abs(kPlace.z + 1),
                                   std::abs(double{kPlace.qy} - kHalf)});
        } else if (drawn < kIn || drawn >= kOut + kBoards) {
            besideOwn = std::max(besideOwn, std::abs(kPlace.x - kSeat - kAhead));
            besideOwn = std::max(besideOwn, drawn < kIn ? 0 : std::abs(mirror.get(kLantern, kPose)->x - hung.x));
        }
        if (drawn >= kBoards) {
            besideLamp = std::max(besideLamp, std::abs(mirror.get(kLamp, kPose)->x - kPlace.x));
        }
        if (drawn > 0) {
            const double kMoved = kPlace.x - before - kStep;
            longest = std::max(longest, kJumps ? 0 : std::abs(kMoved));
            unsaid = std::max(unsaid, std::abs(kMoved - shiftOf(shown, mirror, kPlayer)[0]));
        }
        before = kPlace.x;
    }
    RAWFRAME_EXPECT(besideSeat < 0.001 && besideOwn < 0.001 && besideLamp < 0.001);
    // No frame takes more than a share of the way, and what it takes is told.
    RAWFRAME_EXPECT(longest > 0.05 && longest < 0.15 && unsaid < 0.001);
    RAWFRAME_EXPECT(mirror.get(kRound, kPose)->y == 0 && mirror.get(kAbout, kPose)->y == 0);
}

RAWFRAME_TEST(SnapshotsSentInAFrameAreReadInTheOrderSent) {
    // Under water first sent before paused; then, after revision 4, paused
    // sent and under water after it.
    PresentedVolumes volumes;
    volumes.snapshots = {PresentedSnapshot{.name = "under_water", .active = true, .revision = 6},
                         PresentedSnapshot{.name = "paused", .active = true, .revision = 5},
                         PresentedSnapshot{.name = "storm", .active = true, .revision = 2}};
    volumes.revision = 6;
    const auto kSent = snapshotsSentAfter(volumes, 4);
    RAWFRAME_EXPECT(kSent.size() == 2);
    if (kSent.size() == 2) {
        RAWFRAME_EXPECT(kSent[0]->name == "paused" && kSent[1]->name == "under_water");
    }
    RAWFRAME_EXPECT(snapshotsSentAfter(volumes, 6).empty());
}
