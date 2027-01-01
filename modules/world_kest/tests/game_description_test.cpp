// Game descriptions: what parses, what is refused and where, and as hostile
// input: every sample game's description, mutated a line or a byte at a
// time, is read or refused with the line that refused it, never half read.

#include "../src/game_plans.h"
#include "game_harness.h"
#include "rawframe/document/json.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/layouts.h"
#include "rawframe/world_kest/loading_picture.h"
#include "rawframe/world_kest/settings.h"
#include "rawframe/world_kest/spawn_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::game_test;
using world_kest::parseGame;
using world_kest::WorldKestError;

namespace {

bool refusedAt(std::string_view text, WorldKestError error, std::string_view line) {
    auto game = parseGame(text);
    if (game.has_value() || game.error().code() != world_kest::code(error)) {
        return false;
    }
    for (const auto& field : game.error().context()) {
        if (field.key == "line") {
            return field.value == line;
        }
    }
    return false;
}

/// Whether the refusal of `text` says `value` under `key`; nothing for not at all.
bool refusalSays(std::string_view text, std::string_view key, std::string_view value) {
    const auto kGame = parseGame(text);
    std::string_view said;
    for (const auto& field : kGame.has_value() ? std::span<const result::ContextField>{} : kGame.error().context()) {
        said = field.key == key ? std::string_view{field.value} : said;
    }
    return !kGame.has_value() && said == value;
}

} // namespace

RAWFRAME_TEST(ARefusedLineNamesWhatItReadAndWhatIsNearest) {
    constexpr std::string_view kHead = "program p.kest\n"
                                       "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position\n"
                                       "component 5b1c9e22-4f07-4d3a-8c6b-91e7d2a0f4c8 a.coin Coin\n";
    const std::string kUnknown = std::string{kHead} + "system a.take simulation take read a.position write a.cion\n";
    RAWFRAME_EXPECT(refusalSays(kUnknown, "read", "a.cion") && refusalSays(kUnknown, "nearest", "a.coin"));
    const std::string kFar = std::string{kHead} + "spawn 1 velocity\n";
    RAWFRAME_EXPECT(refusalSays(kFar, "read", "velocity") && refusalSays(kFar, "nearest", ""));
    const std::string kLine = std::string{kHead} + "sytem a.take simulation take read a.coin\n";
    RAWFRAME_EXPECT(refusalSays(kLine, "read", "sytem") && refusalSays(kLine, "nearest", "system"));
    // A word of any length is not compared.
    RAWFRAME_EXPECT(refusalSays(std::string(100'000, 's') + "\n", "nearest", ""));
}

RAWFRAME_TEST(ADescriptionsFaultsAreToldTogether) {
    constexpr std::string_view kText = "program p.kest\n"
                                       "component my-coin a.coin Coin\n"
                                       "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position\n"
                                       "sytem a.take simulation take read a.coin\n"
                                       "navigation nowhere\n"
                                       "system a.move simulation move write a.positon\n"
                                       "system a.rest simulation rest write a.positon read a.coin\n"
                                       "system a.walk simulation walk read rawframe.navigation.agent\n"
                                       "spawn 1 a.chest\n"
                                       "spawn 1 a.cion\n";
    std::vector<result::Error> more;
    const auto kGame = parseGame(kText, &more);
    const auto kLine = [](const result::Error& error) {
        const auto kAt = std::ranges::find(error.context(), "line", &result::ContextField::key);
        return kAt == error.context().end() ? std::string{} : std::string{kAt->value} + " ";
    };
    std::string lines = kGame.has_value() ? std::string{} : kLine(kGame.error());
    for (const result::Error& each : more) {
        lines += kLine(each);
    }
    // By themselves wrong are 2, 4 and 5. Of the names, one is told once, and not at all where a refused line may
    // have brought it: `a.coin`, and the component that navigation brings.
    RAWFRAME_EXPECT(lines == "2 4 5 6 9 10 ");
    // The near name may stand on a refused line.
    RAWFRAME_EXPECT(!more.empty() && more.back().context().back().value == "a.coin");
    // Twenty at the most, and for who does not ask the first alone.
    std::string many;
    for (int each = 0; each < 50; ++each) {
        many += "sytem\n";
    }
    more.clear();
    RAWFRAME_EXPECT(!parseGame(many, &more).has_value() && more.size() == 19);
    RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "2"));
}

RAWFRAME_TEST(ANameIsFoundInStepsOfTheLogarithm) {
    std::vector<std::string> names;
    for (int each = 0; each < 4096; ++each) {
        names.push_back("game.part" + std::to_string(each * 7919 % 4096));
    }
    names.emplace_back("game.part5");
    world_kest::NameIndex index;
    index.make(names, std::identity{});
    for (const std::string& name : names) {
        std::size_t looked = 0;
        const std::string* const kFound = index.find(names, std::identity{}, name, &looked);
        RAWFRAME_EXPECT(kFound != nullptr && *kFound == name && looked <= 14);
    }
    // Of two the first, and none for a name that is not there.
    RAWFRAME_EXPECT(index.find(names, std::identity{}, "game.part5") != &names.back());
    RAWFRAME_EXPECT(index.find(names, std::identity{}, "game.part4096") == nullptr);
    // One that grew is still searched whole.
    names.emplace_back("game.late");
    RAWFRAME_EXPECT(index.find(names, std::identity{}, "game.late") == &names.back());
}

RAWFRAME_TEST(ADescriptionIsBounded) {
    const auto kComponents = [](std::size_t count) {
        std::string text = "program p.kest\n";
        for (std::size_t each = 1; each <= count; ++each) {
            std::array<char, 64> line{};
            std::snprintf(line.data(), line.size(), "component 0d3f8a3e-7c55-4b8e-9d0e-%012zx a.c%zu A\n", each, each);
            text += line.data();
        }
        return text;
    };
    RAWFRAME_EXPECT(parseGame(kComponents(world_kest::kMaximumGameComponents)).has_value());
    // A bound is told once, by the first line past it, and the other faults beside it.
    std::vector<result::Error> more;
    const auto kPast = parseGame(kComponents(world_kest::kMaximumGameComponents + 40) + "sytem\n", &more);
    RAWFRAME_EXPECT(!kPast.has_value() &&
                    kPast.error().context()[0].value == std::to_string(world_kest::kMaximumGameComponents + 2));
    RAWFRAME_EXPECT(more.size() == 1);
    std::string messages = "program p.kest\n";
    for (int each = 0; each < 84; ++each) {
        messages += "message m" + std::to_string(each) + " M\n";
    }
    more.clear();
    RAWFRAME_EXPECT(!parseGame(messages + "sytem\n", &more).has_value() && more.size() == 1);
    const std::string kSpawns = "program p.kest\ncomponent 0d3f8a3e-7c55-4b8e-9d0e-000000000001 a.c A\n";
    RAWFRAME_EXPECT(parseGame(kSpawns + "spawn 1048575 a.c\nspawn 1 a.c\n").has_value());
    more.clear();
    RAWFRAME_EXPECT(!parseGame(kSpawns + "spawn 1048576 a.c\nspawn 1 a.c\nspawn 1 a.c\n", &more).has_value());
    RAWFRAME_EXPECT(more.empty());
    // A line's words, a description's bytes, and a word a save has already.
    std::string line = "save w.save";
    for (std::size_t each = 2; each < world_kest::kMaximumGameWords; ++each) {
        line += " a" + std::to_string(each);
    }
    RAWFRAME_EXPECT(refusalSays("program p.kest\n" + line + " again\n", "most", "4096"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nsave w.save a b a\n", WorldKestError::BadGameLine, "2"));
    // Nor is a name that stands on a line past a bound told as unknown.
    more.clear();
    RAWFRAME_EXPECT(
        !parseGame(kComponents(world_kest::kMaximumGameComponents + 1) + "spawn 1 a.c4097\n", &more).has_value() &&
        more.empty());
    RAWFRAME_EXPECT(refusedAt("program p.kest\n" + line + "\n", WorldKestError::UnknownName, "2"));
    RAWFRAME_EXPECT(refusedAt(
        "program p.kest\n" + std::string(world_kest::kMaximumGameBytes, '\n'), WorldKestError::BadGameLine, "1"));
}

RAWFRAME_TEST(AGameDescriptionParses) {
    auto game = parseGame("# movers\n"
                          "program movers.kest\n"
                          "\n"
                          "system a.move simulation integrate entities write a.position read a.velocity after a.input "
                          "random drift\n"
                          "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position  # later is fine\n"
                          "component 5b1c9e22-4f07-4d3a-8c6b-91e7d2a0f4c8 a.velocity Velocity\r\n"
                          "spawn 2 a.position x=1 a.velocity\n");
    RAWFRAME_EXPECT(game.has_value());
    if (!game.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(game->program == "movers.kest");
    // The two declared, then the engine's persistent identity and layer,
    // which any entity may carry.
    RAWFRAME_EXPECT(game->components.size() == 4 && game->components[1].kestType == "Velocity" &&
                    game->components[2].name == "rawframe.world.persistent" &&
                    game->components[3].name == "rawframe.world.layer");
    RAWFRAME_EXPECT(game->systems.size() == 1 && game->systems[0].columns.size() == 3);
    RAWFRAME_EXPECT(game->systems[0].columns[0].entities);
    RAWFRAME_EXPECT(game->systems[0].columns[1].access == world::Access::Write);
    RAWFRAME_EXPECT((game->systems[0].randomStreams == std::vector<std::string>{"drift"}));
    RAWFRAME_EXPECT((game->systems[0].after == std::vector<std::string>{"a.input"}));
    RAWFRAME_EXPECT(game->spawns.size() == 1 && game->spawns[0].count == 2);
    RAWFRAME_EXPECT(game->spawns[0].components.size() == 2 && game->spawns[0].components[0].fields.size() == 1);
}

RAWFRAME_TEST(PredictionIsDeclaredByLine) {
    auto game = parseGame("program p.kest\n"
                          "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position\n"
                          "system a.move simulation move write a.position predicted\n"
                          "system a.other simulation other predicted write a.position\n"
                          "system a.server simulation serve read a.position\n"
                          "predict a.position\n"
                          "interpolate a.position\n"
                          "own a.position\n");
    RAWFRAME_EXPECT(game.has_value());
    if (!game.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(game->systems[0].predicted && game->systems[1].predicted && !game->systems[2].predicted);
    RAWFRAME_EXPECT(game->systems[0].columns.size() == 1 && game->systems[1].columns.size() == 1);
    RAWFRAME_EXPECT((game->predicted == std::vector<std::string>{"a.position"}));
    RAWFRAME_EXPECT((game->interpolated == std::vector<std::string>{"a.position"}));
    RAWFRAME_EXPECT((game->own == std::vector<std::string>{"a.position"}));
    RAWFRAME_EXPECT(refusedAt("program p.kest\npredict\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\ninterpolate\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nown\n", WorldKestError::BadGameLine, "2"));
    // Kept to its holder only where it replicates.
    const std::array<std::string, 1> kOwn = {"a.position"};
    const auto kUnreplicated = replicatedAmong(*game, kOwn, "kept");
    RAWFRAME_EXPECT(!kUnreplicated.has_value() && kUnreplicated.error().description() == "kept");
    game->replicated.emplace_back("a.position");
    const auto kReplicated = replicatedAmong(*game, kOwn, "kept");
    RAWFRAME_EXPECT(kReplicated.has_value() && kReplicated->size() == 1 &&
                    kReplicated->front() == game->components[0].id);
}

RAWFRAME_TEST(ControlsAreDeclaredByLine) {
    constexpr std::string_view kHead = "program p.kest\n"
                                       "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.stick Stick\n";
    auto game = parseGame(std::string{kHead} + "input a.stick\nactions a.actions\nsample sample.kest sample\n");
    RAWFRAME_EXPECT(game.has_value() && game->controls.has_value() && game->controls->actions == "a.actions" &&
                    game->controls->program == "sample.kest" && game->controls->entry == "sample");
    RAWFRAME_EXPECT(parseGame(kHead).has_value() && !parseGame(kHead)->controls.has_value());
    // Together, once each, and with an input line.
    RAWFRAME_EXPECT(
        refusedAt(std::string{kHead} + "input a.stick\nactions a.actions\n", WorldKestError::BadGameLine, "4"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kHead} + "actions a.actions\nsample s.kest f\n", WorldKestError::BadGameLine, "4"));
    RAWFRAME_EXPECT(refusedAt(std::string{kHead} + "input a.stick\nactions a b\n", WorldKestError::BadGameLine, "4"));
    RAWFRAME_EXPECT(refusedAt(std::string{kHead} + "input a.stick\nsample s.kest\n", WorldKestError::BadGameLine, "4"));
}

RAWFRAME_TEST(QueuesAreDeclaredByLine) {
    constexpr std::string_view kHead = "program p.kest\n"
                                       "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.mark Mark\n";
    auto game = parseGame(std::string{kHead} + "queue hits Hit lasts 3 holds 16\nqueue misses Miss lasts 1\n" +
                          "system a.send simulation send read a.mark writes hits\n" +
                          "system a.hear simulation hear read a.mark reads hits reads misses\n");
    RAWFRAME_EXPECT(game.has_value() && game->queues.size() == 2 && game->queues[0].lasts == 3 &&
                    game->queues[0].holds == 16 && game->queues[1].holds == 1024 &&
                    game->systems[0].writes == std::vector<std::string>{"hits"} &&
                    game->systems[1].reads == (std::vector<std::string>{"hits", "misses"}));
    // A line's shape, counts from 1 to 65536 in their one spelling, and a
    // name once.
    for (const std::string_view kLine : {"queue hits Hit\n",
                                         "queue hits Hit lasts 0\n",
                                         "queue hits Hit lasts 65537\n",
                                         "queue hits Hit lasts 03\n",
                                         "queue hits Hit lasts 2 holds\n",
                                         "queue hits Hit lasts 2 keeps 4\n",
                                         "queue Hits Hit lasts 2\n"}) {
        RAWFRAME_EXPECT(refusedAt(std::string{kHead} + std::string{kLine}, WorldKestError::BadGameLine, "3"));
    }
    RAWFRAME_EXPECT(refusedAt(
        std::string{kHead} + "queue hits Hit lasts 2\nqueue hits Hit lasts 2\n", WorldKestError::BadGameLine, "4"));
    // A system writes and reads declared queues, once each, and is not
    // predicted.
    RAWFRAME_EXPECT(!parseGame(std::string{kHead} + "system a.send simulation send read a.mark writes hits\n"));
    RAWFRAME_EXPECT(!parseGame(std::string{kHead} + "queue hits Hit lasts 2\n" +
                               "system a.send simulation send read a.mark reads hits reads hits\n"));
    RAWFRAME_EXPECT(!parseGame(std::string{kHead} + "queue hits Hit lasts 2\n" +
                               "system a.send simulation send read a.mark writes hits predicted\n"));
}

RAWFRAME_TEST(AudioIsDeclaredByLine) {
    auto game = parseGame("program p.kest\nmixer game.mixer\nsound 00000000000000a1 steps.sound\n"
                          "sound 00000000000000a2 shot.sound\n");
    RAWFRAME_EXPECT(game.has_value() && game->audio.has_value() && game->audio->mixer == "game.mixer" &&
                    game->audio->sounds.size() == 2 && game->audio->sounds[1].id == 0xa2 &&
                    game->audio->sounds[1].path == "shot.sound");
    RAWFRAME_EXPECT(!parseGame("program p.kest\n")->audio.has_value());
    RAWFRAME_EXPECT(refusedAt("program p.kest\nsound 00000000000000a1 a.sound\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nsound a1 a.sound\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nsound 00000000000000a1 a.sound\nsound 00000000000000a1 "
                              "b.sound\n",
                              WorldKestError::BadGameLine,
                              "4"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nmixer n\n", WorldKestError::BadGameLine, "3"));

    // An acoustics document is named once, with a mixer, and its name said
    // when it is named again or without one.
    const auto kNamed = [](std::string_view text, std::string_view line, std::string_view file) {
        auto refused = parseGame(text);
        if (refused.has_value() || refused.error().code() != world_kest::code(WorldKestError::BadGameLine)) {
            return false;
        }
        bool atLine = false;
        bool ofFile = false;
        for (const auto& field : refused.error().context()) {
            atLine = atLine || (field.key == "line" && field.value == line);
            ofFile = ofFile || (field.key == "file" && field.value == file);
        }
        return atLine && ofFile;
    };
    auto heard = parseGame("program p.kest\nacoustics level.acoustics\nmixer game.mixer\n");
    RAWFRAME_EXPECT(heard.has_value() && heard->audio.has_value() && heard->audio->acoustics == "level.acoustics");
    RAWFRAME_EXPECT(parseGame("program p.kest\nmixer m\n")->audio->acoustics.empty());
    RAWFRAME_EXPECT(
        kNamed("program p.kest\nmixer m\nacoustics a.acoustics\nacoustics b.acoustics\n", "4", "b.acoustics"));
    RAWFRAME_EXPECT(kNamed("program p.kest\nacoustics a.acoustics\n", "2", "a.acoustics"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nacoustics\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nacoustics a b\n", WorldKestError::BadGameLine, "3"));

    // A music document is named once, with a mixer.
    auto scored = parseGame("program p.kest\nmusic game.music\nmixer game.mixer\n");
    RAWFRAME_EXPECT(scored.has_value() && scored->audio.has_value() && scored->audio->music == "game.music");
    RAWFRAME_EXPECT(parseGame("program p.kest\nmixer m\n")->audio->music.empty());
    RAWFRAME_EXPECT(
        refusedAt("program p.kest\nmixer m\nmusic a.music\nmusic b.music\n", WorldKestError::BadGameLine, "4"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmusic a.music\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nmusic\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nmixer m\nmusic a b\n", WorldKestError::BadGameLine, "3"));
}

RAWFRAME_TEST(InterestIsDeclaredByLine) {
    constexpr std::string_view kProgram = "program p.kest\n"
                                          "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position\n";
    auto game = parseGame(std::string{kProgram} + "interest a.position x y within 40.5\n");
    RAWFRAME_EXPECT(game.has_value() && game->interest.has_value());
    if (!game.has_value() || !game->interest.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(game->interest->component == "a.position" && game->interest->radius == 40.5);
    RAWFRAME_EXPECT((game->interest->axes == std::vector<std::string>{"x", "y"}));
    // No field, four fields, no radius, a radius that is not positive, a
    // second line, and an undeclared component.
    for (const std::string_view kLine : {"interest a.position within 4\n",
                                         "interest a.position x y z w within 4\n",
                                         "interest a.position x y\n",
                                         "interest a.position x within 0\n",
                                         "interest a.position x within nan\n",
                                         "interest a.position x within 4\n\ninterest a.position y within 4\n"}) {
        RAWFRAME_EXPECT(refusedAt(std::string{kProgram} + std::string{kLine}, WorldKestError::BadGameLine, "3") ||
                        refusedAt(std::string{kProgram} + std::string{kLine}, WorldKestError::BadGameLine, "5"));
    }
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "interest a.velocity x within 4\n", WorldKestError::UnknownName, "3"));
}

RAWFRAME_TEST(MappedEntitiesAreDeclaredByLine) {
    RAWFRAME_EXPECT(parseGame("program p.kest\n")->mapped == world_replication::kMappedByDefault);
    const auto kGame = parseGame("program p.kest\nmapped 16384\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->mapped == 16384);
    // No count, two, one not past the default, one past the most, and a
    // second line.
    for (const std::string_view kLine : {"mapped\n",
                                         "mapped 8192 8192\n",
                                         "mapped 4096\n",
                                         "mapped 65537\n",
                                         "mapped -1\n",
                                         "mapped 8192\nmapped 8192\n"}) {
        RAWFRAME_EXPECT(refusedAt("program p.kest\n" + std::string{kLine}, WorldKestError::BadGameLine, "2") ||
                        refusedAt("program p.kest\n" + std::string{kLine}, WorldKestError::BadGameLine, "3"));
    }
}

RAWFRAME_TEST(ScansAreDeclaredByLine) {
    constexpr std::string_view kHead = "program p.kest\n"
                                       "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position\n"
                                       "component 1e4f9b4f-8d66-4c9f-ae1f-3b72f4d5c6b2 a.tally Tally\n";
    const auto kGame =
        parseGame(std::string{kHead} + "system a.survey simulation survey write a.tally scan a.position\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->systems.size() == 1 &&
                    (kGame->systems[0].scans == std::vector<std::string>{"a.position"}));
    // Not what it writes, nor in a predicted system, nor an undeclared
    // component.
    RAWFRAME_EXPECT(refusedAt(std::string{kHead} + "system a.shift simulation shift write a.position scan a.position\n",
                              WorldKestError::BadGameLine,
                              "4"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kHead} + "system a.guess simulation guess write a.tally scan a.position predicted\n",
                  WorldKestError::BadGameLine,
                  "4"));
    RAWFRAME_EXPECT(refusedAt(std::string{kHead} + "system a.survey simulation survey write a.tally scan a.velocity\n",
                              WorldKestError::UnknownName,
                              "4"));
}

RAWFRAME_TEST(AGameThatInterpolatesPosesInterpolatesJumpsWithThem) {
    constexpr std::string_view kHead = "program p.kest\nphysics3d gravity 0 -9.8 0\n"
                                       "replicate rawframe.physics3d.pose rawframe.world.jumps\n";
    RAWFRAME_EXPECT(parseGame(kHead).has_value());
    RAWFRAME_EXPECT(
        parseGame(std::string{kHead} + "interpolate rawframe.physics3d.pose rawframe.world.jumps\n").has_value());
    const auto kAlone = parseGame(std::string{kHead} + "interpolate rawframe.physics3d.pose\n");
    RAWFRAME_EXPECT(!kAlone.has_value() && kAlone.error().description().contains("rawframe.world.jumps"));
}

RAWFRAME_TEST(PhysicsIsDeclaredByLine) {
    auto game = parseGame("program p.kest\nphysics2d gravity 0.5 -9.8 substeps 8\n"
                          "spawn 1 rawframe.physics2d.body width=1 rawframe.physics2d.pose y=2\n");
    RAWFRAME_EXPECT(game.has_value() && game->physics.has_value());
    if (!game.has_value() || !game->physics.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(game->physics->dimensions == 2 && game->physics->gravityX == 0.5F &&
                    game->physics->gravityY == -9.8F && game->physics->substeps == 8);
    // The engine's fourteen components (AirDrag2D the last), under their
    // engine names, and its persistent identity and layer.
    RAWFRAME_EXPECT(game->components.size() == 16 && game->components[0].name == "rawframe.physics2d.body" &&
                    game->components[1].kestType == "Pose2D");
    const auto kDefaults = parseGame("program p.kest\nphysics2d\n");
    RAWFRAME_EXPECT(kDefaults.has_value() && kDefaults->physics->gravityY == -10.0F &&
                    kDefaults->physics->substeps == 4);
    // In three dimensions: three numbers of gravity, and the fourteen
    // 3D components.
    const auto kThree = parseGame("program p.kest\nphysics3d gravity 0 -9.8 1.5\n");
    RAWFRAME_EXPECT(kThree.has_value() && kThree->physics->dimensions == 3 && kThree->physics->gravityZ == 1.5F &&
                    kThree->components.size() == 16 && kThree->components[1].name == "rawframe.physics3d.pose");
    for (const std::string_view kLine : {"physics2d gravity 1\n",
                                         "physics2d spin 3\n",
                                         "physics2d substeps four\n",
                                         "physics2d substeps 0\n",
                                         "physics3d substeps 65\n",
                                         "physics2d bodies 0\n",
                                         "physics3d bodies 16385\n",
                                         "physics2d\nphysics2d\n",
                                         "physics3d gravity 0 -10\n",
                                         "physics2d\nphysics3d\n"}) {
        const std::string kText = "program p.kest\n" + std::string{kLine};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "2") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "3"));
    }
}

RAWFRAME_TEST(APhysicsLineSaysHowManyBodiesAWorldHolds) {
    for (const std::string kDimensions : {"2d", "3d"}) {
        const auto kGame = [&kDimensions](std::string_view room) {
            const std::string kName = "rawframe.physics" + kDimensions;
            const std::string kBody = " " + kName + ".body " + kName + ".pose";
            // The last has no velocity, so the step makes no body of it.
            return *parseGame("program p.kest\nphysics" + kDimensions + std::string{room} + "\nspawn 4000" + kBody +
                              " " + kName + ".velocity\nspawn 97 " + kName + ".velocity" + kBody + "\nspawn 1" + kBody +
                              "\n");
        };
        const world_kest::GameDescription kRoomy = kGame(" bodies 16384");
        RAWFRAME_EXPECT(kRoomy.physics->bodies == 16384 && world_kest::roomForBodies(kRoomy).has_value());
        RAWFRAME_EXPECT(world_kest::roomForBodies(kGame(" bodies 4097")).has_value());
        // One more than there is room for unless the line says otherwise.
        const auto kFull = world_kest::roomForBodies(kGame(""));
        RAWFRAME_EXPECT(!kFull.has_value() && std::ranges::any_of(kFull.error().context(), [](const auto& field) {
            return field.key == "made" && field.value == "4097";
        }));
    }
}

RAWFRAME_TEST(MeshesAreDeclaredByLineAndNamedByFile) {
    const std::string kHead = "program p.kest\nphysics3d\n";
    const auto kGame = parseGame(kHead + "mesh 00000000000000a1 hill.gltf\nmesh 00000000000000a2 cave.glb\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->meshes.size() == 2 && kGame->meshes[1].id == 0xA2 &&
                    kGame->meshes[1].path == "cave.glb");
    if (kGame.has_value()) {
        // A spawn names a mesh by its file, and a class by its name.
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "rawframe.physics3d.mesh", {"mesh", "cave.glb"}) == "162");
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "rawframe.physics3d.mesh", {"mesh", "7"}) == "7");
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "rawframe.physics3d.body", {"mesh", "cave.glb"}) == "cave.glb");
    }
    for (const std::string_view kLines : {"mesh 00000000000000a1\n",
                                          "mesh 0000000000000000 hill.gltf\n",
                                          "mesh a1 hill.gltf\n",
                                          "mesh 00000000000000a1 hill.gltf\nmesh 00000000000000a1 cave.glb\n",
                                          "mesh 00000000000000a1 hill.gltf\nmesh 00000000000000a2 hill.gltf\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(TexturesAreDeclaredByLine) {
    const std::string kHead = "program p.kest\ncomponent 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f90 g.look Sprite\n";
    const auto kGame = parseGame(kHead + "texture 00000000000000b1 runner.png\ntexture 00000000000000b2 tiles.png\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->textures.size() == 2 && kGame->textures[1].id == 0xB2 &&
                    kGame->textures[1].path == "tiles.png");
    if (kGame.has_value()) {
        // A sprite names its texture by file; another component keeps it.
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "g.look", {"texture", "tiles.png"}) == "178");
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "g.other", {"texture", "tiles.png"}) == "tiles.png");
    }
    for (const std::string_view kLines : {"texture 00000000000000b1\n",
                                          "texture 0000000000000000 runner.png\n",
                                          "texture 00000000000000b1 a.png\ntexture 00000000000000b1 b.png\n",
                                          "texture 00000000000000b1 a.png\ntexture 00000000000000b2 a.png\n",
                                          // A client's view is a presentation component.
                                          "camera 12\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(VisualEffectsAreDeclaredByLineAndReadFromTheirDocuments) {
    const std::filesystem::path kDirectory = test::scratchDirectory("vfx");
    std::filesystem::create_directories(kDirectory);
    const auto kWrite = [&kDirectory](std::string_view name, std::string_view text) {
        std::FILE* file = std::fopen((kDirectory / name).string().c_str(), "wb");
        std::fwrite(text.data(), 1, text.size(), file);
        std::fclose(file);
    };
    const std::string kSparks = "{\n  \"kind\": \"particles.vfx\",\n  \"formatVersion\": 1,\n  \"emitters\": [\n    {\n"
                                "      \"name\": \"sparks\",\n      \"capacity\": 64,\n      \"rate\": 20,\n"
                                "      \"lifetime\": 0.5\n    }\n  ]\n}\n";
    kWrite("p.kest", "module p\n");
    kWrite("g.game", "program p.kest\nvfx 00000000000000e1 sparks.rfvfx\n");
    kWrite("sparks.rfvfx", kSparks);
    // Without a sidecar naming its importer it has no resource.
    RAWFRAME_EXPECT(!world_kest::GameFiles::fromDirectory(kDirectory / "g.game").has_value());
    kWrite("sparks.rfvfx.rfmeta",
           "{\n  \"schema\": 1,\n  \"resourceId\": \"46837f0a03812629d3a7e3df63fa0905\",\n  \"importer\": "
           "\"rawframe.vfx\"\n}\n");
    const auto kGame = world_kest::GameFiles::fromDirectory(kDirectory / "g.game");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->vfx().size() == 1 && kGame->vfx()[0].id == 0xE1 &&
                    kGame->vfx()[0].document->emitters.size() == 1 && kGame->vfx()[0].document->emitters[0].rate == 20);
    // Named from a root, by a way out of the game or by a link out of it,
    // it is not read, though it is there.
    const std::filesystem::path kElsewhere = kDirectory / "elsewhere";
    std::filesystem::create_directories(kElsewhere);
    std::filesystem::create_symlink(kDirectory / "sparks.rfvfx", kElsewhere / "linked.rfvfx");
    std::filesystem::copy_file(kDirectory / "sparks.rfvfx.rfmeta", kElsewhere / "linked.rfvfx.rfmeta");
    kWrite("elsewhere/p.kest", "module p\n");
    // A link to itself is no file of the game, and ends nothing.
    std::filesystem::create_symlink("itself.kest", kElsewhere / "itself.kest");
    for (const std::string& kNamed : {(kDirectory / "sparks.rfvfx").generic_string(),
                                      std::string{"../sparks.rfvfx"},
                                      std::string{"linked.rfvfx"},
                                      std::string{"a\xff.rfvfx"}}) {
        kWrite("elsewhere/g.game", "program p.kest\nvfx 00000000000000e1 " + kNamed + "\n");
        RAWFRAME_EXPECT(!world_kest::GameFiles::fromDirectory(kElsewhere / "g.game").has_value());
    }
    // One whose document does not read is no game's.
    kWrite("sparks.rfvfx", "{}\n");
    RAWFRAME_EXPECT(!world_kest::GameFiles::fromDirectory(kDirectory / "g.game").has_value());
    std::filesystem::remove_all(kDirectory);
    for (const std::string_view kLines : {"vfx 00000000000000e1\n",
                                          "vfx 0000000000000000 a.rfvfx\n",
                                          "vfx 00000000000000e1 a.rfvfx\nvfx 00000000000000e1 b.rfvfx\n",
                                          "vfx 00000000000000e1 a.rfvfx\nvfx 00000000000000e2 a.rfvfx\n"}) {
        const std::string kText = "program p.kest\n" + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "2") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "3"));
    }
}

RAWFRAME_TEST(FontsAndLabelsAreDeclaredByLine) {
    const std::string kHead = "program p.kest\ntext hud.strings\n";
    const auto kGame = parseGame(kHead + "font 00000000000000f1 sans.ttf\nlabel 00000000000000a1 hud.strings hud.hit\n"
                                         "label 00000000000000a2 hud.strings hud.score points\n"
                                         "label 00000000000000a3 hud.strings hud.purse coins goal\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->fonts.size() == 1 && kGame->fonts[0].id == 0xF1 &&
                    kGame->fonts[0].path == "sans.ttf" && kGame->labels.size() == 3 &&
                    kGame->labels[0].arguments.empty() && kGame->labels[1].id == 0xA2 &&
                    kGame->labels[1].table == "hud.strings" && kGame->labels[1].key == "hud.score" &&
                    kGame->labels[1].arguments == std::vector<std::string>{"points"});
    // Two arguments at most, each its own name.
    RAWFRAME_EXPECT(kGame.has_value() && kGame->labels[2].arguments == (std::vector<std::string>{"coins", "goal"}));
    for (const std::string_view kLines :
         {"font 00000000000000f1\n",
          "font 0000000000000000 sans.ttf\n",
          "font 00000000000000f1 a.ttf\nfont 00000000000000f1 b.ttf\n",
          "font 00000000000000f1 a.ttf\nfont 00000000000000f2 a.ttf\n",
          "label 00000000000000a1 hud.strings\n",
          "label 0000000000000000 hud.strings hud.hit\n",
          "label 00000000000000a1 hud.strings hud.hit points more most\n",
          "label 00000000000000a1 hud.strings hud.hit points points\n",
          "label 00000000000000a1 hud.strings a\nlabel 00000000000000a1 hud.strings b\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
    // A label's table is one a text line names, wherever that line is.
    RAWFRAME_EXPECT(refusedAt(kHead + "label 00000000000000a1 menu.strings play\n", WorldKestError::UnknownName, "3"));
    RAWFRAME_EXPECT(parseGame("label 00000000000000a1 hud.strings hud.hit\n" + kHead).has_value());
}

RAWFRAME_TEST(RenderTexturesAreDeclaredByLine) {
    const std::string kHead = "program p.kest\ncomponent 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f91 g.look Model\n";
    const auto kGame = parseGame(kHead + "rendertexture 00000000000000d1 256 128\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->renderTextures.size() == 1 && kGame->renderTextures[0].id == 0xD1 &&
                    kGame->renderTextures[0].width == 256 && kGame->renderTextures[0].height == 128 &&
                    kGame->renderTextures[0].update == world_kest::RenderTextureUpdate::EveryFrame);
    // Drawn every frame unless declared drawn on demand.
    const auto kAsked = parseGame(kHead + "rendertexture 00000000000000d1 256 128 on_demand\n"
                                          "rendertexture 00000000000000d2 64 64 every_frame\n");
    RAWFRAME_EXPECT(kAsked.has_value() && kAsked->renderTextures.size() == 2 &&
                    kAsked->renderTextures[0].update == world_kest::RenderTextureUpdate::OnDemand &&
                    kAsked->renderTextures[1].update == world_kest::RenderTextureUpdate::EveryFrame);
    // Its identity is no other texture's; each side 1 to 4096 pixels; its
    // update one of the two.
    for (const std::string_view kLines : {"rendertexture 00000000000000d1 256\n",
                                          "rendertexture 0000000000000000 256 128\n",
                                          "rendertexture 00000000000000d1 0 128\n",
                                          "rendertexture 00000000000000d1 256 4097\n",
                                          "rendertexture 00000000000000d1 25.5 128\n",
                                          "rendertexture 00000000000000d1 256 128 sometimes\n",
                                          "rendertexture 00000000000000d1 256 128 on_demand more\n",
                                          "texture 00000000000000d1 a.png\nrendertexture 00000000000000d1 256 128\n",
                                          "rendertexture 00000000000000d1 256 128\ntexture 00000000000000d1 a.png\n",
                                          "rendertexture 00000000000000d1 2 2\nrendertexture 00000000000000d1 4 4\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(SplitScreenLayoutsAreDeclaredByLine) {
    const std::string kHead = "program p.kest\ncomponent 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f91 g.look Model\n";
    const auto kGame =
        parseGame(kHead + "layout 2 0 0 0.5 1 0.5 0 0.5 1\nlayout 3 0 0 1 0.5 0 0.5 0.5 0.5 0.5 0.5 0.5 0.5\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->layouts.size() == 2 && kGame->layouts[0].players == 2 &&
                    kGame->layouts[0].regions.size() == 2 && kGame->layouts[0].regions[1].x == 0.5F &&
                    kGame->layouts[0].regions[1].width == 0.5F && kGame->layouts[1].players == 3 &&
                    kGame->layouts[1].regions[2].y == 0.5F);
    // Two to four players, a region each, inside the window, a
    // count laid out once.
    for (const std::string_view kLines : {"layout 1 0 0 1 1\n",
                                          "layout 5 0 0 1 1 0 0 1 1 0 0 1 1 0 0 1 1 0 0 1 1\n",
                                          "layout 2 0 0 0.5 1\n",
                                          "layout 2 0 0 0.5 1 0.5 0 0.5 1 0\n",
                                          "layout 2 0 0 0.5 1 0.6 0 0.5 1\n",
                                          "layout 2 0 0 0 1 0.5 0 0.5 1\n",
                                          "layout 2.5 0 0 0.5 1 0.5 0 0.5 1\n",
                                          "layout 2 0 0 0.5 1 0.5 0 0.5 1\nlayout 2 0 0 1 0.5 0 0.5 1 0.5\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(AUiSaysTheViewItIsDesignedFor) {
    const std::string kHead = "program demo.kest\n";
    const auto kPlain = parseGame(kHead + "ui game.ui\n");
    RAWFRAME_EXPECT(kPlain.has_value() && kPlain->ui == "game.ui" && !kPlain->uiDesign.has_value());
    const auto kDesigned = parseGame(kHead + "ui game.ui designed 1920 1080 least 0.5\n");
    RAWFRAME_EXPECT(kDesigned.has_value() && kDesigned->uiDesign.has_value() && kDesigned->uiDesign->width == 1920 &&
                    kDesigned->uiDesign->height == 1080 && kDesigned->uiDesign->least == 0.5F);
    for (const std::string_view kLine : {"ui game.ui designed 1920\n",
                                         "ui game.ui designed 0 1080\n",
                                         "ui game.ui designed 1920.5 1080\n",
                                         "ui game.ui designed 1920 1080 least 0\n",
                                         "ui game.ui designed 1920 1080 most 2\n",
                                         "ui game.ui sized 1920 1080\n"}) {
        RAWFRAME_EXPECT(!parseGame(kHead + std::string{kLine}).has_value());
    }
}

RAWFRAME_TEST(AConstrainedAspectIsDeclaredByLine) {
    const std::string kHead = "program p.kest\ncomponent 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f91 g.look Model\n";
    const auto kGame = parseGame(kHead + "aspect 4 3\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->aspect.has_value() && kGame->aspect->width == 4 &&
                    kGame->aspect->height == 3 && kGame->aspect->bars == (std::array<std::uint8_t, 3>{}));
    const auto kColored = parseGame(kHead + "aspect 16 9 32 0 255\n");
    RAWFRAME_EXPECT(kColored.has_value() && kColored->aspect.has_value() &&
                    kColored->aspect->bars == (std::array<std::uint8_t, 3>{32, 0, 255}));
    const auto kFilled = parseGame(kHead);
    RAWFRAME_EXPECT(kFilled.has_value() && !kFilled->aspect.has_value());
    // Two whole numbers from one, once.
    for (const std::string_view kLines : {"aspect 16\n",
                                          "aspect 16 0\n",
                                          "aspect 16.5 9\n",
                                          "aspect 16 9 1\n",
                                          "aspect 16 9 0 0 256\n",
                                          "aspect 16 9 0 0.5 0\n",
                                          "aspect 16 9\naspect 4 3\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(AGameNamesOneUiDocument) {
    const std::string kHead = "program p.kest\n"
                              "component 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f91 g.hud Node\n";
    const auto kGame = parseGame(kHead + "ui g.ui\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->ui == "g.ui");
    // One document, which nests the nodes: the lines that did are
    // gone.
    for (const std::string_view kLines :
         {"ui\n", "ui g.ui\nui h.ui\n", "ui g.bar in g.hud\n", "ui g.bar shows g.sign\n"}) {
        RAWFRAME_EXPECT(refusedAt(kHead + std::string{kLines}, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kHead + std::string{kLines}, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(MaterialsAreDeclaredByLine) {
    const std::string kHead = "program p.kest\ncomponent 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f91 g.look Model\n";
    const auto kGame =
        parseGame(kHead + "material 00000000000000c1 brass.rfmaterial\nmaterial 00000000000000c2 stone.rfmaterial\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->materials.size() == 2 && kGame->materials[1].id == 0xC2 &&
                    kGame->materials[1].path == "stone.rfmaterial");
    for (const std::string_view kLines :
         {"material 00000000000000c1\n",
          "material 0000000000000000 brass.rfmaterial\n",
          "material 00000000000000c1 a.rfmaterial\nmaterial 00000000000000c1 b.rfmaterial\n",
          "material 00000000000000c1 a.rfmaterial\nmaterial 00000000000000c2 a.rfmaterial\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(CoversAreDeclaredByLineAndNamedByFile) {
    const std::string kHead =
        "program p.kest\ncomponent 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f91 g.grown rawframe.model.Cover\n";
    const auto kGame = parseGame(kHead + "cover 00000000000000e1 field.cover\ncover 00000000000000e2 verge.cover\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->covers.size() == 2 && kGame->covers[1].id == 0xE2 &&
                    kGame->covers[1].path == "verge.cover");
    if (kGame.has_value()) {
        // The component that shows one names it by its file, and no other.
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "g.grown", {"cover", "verge.cover"}) == "226");
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "g.grown", {"thinned", "verge.cover"}) == "verge.cover");
        RAWFRAME_EXPECT(world_kest::spawnValue(*kGame, "g.other", {"cover", "verge.cover"}) == "verge.cover");
    }
    for (const std::string_view kLines : {"cover 00000000000000e1\n",
                                          "cover 00000000000000e1 field.cover\ncover 00000000000000e1 verge.cover\n",
                                          "cover 00000000000000e1 field.cover\ncover 00000000000000e2 field.cover\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
}

RAWFRAME_TEST(AGameIsTheSameWhateverEndsItsLines) {
    // Git may end a checkout's lines with CRLF on Windows: the game reads
    // all the same, and a player of it joins a server of the other.
    const auto kRead = [](std::string_view named, bool carriageReturns) {
        const std::filesystem::path kDirectory = test::scratchDirectory(named);
        std::filesystem::create_directories(kDirectory);
        const auto kWrite = [&](std::string_view name, std::string_view text) {
            std::string ended;
            for (const char kEach : text) {
                ended += kEach == '\n' && carriageReturns ? std::string{"\r\n"} : std::string{kEach};
            }
            std::FILE* file = std::fopen((kDirectory / name).string().c_str(), "wb");
            std::fwrite(ended.data(), 1, ended.size(), file);
            std::fclose(file);
        };
        kWrite("g.game", "program p.kest\nscene s.scene\n");
        kWrite("p.kest", "module p\n\nfn main() {\n}\n");
        kWrite("s.scene",
               "{\n  \"kind\": \"rawframe.scene\",\n  \"formatVersion\": 1,\n  \"schema\": {},\n"
               "  \"entities\": []\n}\n");
        kWrite("s.scene.rfmeta",
               "{\n  \"schema\": 1,\n  \"resourceId\": \"46837f0a03812629d3a7e3df63fa0906\",\n  \"importer\": "
               "\"rawframe.scene\"\n}\n");
        auto game = world_kest::GameFiles::fromDirectory(kDirectory / "g.game");
        std::filesystem::remove_all(kDirectory);
        return game;
    };
    const auto kLineFeeds = kRead("line_feeds", false);
    const auto kCarriageReturns = kRead("carriage_returns", true);
    RAWFRAME_EXPECT(kLineFeeds.has_value() && kCarriageReturns.has_value() &&
                    kLineFeeds->digest() == kCarriageReturns->digest());
}

RAWFRAME_TEST(AGameReadsItsMeshesCooked) {
    const std::filesystem::path kDirectory = test::scratchDirectory("meshes");
    std::filesystem::create_directories(kDirectory);
    const auto kWrite = [&kDirectory](std::string_view name, std::string_view text) {
        std::FILE* file = std::fopen((kDirectory / name).string().c_str(), "wb");
        std::fwrite(text.data(), 1, text.size(), file);
        std::fclose(file);
    };
    kWrite("g.game", "program p.kest\nmesh 00000000000000a1 hill.gltf\n");
    kWrite("hill.gltf", "{}");
    // Without a sidecar naming the mesh importer, the mesh has no resource.
    RAWFRAME_EXPECT(!world_kest::GameFiles::fromDirectory(kDirectory / "g.game").has_value());
    kWrite("hill.gltf.rfmeta",
           "{\n  \"schema\": 1,\n  \"resourceId\": \"46837f0a03812629d3a7e3df63fa0905\",\n  \"importer\": "
           "\"rawframe.mesh\"\n}\n");
    // With one, it is read cooked: without content, not at all, since the
    // runtime decodes no glTF.
    const auto kUncooked = world_kest::GameFiles::fromDirectory(kDirectory / "g.game");
    RAWFRAME_EXPECT(!kUncooked.has_value() && kUncooked.error().code() == code(WorldKestError::UnreadableFile));
    // A tool that reads none names it, found by its sidecar, and a stand too,
    // however large that is.
    kWrite("wood.stand", "no stand at all");
    kWrite("wood.stand.rfmeta",
           "{\n  \"schema\": 1,\n  \"resourceId\": \"5b0c1f7a4d2e4c6f8a90b1c2d3e4f506\",\n  \"importer\": "
           "\"rawframe.stand\"\n}\n");
    kWrite("g.game", "program p.kest\nmesh 00000000000000a1 hill.gltf\nstand 00000000000000e2 wood.stand\n");
    const auto kNamed =
        world_kest::GameFiles::fromDirectory(kDirectory / "g.game", nullptr, world_kest::MeshReading::Named);
    RAWFRAME_EXPECT(kNamed.has_value() && kNamed->description().meshes.size() == 1 && kNamed->meshes().empty() &&
                    kNamed->description().stands.size() == 1 && kNamed->stands().empty());
    std::filesystem::remove(kDirectory / "hill.gltf.rfmeta");
    RAWFRAME_EXPECT(
        !world_kest::GameFiles::fromDirectory(kDirectory / "g.game", nullptr, world_kest::MeshReading::Named)
             .has_value());
    std::filesystem::remove_all(kDirectory);
}

RAWFRAME_TEST(WhatIsSolidOfAStandIsTheSimulations) {
    const auto kGame = [](std::string_view mesh, std::string_view stand) {
        return world_kest::GameFiles::fromHeld(
            "g.game",
            {{"g.game", "program p.kest\nphysics3d\n" + std::string{mesh} + "stand 00000000000000e2 wood.stand\n"},
             {"p.kest", ""},
             {"wood.stand",
              "stand 1\nkind oak 14 6.5\nlevel 52 6 b0c3f1a2d4e59687 a1e844c906888b94\n" + std::string{stand}},
             {"wood.stand.rfmeta",
              "{\n  \"schema\": 1,\n  \"resourceId\": \"5b0c1f7a4d2e4c6f8a90b1c2d3e4f506\",\n  \"importer\": "
              "\"rawframe.stand\"\n}\n"}});
    };
    // Half as high and twice as wide as its kind, and what a Mesh3D is told
    // by the file's name.
    const std::vector<physics3d::Trunk> kTrunk = {{.at = {12.5F, 0.25F, -340}, .radius = 1, .height = 4}};
    const auto kWood = kGame("", "solid 0.5 8\nplant oak 12.5 0.25 -340 90 0.5 2\n");
    RAWFRAME_EXPECT(kWood.has_value() && kWood->bodyStands().size() == 1 && kWood->bodyStands()[0].id == 0xE2 &&
                    *kWood->bodyStands()[0].trunks == kTrunk);
    RAWFRAME_EXPECT(
        spawnValue(kWood->description(), "rawframe.physics3d.mesh", {.field = "mesh", .value = "wood.stand"}) == "226");
    // Two that play together have the same trunks, whatever the leaves' color.
    const auto kRed = kGame("", "solid 0.5 8\nplant oak 12.5 0.25 -340 90 0.5 2 ff0000\n");
    const auto kMoved = kGame("", "solid 0.5 8\nplant oak 12.5 0.25 -341 90 0.5 2\n");
    const auto kSeen = kGame("", "plant oak 12.5 0.25 -340 90 0.5 2\n");
    RAWFRAME_EXPECT(kRed.has_value() && kRed->digest() == kWood->digest());
    RAWFRAME_EXPECT(kMoved.has_value() && kMoved->digest() != kWood->digest());
    RAWFRAME_EXPECT(kSeen.has_value() && kSeen->bodyStands().empty() && kSeen->digest() != kWood->digest());
}

RAWFRAME_TEST(SoundAnalysesAreDeclaredByLineAndFoundByTheirSidecars) {
    const std::string kHead = "program p.kest\n";
    const auto kGame = parseGame(kHead + "analysis 00000000000000d1 song.ogg\nanalysis 00000000000000d2 drums.wav\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->analyses.size() == 2 && kGame->analyses[1].id == 0xD2 &&
                    kGame->analyses[1].path == "drums.wav");
    for (const std::string_view kLines : {"analysis 00000000000000d1\n",
                                          "analysis 0000000000000000 song.ogg\n",
                                          "analysis 00000000000000d1 a.ogg\nanalysis 00000000000000d1 b.ogg\n",
                                          "analysis 00000000000000d1 a.ogg\nanalysis 00000000000000d2 a.ogg\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "2") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "3"));
    }
    // Found by the subasset its sound's sidecar maps.
    const std::filesystem::path kDirectory = test::scratchDirectory("analyses");
    std::filesystem::create_directories(kDirectory);
    const auto kWrite = [&kDirectory](std::string_view name, std::string_view text) {
        std::FILE* file = std::fopen((kDirectory / name).string().c_str(), "wb");
        std::fwrite(text.data(), 1, text.size(), file);
        std::fclose(file);
    };
    kWrite("g.game", kHead + "analysis 00000000000000d1 song.ogg\n");
    kWrite("p.kest", "module p\n");
    const std::string kSidecar = "{\n  \"schema\": 1,\n  \"resourceId\": \"5d0c2a7e9b1f4c38a6e2d4f0b8c1a973\",\n  "
                                 "\"importer\": \"rawframe.audio\",\n  \"settings\": {\n    \"analyze\": true\n  }";
    const auto kNamed = [&kDirectory] {
        return world_kest::GameFiles::fromDirectory(kDirectory / "g.game", nullptr, world_kest::MeshReading::Named);
    };
    // Its analysis unmapped, the sound gives none.
    kWrite("song.ogg.rfmeta", kSidecar + "\n}\n");
    RAWFRAME_EXPECT(!kNamed().has_value());
    kWrite("song.ogg.rfmeta",
           kSidecar + ",\n  \"subassets\": {\n    \"analysis/sound\": \"0b7e3f1a2c9d4e58b6a1c0d2e4f6a8b1\"\n  }\n}\n");
    const auto kFound = kNamed();
    RAWFRAME_EXPECT(kFound.has_value() && kFound->analyses().size() == 1 && kFound->analyses()[0].id == 0xD1 &&
                    kFound->analyses()[0].resource == base::parseBits128Hex("0b7e3f1a2c9d4e58b6a1c0d2e4f6a8b1").value &&
                    kFound->analyses()[0].analysis == nullptr);
    // It is read cooked: without content, not at all.
    const auto kUncooked = world_kest::GameFiles::fromDirectory(kDirectory / "g.game");
    RAWFRAME_EXPECT(!kUncooked.has_value() && kUncooked.error().code() == code(WorldKestError::UnreadableFile));
    std::filesystem::remove_all(kDirectory);
}

RAWFRAME_TEST(CollisionIsDeclaredByLine) {
    const std::string kPhysics = "program p.kest\nphysics2d\n";
    auto game = parseGame(kPhysics + "collision class ball 3f1c9a7e52d04b18\ncollision class wall 00000000000000a1\n"
                                     "collision rule ball wall trigger\ncollision default ignore\n");
    RAWFRAME_EXPECT(game.has_value());
    if (!game.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(game->collision.classes.size() == 2 && game->collision.classes[0].id == 0x3f1c9a7e52d04b18 &&
                    game->collision.classes[1].name == "wall" && game->collision.classes[1].id == 0xa1);
    RAWFRAME_EXPECT(game->collision.rules.size() == 1 &&
                    game->collision.rules[0].rule == physics::CollisionRule::Trigger &&
                    game->collision.fallback == physics::CollisionRule::Ignore);
    // A short identity, nought, no hex, an unknown rule, a second default,
    // a class not declared, and collision without physics.
    for (const std::string_view kLine : {"collision class ball 3f1c9a7e52d04b1\n",
                                         "collision class ball 0000000000000000\n",
                                         "collision class ball 3f1c9a7e52d04b1z\n",
                                         "collision class ball 3f1c9a7e52d04b18\ncollision rule ball ball bounce\n",
                                         "collision default ignore\ncollision default collide\n"}) {
        const std::string kText = kPhysics + std::string{kLine};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
    RAWFRAME_EXPECT(refusedAt(kPhysics + "collision rule ball wall ignore\n", WorldKestError::UnknownName, "3"));
    RAWFRAME_EXPECT(
        refusedAt("program p.kest\ncollision class ball 3f1c9a7e52d04b18\n", WorldKestError::BadGameLine, "2"));
}

RAWFRAME_TEST(LookupsAreDeclaredByLine) {
    constexpr std::string_view kComponents = "program p.kest\n"
                                             "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.position Position\n"
                                             "component 5b1c9e22-4f07-4d3a-8c6b-91e7d2a0f4c8 a.target Target\n";
    auto game = parseGame(std::string{kComponents} +
                          "system a.follow simulation follow read a.target lookup a.position after a.move\n"
                          "present a.show show read a.target lookup a.position\n");
    RAWFRAME_EXPECT(game.has_value());
    if (game.has_value()) {
        RAWFRAME_EXPECT((game->systems[0].lookups == std::vector<std::string>{"a.position"}) &&
                        game->systems[0].columns.size() == 1 &&
                        (game->systems[0].after == std::vector<std::string>{"a.move"}));
        RAWFRAME_EXPECT((game->presented[0].lookups == std::vector<std::string>{"a.position"}) &&
                        game->presented[0].columns.size() == 1);
    }
    // Never of what the system writes, nor of what the game does not
    // declare.
    RAWFRAME_EXPECT(refusedAt(std::string{kComponents} + "system a.x simulation f write a.position lookup a.position\n",
                              WorldKestError::BadGameLine,
                              "4"));
    RAWFRAME_EXPECT(refusedAt(std::string{kComponents} + "present a.x f write a.position lookup a.position\n",
                              WorldKestError::BadGameLine,
                              "4"));
    RAWFRAME_EXPECT(refusedAt(std::string{kComponents} + "system a.x simulation f read a.target lookup a.nothing\n",
                              WorldKestError::UnknownName,
                              "4"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kComponents} + "system a.x simulation f lookup\n", WorldKestError::BadGameLine, "4"));
}

RAWFRAME_TEST(ANavigationLineNamesItsAgentAndNeedsThreeDimensions) {
    auto game = parseGame("program p.kest\nphysics3d\nnavigation radius 0.35 slope 30 cell 0.25\n");
    RAWFRAME_EXPECT(game.has_value() && game->navigation.has_value());
    if (game.has_value() && game->navigation.has_value()) {
        RAWFRAME_EXPECT(game->navigation->radius == 0.35 && game->navigation->slope == 30 &&
                        game->navigation->cell == 0.25 && game->navigation->height == 1.8 &&
                        game->navigation->step == 0.4);
    }
    // Before its physics line too; never twice, without a value, with an
    // unknown word or a value not above nought, nor in 2D or without physics.
    RAWFRAME_EXPECT(parseGame("program p.kest\nnavigation\nphysics3d\n").has_value());
    RAWFRAME_EXPECT(refusedAt("program p.kest\nphysics3d\nnavigation\nnavigation\n", WorldKestError::BadGameLine, "4"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nphysics3d\nnavigation radius\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nphysics3d\nnavigation width 1\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nphysics3d\nnavigation cell 0\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nphysics3d\nnavigation step nan\n", WorldKestError::BadGameLine, "3"));
    // A search's nodes and length: the defaults unless given, a whole
    // number of nodes within Maul Nav's bound, a length within its.
    auto searched = parseGame("program p.kest\nphysics3d\nnavigation nodes 65536 length 4000\n");
    RAWFRAME_EXPECT(searched.has_value() && searched->navigation.has_value() && searched->navigation->nodes == 65536 &&
                    searched->navigation->length == 4000);
    if (game.has_value() && game->navigation.has_value()) {
        RAWFRAME_EXPECT(game->navigation->nodes == 8192 && game->navigation->length == 1000);
    }
    for (const char* kWrong :
         {"nodes 0", "nodes 1.5", "nodes 1048577", "nodes -3", "length 0", "length 1e8", "length inf"}) {
        RAWFRAME_EXPECT(refusedAt(
            std::string{"program p.kest\nphysics3d\nnavigation "} + kWrong + "\n", WorldKestError::BadGameLine, "3"));
    }
    RAWFRAME_EXPECT(refusedAt("program p.kest\nphysics2d\nnavigation\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nnavigation\n", WorldKestError::BadGameLine, "2"));
}

RAWFRAME_TEST(AGamesSettingsStandUnderTheProcesssOwn) {
    const auto kGame =
        parseGame("program p.kest\nsetting scene.shadow_side 2048\nsetting scene.shadow_filter hardware\n"
                  "setting kest.fuel_per_system 1000000\n");
    const auto kGiven = composition::Configuration::parse("scene.shadow_side = 512\nscene.shadow_filter = soft\n");
    const auto kNothing = composition::Configuration::parse("");
    RAWFRAME_EXPECT(kGame.has_value() && kGiven.has_value() && kNothing.has_value());
    if (kGame.has_value() && kGiven.has_value() && kNothing.has_value()) {
        const world_kest::Settings kOver{*kGiven, kGame->settings};
        const world_kest::Settings kAlone{*kNothing, kGame->settings};
        RAWFRAME_EXPECT(kOver.unsignedInteger("scene.shadow_side", 1024) == 512U &&
                        kAlone.unsignedInteger("scene.shadow_side", 1024) == 2048U);
        RAWFRAME_EXPECT(kOver.text("scene.shadow_filter") == "soft" &&
                        kAlone.text("scene.shadow_filter") == "hardware");
        RAWFRAME_EXPECT(kOver.unsignedInteger("kest.fuel_per_system", 7) == 1'000'000U &&
                        kAlone.unsignedInteger("scene.shadow_cascades", 3) == 3U);
    }
    // What is the host's or a mod's, no key, out of its range, and said twice.
    for (const char* const kWrong : {"replication.endpoint 0.0.0.0:1",
                                     "kest.mod_heap_bytes 1073741824",
                                     "scene.shadow_sides 2048",
                                     "scene.shadow_side 8192",
                                     "scene.shadow_side 2048x",
                                     "scene.texture_budget_mib 65536",
                                     "scene.shadow_filter sharp",
                                     "scene.shadow_side 02048",
                                     "scene.msaa_samples 2\nsetting scene.msaa_samples 4"}) {
        const std::string kText = std::string{"setting "} + kWrong + "\n";
        RAWFRAME_EXPECT(refusedAt(
            "program p.kest\n" + kText, WorldKestError::BadGameLine, std::ranges::count(kText, '\n') == 1 ? "2" : "3"));
    }
}

RAWFRAME_TEST(BadLinesAreRefusedWhereTheyAre) {
    constexpr std::string_view kProgram = "program p.kest\n";
    RAWFRAME_EXPECT(refusedAt("program p.kest\nbuild x\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("component 1234 a.b T\n", WorldKestError::BadGameLine, "1"));
    RAWFRAME_EXPECT(refusalSays("component my-coin a.b T\n", "not a UUID", "my-coin"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nprogram q.kest\n", WorldKestError::BadGameLine, "2"));
    // No program at all is said at the last line read.
    RAWFRAME_EXPECT(refusedAt("spawn 1 a.b\n", WorldKestError::BadGameLine, "1"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "system s.x later f read a.b\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "system s.x simulation f read\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "system s.x simulation f read a.b\n", WorldKestError::UnknownName, "2"));
    RAWFRAME_EXPECT(refusedAt(std::string{kProgram} + "spawn 0 a.b\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt(std::string{kProgram} + "spawn 1 x=1\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt(std::string{kProgram} + "prefab 0 a.scene\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "prefab 00000000000000a1 a.scene\nprefab 00000000000000a1 b.scene\n",
                  WorldKestError::BadGameLine,
                  "3"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "prefab 00000000000000a1 a.scene\nprefab 00000000000000a2 a.scene\n",
                  WorldKestError::BadGameLine,
                  "3"));
    RAWFRAME_EXPECT(
        refusedAt(std::string{kProgram} + "scene a.scene\nscene a.scene\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt(std::string{kProgram} +
                                  "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d35 a.wind rawframe.model.Wind\n"
                                  "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d36 b.wind rawframe.model.Wind\n",
                              WorldKestError::BadGameLine,
                              "3"));
    // By its last part alone it is the engine's too, but not beside the full
    // name: there it is a type of the game's own.
    RAWFRAME_EXPECT(refusedAt(std::string{kProgram} + "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d35 a.wind Wind\n"
                                                      "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d36 b.wind Wind\n",
                              WorldKestError::BadGameLine,
                              "3"));
    const auto kOwnWind = parseGame(std::string{kProgram} +
                                    "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d35 a.wind Wind\n"
                                    "component 5b0e93c7-21d6-4a8f-b7e4-0c69f2a18d36 b.wind rawframe.model.Wind\n");
    RAWFRAME_EXPECT(kOwnWind.has_value() &&
                    world_kest::componentsOf(*kOwnWind, "rawframe.model.Wind").front()->name == "b.wind");
    RAWFRAME_EXPECT(refusedAt("# nothing\n", WorldKestError::BadGameLine, "1"));
}

RAWFRAME_TEST(TextLinesNameDocumentsByTheirSidecars) {
    auto game = parseGame("program p.kest\ntext hud.strings\ntext hud.tr.translations\nlocale en-GB\n");
    RAWFRAME_EXPECT(game.has_value() && game->texts.size() == 2 && game->texts[1] == "hud.tr.translations" &&
                    game->locale == "en-GB");
    RAWFRAME_EXPECT(refusedAt("program p.kest\ntext\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\ntext a b\n", WorldKestError::BadGameLine, "2"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\ntext a\ntext a\n", WorldKestError::BadGameLine, "3"));
    RAWFRAME_EXPECT(refusedAt("program p.kest\nlocale en\nlocale tr\n", WorldKestError::BadGameLine, "3"));

    // In development, each by the identity its sidecar gives, which must
    // name rawframe.text; its bytes are not read here.
    const std::filesystem::path kDirectory = test::scratchDirectory("texts");
    std::filesystem::remove_all(kDirectory);
    std::filesystem::create_directories(kDirectory);
    const auto kWrite = [&kDirectory](std::string_view name, std::string_view text) {
        std::FILE* file = std::fopen((kDirectory / name).string().c_str(), "wb");
        std::fwrite(text.data(), 1, text.size(), file);
        std::fclose(file);
    };
    const auto kSidecar = [](std::string_view id, std::string_view importer) {
        return "{\n  \"schema\": 1,\n  \"resourceId\": \"" + std::string{id} + "\",\n  \"importer\": \"" +
               std::string{importer} + "\"\n}\n";
    };
    kWrite("hud.game", "program p.kest\ntext hud.strings\n");
    kWrite("hud.strings.rfmeta", kSidecar("749e2ba7d0067a4db2348b183fc4d55f", "rawframe.text"));
    const auto kFiles = world_kest::GameFiles::fromDirectory(kDirectory / "hud.game");
    RAWFRAME_EXPECT(kFiles.has_value() && kFiles->texts().size() == 1 && kFiles->texts()[0].path == "hud.strings" &&
                    kFiles->texts()[0].document == base::parseBits128Hex("749e2ba7d0067a4db2348b183fc4d55f").value);
    kWrite("hud.strings.rfmeta", kSidecar("749e2ba7d0067a4db2348b183fc4d55f", "rawframe.scene"));
    RAWFRAME_EXPECT(!world_kest::GameFiles::fromDirectory(kDirectory / "hud.game").has_value());
    std::filesystem::remove(kDirectory / "hud.strings.rfmeta");
    RAWFRAME_EXPECT(!world_kest::GameFiles::fromDirectory(kDirectory / "hud.game").has_value());
    std::filesystem::remove_all(kDirectory);
}

RAWFRAME_TEST(PresentationStateIsAClientsAlone) {
    const std::string kHead = "program p.kest\n"
                              "component 5b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f90 g.look Sprite\n"
                              "component 6b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f90 g.stick Stick\n"
                              "component 7b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f90 g.score Score\n"
                              "component 8b1d8f0e-2a44-4c1f-9d0e-7a6c3b2e1f90 g.view Camera\n";
    const auto kGame = parseGame(kHead + "presentation g.look on g.stick\n"
                                         "presentation g.view on player\n"
                                         "present g.dress dress read g.stick write g.look entities\n"
                                         "frame g.follow follow read g.stick write g.view\n"
                                         "replicate g.stick g.score\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->presentation.size() == 2 &&
                    kGame->presentation[1].components == std::vector<std::string>{"g.view"} &&
                    !kGame->presentation[1].on.has_value() &&
                    kGame->presentation[0].components == std::vector<std::string>{"g.look"} &&
                    kGame->presentation[0].on == "g.stick" && kGame->presented.size() == 1 &&
                    kGame->presented[0].entry == "dress" && kGame->presented[0].columns.size() == 3 &&
                    kGame->presented[0].columns[2].entities && kGame->framed.size() == 1 &&
                    kGame->framed[0].identity == "g.follow" && kGame->framed[0].columns.size() == 2);
    for (const std::string_view kLines : {// The shape of each line.
                                          "presentation on g.stick\n",
                                          "presentation g.look on\n",
                                          "presentation g.look on g.stick g.score\n",
                                          "present g.dress\n",
                                          "present g.dress dress random r\n",
                                          "present g.dress dress read\n",
                                          // Presentation state is a client's alone.
                                          "presentation g.look on g.stick\npresentation g.look on g.score\n",
                                          "presentation g.look on g.look\n",
                                          "presentation g.look on g.stick\npresentation g.look on player\n",
                                          "presentation g.look on g.stick\nreplicate g.look\n",
                                          "presentation g.look on g.stick\nplayer g.look\n",
                                          "presentation g.look on g.stick\nsystem g.s simulation s read g.look\n",
                                          // And only present and frame systems write it, and only it.
                                          "presentation g.look on g.stick\nframe g.f f write g.score\n",
                                          "present g.d d read g.stick\nframe g.d e read g.stick\n",
                                          "presentation g.look on g.stick\npresent g.d d write g.score\n",
                                          "present g.d d read g.stick\npresent g.d e read g.stick\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(!parseGame(kText).has_value());
    }
    RAWFRAME_EXPECT(refusedAt(kHead + "presentation g.look on g.unknown\n", WorldKestError::UnknownName, "6"));
    // Over a component the server keeps to itself a client's system would
    // never run: that is refused by name. Without it, it runs over all.
    const auto kOver = [&](std::string_view line) {
        return parseGame(kHead + "presentation g.look on g.stick\nreplicate g.stick\n" + std::string{line});
    };
    for (const std::string_view kLine :
         {"present g.tally tally read g.score\n", "frame g.tally tally write g.look with g.score\n"}) {
        const auto kRefused = kOver(kLine);
        RAWFRAME_EXPECT(!kRefused.has_value());
        std::string named;
        if (!kRefused.has_value()) {
            for (const auto& field : kRefused.error().context()) {
                named += field.key != "line" ? std::string{field.value} + " " : "";
            }
        }
        RAWFRAME_EXPECT(named == "g.tally g.score ");
    }
    RAWFRAME_EXPECT(kOver("present g.tally tally read g.stick without g.score lookup g.score\n").has_value());
    // A `presentation` line without `on` names what the client's own systems
    // insert, so they run over it and write it; no server's does.
    const auto kMade = kOver("presentation g.score\npresent g.tally tally write g.score\n");
    RAWFRAME_EXPECT(kMade.has_value() && !kMade->presentation.back().attached &&
                    !kMade->presentation.back().on.has_value() && kMade->presentation.front().attached);
    RAWFRAME_EXPECT(!kOver("presentation g.score\nsystem g.s simulation s read g.score\n").has_value());
    // Attached beside what stays with the server, it would reach nothing.
    RAWFRAME_EXPECT(!kOver("presentation g.view on g.score\nframe g.f f write g.view\n").has_value());
}

RAWFRAME_TEST(TexturesAreNamedByTheirSidecars) {
    // In development, each by the identity its sidecar gives, which must
    // name rawframe.texture; its bytes are not read here.
    const auto kHeld = [](std::string_view importer) {
        std::vector<std::pair<std::string, std::string>> held = {
            {"look.game", "program p.kest\ntexture 00000000000000b2 tiles.png\n"}, {"p.kest", "module p\n"}};
        if (!importer.empty()) {
            held.emplace_back("tiles.png.rfmeta",
                              "{\n  \"schema\": 1,\n  \"resourceId\": \"a6478ea1aa844c683e293a9754feeb95\",\n  "
                              "\"importer\": \"" +
                                  std::string{importer} + "\"\n}\n");
        }
        return world_kest::GameFiles::fromHeld("look.game", std::move(held));
    };
    const auto kFiles = kHeld("rawframe.texture");
    RAWFRAME_EXPECT(kFiles.has_value() && kFiles->textures().size() == 1 && kFiles->textures()[0].id == 0xB2 &&
                    kFiles->textures()[0].path == "tiles.png" &&
                    kFiles->textures()[0].texture == base::parseBits128Hex("a6478ea1aa844c683e293a9754feeb95").value);
    RAWFRAME_EXPECT(!kHeld("rawframe.mesh").has_value());
    RAWFRAME_EXPECT(!kHeld("").has_value());
}

RAWFRAME_TEST(FontsAreNamedByTheirSidecars) {
    const auto kHeld = [](std::string_view importer) {
        std::vector<std::pair<std::string, std::string>> held = {
            {"look.game", "program p.kest\nfont 00000000000000f1 sans.ttf\n"}, {"p.kest", "module p\n"}};
        if (!importer.empty()) {
            held.emplace_back("sans.ttf.rfmeta",
                              "{\n  \"schema\": 1,\n  \"resourceId\": \"51efbae405c153ba13e8af579ad96b5b\",\n  "
                              "\"importer\": \"" +
                                  std::string{importer} + "\"\n}\n");
        }
        return world_kest::GameFiles::fromHeld("look.game", std::move(held));
    };
    const auto kFiles = kHeld("rawframe.font");
    RAWFRAME_EXPECT(kFiles.has_value() && kFiles->fonts().size() == 1 && kFiles->fonts()[0].id == 0xF1 &&
                    kFiles->fonts()[0].font == base::parseBits128Hex("51efbae405c153ba13e8af579ad96b5b").value);
    RAWFRAME_EXPECT(!kHeld("rawframe.texture").has_value());
    RAWFRAME_EXPECT(!kHeld("").has_value());
}

RAWFRAME_TEST(HostileGameDescriptionsAreReadOrRefusedAtALine) {
    // A game's description comes with content a client fetched, from a
    // publisher the player may never have met.
    constexpr std::array<std::string_view, 5> kGames = {
        "arena/arena.game", "crates/crates.game", "plaza/plaza.game", "runners/duel.game", "runners/runners.game"};
    constexpr std::array<std::string_view, 10> kLines = {"program other.kest\n",
                                                         "scene level.scene\n",
                                                         "mods closed\n",
                                                         "modapi runners 2\n",
                                                         "extension more data runners.age exclusive\n",
                                                         "interest rawframe.physics2d.pose x y within 1e40\n",
                                                         "predict runners.score\n",
                                                         "input runners.score\n",
                                                         "physics3d gravity 0 -10 0\n",
                                                         "save hall runners.stick\n"};
    std::size_t read = 0;
    std::size_t refused = 0;
    test::Mutations mutations;
    for (const std::string_view kGame : kGames) {
        const std::string kSeed = game_test::readText(std::string{RAWFRAME_SAMPLE_GAMES} + std::string{kGame});
        RAWFRAME_EXPECT(world_kest::parseGame(kSeed).has_value());
        for (int round = 0; round < 1'000; ++round) {
            const std::string kText = mutations.mutate(kSeed, " \t\r\n#.-_09aZ\xC3", kLines);
            const auto kParsed = world_kest::parseGame(kText);
            if (kParsed.has_value()) {
                ++read;
                RAWFRAME_EXPECT(!kParsed->program.empty());
                continue;
            }
            ++refused;
            const auto kContext = kParsed.error().context();
            RAWFRAME_EXPECT(kParsed.error().domain() == world_kest::kWorldKestDomain &&
                            std::ranges::any_of(kContext, [](const result::ContextField& field) {
                                return field.key == "line";
                            }));
        }
    }
    std::printf("  %zu of %zu read\n", read, read + refused);
    RAWFRAME_EXPECT(read > 0 && refused > 0);
}

RAWFRAME_TEST(MessagesAreDeclaredByLine) {
    const std::string kHead = "program p.kest\n";
    const auto kGame = parseGame(kHead + "message hurt Hurt\nmessage round_over rules.Round\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->messages.size() == 2 && kGame->messages[1].name == "round_over" &&
                    kGame->messages[1].kestType == "rules.Round" && kGame->messages[1].holders.empty());
    // Holders name a component the game declares.
    const std::string kTeam = "component 0d3f8a3e-7c55-4b8e-9d0e-2a61f3c4b5a1 a.red Red\n";
    const auto kHeld = parseGame(kHead + kTeam + "message news News holders a.red\n");
    RAWFRAME_EXPECT(kHeld.has_value() && kHeld->messages.size() == 1 && kHeld->messages[0].holders == "a.red");
    // Unreliable, before any holders.
    const auto kQuick = parseGame(kHead + kTeam + "message aim Aim unreliable_ordered holders a.red\n" +
                                  "message ping Ping unreliable\n");
    RAWFRAME_EXPECT(kQuick.has_value() && kQuick->messages.size() == 2 &&
                    kQuick->messages[0].delivery == world_replication::Delivery::UnreliableOrdered &&
                    kQuick->messages[0].holders == "a.red" &&
                    kQuick->messages[1].delivery == world_replication::Delivery::Unreliable);
    RAWFRAME_EXPECT(!parseGame(kHead + kTeam + "message aim Aim holders a.red unreliable\n").has_value());
    RAWFRAME_EXPECT(!parseGame(kHead + kTeam + "message news News holders a.blue\n").has_value());
    for (const std::string_view kLines : {"message hurt\n",
                                          "message Hurt Hurt\n",
                                          "message hurt Hurt extra\n",
                                          "message hurt Hurt holders\n",
                                          "message hurt Hurt owners a.red\n",
                                          "message hurt Hurt\nmessage hurt Other\n"}) {
        RAWFRAME_EXPECT(!parseGame(kHead + std::string{kLines}).has_value());
    }
}

RAWFRAME_TEST(CommandsAreDeclaredByLine) {
    const std::string kHead = "program p.kest\n";
    const auto kGame = parseGame(kHead + "command collect controls.Collect\ncommand push Push\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->commands.size() == 2 && kGame->commands[0].name == "collect" &&
                    kGame->commands[0].kestType == "controls.Collect" &&
                    kGame->commands[0].delivery == world_replication::Delivery::Guaranteed);
    const auto kQuick = parseGame(kHead + "command aim Aim unreliable_ordered\ncommand ping Ping unreliable\n");
    RAWFRAME_EXPECT(kQuick.has_value() && kQuick->commands.size() == 2 &&
                    kQuick->commands[0].delivery == world_replication::Delivery::UnreliableOrdered &&
                    kQuick->commands[1].delivery == world_replication::Delivery::Unreliable);
    for (const std::string_view kLines : {"command push\n",
                                          "command push Push unreliable unreliable\n",
                                          "command push Push reliable\n",
                                          "command Push Push\n",
                                          "command push Push extra\n",
                                          "command push Push\ncommand push Other\n"}) {
        RAWFRAME_EXPECT(!parseGame(kHead + std::string{kLines}).has_value());
    }
    std::string many = kHead;
    for (std::size_t index = 0; index <= world_kest::kMaximumCommands; ++index) {
        many += "command c" + std::to_string(index) + " Push\n";
    }
    RAWFRAME_EXPECT(!parseGame(many).has_value());
}

RAWFRAME_TEST(AGameNamesOneStylesDocument) {
    const auto kGame = parseGame("program p.kest\nstyles g.styles\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->styles == "g.styles");
    RAWFRAME_EXPECT(parseGame("program p.kest\n").has_value() && parseGame("program p.kest\n")->styles.empty());
    for (const std::string_view kLines : {"styles a.styles\nstyles b.styles\n", "styles\n", "styles a b\n"}) {
        RAWFRAME_EXPECT(!parseGame("program p.kest\n" + std::string{kLines}).has_value());
    }
}

RAWFRAME_TEST(AGameSaysWhatIsShownWhileItLoads) {
    const auto kGame = parseGame("program p.kest\nloading ui/first.loading\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->loading == "ui/first.loading");
    RAWFRAME_EXPECT(refusedAt("program p.kest\nloading a\nloading b\n", WorldKestError::BadGameLine, "3"));
    // The document of these layers, as its writer lays it out.
    const auto kReadOf = [](std::string_view layers, std::string_view beside = "") {
        const auto kParsed = document::parse(R"({"kind": "ui.loading", "formatVersion": 1, "ground": "#102030ff", )" +
                                             std::string{beside} + R"("layers": [)" + std::string{layers} + "]}");
        // One that is no JSON at all would be refused for that alone.
        RAWFRAME_EXPECT(kParsed.has_value());
        return world_kest::readLoading(kParsed.has_value() ? document::write(*kParsed) : std::string{});
    };
    const auto kRead = kReadOf(
        R"({"name": "line", "color": "#ff8000c0", "x": "10%+4", "y": "50%-20", "width": {"from": "0", "to": "100%-120"}},)"
        R"({"name": "train", "on": "line", "image": "00000000000000a1", "fit": "cover", "x": {"from": "-40", "to": "90%"}, "sway": 3, "every": 1.5})");
    RAWFRAME_EXPECT(kRead.has_value() && kRead->layers.size() == 2);
    if (!kRead.has_value() || kRead->layers.size() != 2) {
        return;
    }
    const world_kest::LoadingLayer& line = kRead->layers[0];
    const world_kest::LoadingLayer& train = kRead->layers[1];
    const auto kIs = [](const world_kest::LoadingLength& length, float share, float pixels) {
        return std::abs(length.share - share) < 1e-6F && length.pixels == pixels;
    };
    RAWFRAME_EXPECT(kRead->ground == 0x102030FF && line.color == 0xFF8000C0 && line.image == 0 && !line.on);
    RAWFRAME_EXPECT(kIs(line.x.from, 0.1F, 4) && kIs(line.x.to, 0.1F, 4) && kIs(line.y.to, 0.5F, -20));
    RAWFRAME_EXPECT(kIs(line.width.from, 0, 0) && kIs(line.width.to, 1, -120) && kIs(line.height.from, 1, 0));
    RAWFRAME_EXPECT(train.image == 0xA1 && train.color == 0xFFFFFFFF && train.sway == 3 && train.every == 1.5F);
    RAWFRAME_EXPECT(kIs(train.x.from, 0, -40) && kIs(train.x.to, 0.9F, 0) && train.on == 0U &&
                    train.fit == world_kest::LoadingFit::Cover);
    for (const std::string_view kLayer :
         {R"({"name": ""})",
          R"({"name": "a"})",
          R"({"name": "a", "color": "#ff80"})",
          R"({"name": "a", "image": "a1"})",
          R"({"name": "a", "on": "a", "color": "#ff8000c0"})",
          R"({"name": "a", "color": "#ff8000c0", "fit": "cover"})",
          R"({"name": "a", "color": "#ff8000c0", "x": 4})",
          R"({"name": "a", "color": "#ff8000c0", "x": "0"})",
          R"({"name": "a", "color": "#ff8000c0", "x": "1%%"})",
          R"({"name": "a", "color": "#ff8000c0", "x": "1%+-2"})",
          R"({"name": "a", "color": "#ff8000c0", "x": "nan"})",
          R"({"name": "a", "color": "#ff8000c0", "x": {"from": "1"}})",
          R"({"name": "a", "color": "#ff8000c0", "every": 0})",
          R"({"name": "a", "color": "#ff8000c0"}, {"name": "a", "color": "#ff8000c0"})"}) {
        RAWFRAME_EXPECT(!kReadOf(kLayer).has_value());
    }
    RAWFRAME_EXPECT(kRead->fade == 0.25F && kReadOf("", R"("fade": 2, )").has_value());
    RAWFRAME_EXPECT(!kReadOf("", R"("fade": 11, )").has_value() && !kReadOf("", R"("fade": 0.25, )").has_value());
}

RAWFRAME_TEST(LifecycleTermsAreDeclaredByLine) {
    constexpr std::string_view kHead = "program a.kest\n"
                                       "component 11111111-2222-4333-8444-555555555555 a.mark Mark\n"
                                       "component 11111111-2222-4333-8444-666666666666 a.gem Gem\n";
    const auto kGame = parseGame(std::string{kHead} +
                                 "system a.watch simulation watch read a.mark added a.gem removed a.gem destroyed\n");
    RAWFRAME_EXPECT(kGame.has_value() && kGame->systems.size() == 1);
    if (kGame.has_value() && kGame->systems.size() == 1) {
        const auto& kTerms = kGame->systems[0].lifecycle;
        RAWFRAME_EXPECT(kTerms.size() == 3 && kTerms[0].kind == world::LifecycleKind::Added &&
                        kTerms[0].component == "a.gem" && kTerms[1].kind == world::LifecycleKind::Removed &&
                        kTerms[2].kind == world::LifecycleKind::Destroyed && kTerms[2].component.empty());
    }
    // A term names a component the game declares; a predicted system takes
    // none; a system takes at most eight.
    RAWFRAME_EXPECT(!parseGame(std::string{kHead} + "system a.watch simulation watch read a.mark added a.nothing\n"));
    RAWFRAME_EXPECT(!parseGame(std::string{kHead} + "system a.watch simulation watch read a.mark added\n"));
    RAWFRAME_EXPECT(
        !parseGame(std::string{kHead} + "system a.watch simulation watch read a.mark destroyed predicted\n"));
    std::string many = std::string{kHead} + "system a.watch simulation watch read a.mark";
    for (int term = 0; term < 9; ++term) {
        many += " destroyed";
    }
    RAWFRAME_EXPECT(!parseGame(many + "\n"));
}

RAWFRAME_TEST(GroundTexturesAreDeclaredByLine) {
    const std::string kHead = "program p.kest\nmesh 00000000000000a1 land.terrain\n";
    // The terrain's mesh line may come after.
    const auto kGame = parseGame("groundtexture 00000000000000d1 weights land.terrain\n"
                                 "groundtexture 00000000000000d2 weights 2 land.terrain\n" +
                                 kHead);
    RAWFRAME_EXPECT(kGame.has_value() && kGame->groundTextures.size() == 2 && kGame->groundTextures[0].id == 0xD1 &&
                    kGame->groundTextures[0].four == 0 && kGame->groundTextures[0].path == "land.terrain" &&
                    kGame->groundTextures[1].four == 1);
    for (const std::string_view kLines : {"groundtexture 00000000000000d1 weights\n",
                                          "groundtexture 0000000000000000 weights land.terrain\n",
                                          "groundtexture 00000000000000d1 colors land.terrain\n",
                                          "groundtexture 00000000000000d1 weights 0 land.terrain\n",
                                          "groundtexture 00000000000000d1 weights 5 land.terrain\n",
                                          "groundtexture 00000000000000d1 weights 1.5 land.terrain\n",
                                          "groundtexture 00000000000000d1 weights 1 land.terrain more\n",
                                          // The same four twice, the first four's number said or not.
                                          "groundtexture 00000000000000d1 weights land.terrain\n"
                                          "groundtexture 00000000000000d2 weights 1 land.terrain\n",
                                          "texture 00000000000000d1 a.png\n"
                                          "groundtexture 00000000000000d1 weights land.terrain\n",
                                          "groundtexture 00000000000000d1 weights land.terrain\n"
                                          "texture 00000000000000d1 a.png\n",
                                          "groundtexture 00000000000000d1 weights land.terrain\n"
                                          "rendertexture 00000000000000d1 2 2\n"}) {
        const std::string kText = kHead + std::string{kLines};
        RAWFRAME_EXPECT(refusedAt(kText, WorldKestError::BadGameLine, "3") ||
                        refusedAt(kText, WorldKestError::BadGameLine, "4"));
    }
    RAWFRAME_EXPECT(
        refusedAt(kHead + "groundtexture 00000000000000d1 weights other.terrain\n", WorldKestError::UnknownName, "3"));
}
