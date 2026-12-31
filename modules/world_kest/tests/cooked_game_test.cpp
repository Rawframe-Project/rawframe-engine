// A cooked game description: its text, the documents it names, its
// programs as files of Kest sources, and its scenes, meshes, animators'
// graphs, text documents, textures, and fonts as resources, written in one form
// and read back exactly; anything else, mutated text included, refused.

#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"
#include "rawframe/world_kest/cooked_game.h"
#include "rawframe/world_kest/errors.h"

#include <cstddef>
#include <string>
#include <vector>

using namespace rawframe;
using namespace rawframe::world_kest;

namespace {

bool refused(const auto& outcome) {
    return !outcome.has_value() && outcome.error().domain() == kWorldKestDomain &&
           outcome.error().code() == code(WorldKestError::CookedGameInvalid);
}

CookedGame sample() {
    const base::Bits128 kSources = base::parseBits128Hex("f9f0181057571ecd398d86d2c34a641f").value;
    return CookedGame{
        .text = "program runners.kest\nmixer runners.mixer\nsound 950e09337d03de69 shot.sound\n",
        .files = {{.path = "shot.sound", .text = "{\"kind\": \"audio.sound\"}\n"},
                  {.path = "runners.mixer", .text = "{\"kind\": \"audio.mixer\"}\n"}},
        .programs = {{.path = "sample.kest", .sources = kSources, .entry = "sample.kest"},
                     {.path = "runners.kest", .sources = kSources, .entry = "runners.kest"}},
        .scenes = {{.path = "level.scene", .scene = base::parseBits128Hex("52771075251e7361deaecf4939c72e56").value}},
        .meshes = {{.path = "hall.gltf", .mesh = base::parseBits128Hex("0c6a5d1e2f3b4a5968778695a4b3c2d1").value}},
        .animators = {{.path = "walker.rfanim",
                       .graph = base::parseBits128Hex("7d4f2a90c1b3e5d6a8f0e2c4b6d8fa1c").value}},
        .texts = {{.path = "hud.strings", .document = base::parseBits128Hex("749e2ba7d0067a4db2348b183fc4d55f").value},
                  {.path = "hud.tr.translations",
                   .document = base::parseBits128Hex("0123456789abcdef0123456789abcdef").value}},
        .textures = {{.path = "tiles.png", .texture = base::parseBits128Hex("a6478ea1aa844c683e293a9754feeb95").value}},
        .fonts = {{.path = "boxes.ttf", .font = base::parseBits128Hex("51efbae405c153ba13e8af579ad96b5b").value}}};
}

} // namespace

RAWFRAME_TEST(ACookedGameRoundTripsInOneForm) {
    const auto kWritten = writeCookedGame(sample());
    RAWFRAME_EXPECT(kWritten.has_value());
    if (!kWritten.has_value()) {
        return;
    }
    const auto kRead = readCookedGame(*kWritten);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kRead->text == sample().text && kRead->files.size() == 2 && kRead->programs.size() == 2 &&
                    kRead->scene("level.scene") != nullptr &&
                    kRead->scene("level.scene")->scene == sample().scenes[0].scene && kRead->scene("x") == nullptr);
    RAWFRAME_EXPECT(kRead->mesh("hall.gltf") != nullptr && kRead->mesh("hall.gltf")->mesh == sample().meshes[0].mesh &&
                    kRead->mesh("level.scene") == nullptr);
    RAWFRAME_EXPECT(kRead->animator("walker.rfanim") != nullptr &&
                    kRead->animator("walker.rfanim")->graph == sample().animators[0].graph &&
                    kRead->animator("hall.gltf") == nullptr);
    RAWFRAME_EXPECT(kRead->texts.size() == 2 && kRead->textDocument("hud.strings") != nullptr &&
                    kRead->textDocument("hud.strings")->document == sample().texts[0].document &&
                    kRead->textDocument("level.scene") == nullptr);
    RAWFRAME_EXPECT(kRead->texture("tiles.png") != nullptr &&
                    kRead->texture("tiles.png")->texture == sample().textures[0].texture &&
                    kRead->texture("hud.strings") == nullptr);
    RAWFRAME_EXPECT(kRead->font("boxes.ttf") != nullptr && kRead->font("boxes.ttf")->font == sample().fonts[0].font &&
                    kRead->font("tiles.png") == nullptr);
    // Names answered from the record, in path order.
    RAWFRAME_EXPECT(kRead->files[0].path == "runners.mixer" && kRead->file("shot.sound") != nullptr &&
                    kRead->file("shot.sound")->text == sample().files[0].text && kRead->file("other") == nullptr);
    RAWFRAME_EXPECT(kRead->program("runners.kest") != nullptr &&
                    kRead->program("runners.kest")->entry == "runners.kest" &&
                    kRead->program("runners.kest")->sources == sample().programs[0].sources &&
                    kRead->program("controls.kest") == nullptr);
    const auto kAgain = writeCookedGame(*kRead);
    RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == *kWritten);
}

RAWFRAME_TEST(ACookedGamesTilemapsAreWrittenOnlyWhereItHasAny) {
    // A game without one keeps the bytes it had.
    const auto kWithout = writeCookedGame(sample());
    RAWFRAME_EXPECT(kWithout.has_value() && kWithout->find("tilemaps") == std::string::npos);
    CookedGame tiled = sample();
    tiled.tilemaps = {
        {.path = "level.tilemap", .tilemap = base::parseBits128Hex("9bc264ed9bfe68492b86641942cc74e9").value}};
    const auto kWritten = writeCookedGame(tiled);
    RAWFRAME_EXPECT(kWritten.has_value());
    if (!kWritten.has_value()) {
        return;
    }
    const auto kRead = readCookedGame(*kWritten);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->tilemap("level.tilemap") != nullptr &&
                    kRead->tilemap("level.tilemap")->tilemap == tiled.tilemaps[0].tilemap &&
                    kRead->tilemap("tiles.png") == nullptr);
    if (kRead.has_value()) {
        const auto kAgain = writeCookedGame(*kRead);
        RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == *kWritten);
    }
}

RAWFRAME_TEST(ACookedGameOfSequencesReadsBack) {
    // Alone, and beside a tilemap and a scatter, each of the three being
    // written only where a game has any.
    CookedGame alone = sample();
    alone.sequences = {{.path = "opening.sequence", .sequence = {.high = 1, .low = 7}}};
    CookedGame every = alone;
    every.tilemaps = {{.path = "cave.tilemap", .tilemap = {.high = 1, .low = 8}}};
    every.scatters = {{.path = "grass.scatter", .placed = {.high = 1, .low = 9}}};
    for (const CookedGame& kGame : {alone, every}) {
        const auto kWritten = writeCookedGame(kGame);
        const auto kRead = kWritten.has_value() ? readCookedGame(*kWritten) : readCookedGame("");
        RAWFRAME_EXPECT(kRead.has_value() && kRead->sequence("opening.sequence") != nullptr &&
                        kRead->sequence("opening.sequence")->sequence == (base::Bits128{.high = 1, .low = 7}) &&
                        kRead->tilemaps.size() == kGame.tilemaps.size() &&
                        kRead->scatters.size() == kGame.scatters.size());
    }
}

RAWFRAME_TEST(ACookedGameNamesAsManyOfAKindAsItMayAndNoMore) {
    CookedGame full;
    for (std::size_t at = 0; at < kMaximumCookedGameNames; ++at) {
        full.meshes.push_back({.path = "chunk_" + std::to_string(at) + ".glb", .mesh = {.high = 1, .low = at + 1}});
    }
    const auto kWritten = writeCookedGame(full);
    const auto kRead = kWritten.has_value() ? readCookedGame(*kWritten) : readCookedGame("");
    RAWFRAME_EXPECT(kRead.has_value() && kRead->meshes.size() == kMaximumCookedGameNames);
    // Each found by its path, and none by one it has not.
    RAWFRAME_EXPECT(kRead.has_value() && kRead->mesh("chunk_0.glb") != nullptr &&
                    kRead->mesh("chunk_0.glb")->mesh.low == 1 && kRead->mesh("chunk_1000.glb") != nullptr &&
                    kRead->mesh("chunk_1000.glb")->mesh.low == 1001 && kRead->mesh("chunk_") == nullptr &&
                    kRead->mesh("zebra.glb") == nullptr);
    // One more is refused with the kind, the limit, and the count.
    full.meshes.push_back({.path = "one_more.glb", .mesh = {.high = 2, .low = 1}});
    const auto kOver = writeCookedGame(full);
    RAWFRAME_EXPECT(refused(kOver));
    if (!kOver.has_value()) {
        const std::string kWhy{kOver.error().description()};
        RAWFRAME_EXPECT(kWhy.contains("meshes") && kWhy.contains(std::to_string(kMaximumCookedGameNames)) &&
                        kWhy.contains(std::to_string(kMaximumCookedGameNames + 1)));
    }
}

RAWFRAME_TEST(ACookedGamesVisualEffectsAreWrittenOnlyWhereItHasAny) {
    // A game without one keeps the bytes it had.
    const auto kWithout = writeCookedGame(sample());
    RAWFRAME_EXPECT(kWithout.has_value() && kWithout->find("vfx") == std::string::npos);
    CookedGame shown = sample();
    shown.sequences = {{.path = "opening.sequence", .sequence = {.high = 1, .low = 7}}};
    shown.vfx = {{.path = "steam.rfvfx", .vfx = base::parseBits128Hex("9bc264ed9bfe68492b86641942cc74e9").value},
                 {.path = "sparks.rfvfx", .vfx = base::parseBits128Hex("0c6a5d1e2f3b4a5968778695a4b3c2d1").value}};
    const auto kWritten = writeCookedGame(shown);
    RAWFRAME_EXPECT(kWritten.has_value());
    if (!kWritten.has_value()) {
        return;
    }
    const auto kRead = readCookedGame(*kWritten);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->vfx.size() == 2 && kRead->vfxNamed("steam.rfvfx") != nullptr &&
                    kRead->vfxNamed("steam.rfvfx")->vfx == shown.vfx[0].vfx && kRead->vfxNamed("tiles.png") == nullptr);
    if (kRead.has_value()) {
        const auto kAgain = writeCookedGame(*kRead);
        RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == *kWritten);
    }
    shown.vfx[0].vfx = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(shown)));
}

RAWFRAME_TEST(ACookedGamesCoversKeepTheirBytes) {
    CookedGame grown{.text = "cover 00000000000000e1 field.cover\n"};
    grown.covers = {{.path = "field.cover", .cover = {.high = 1, .low = 7}}};
    const std::string kEntry = R"({"cover":"00000000000000010000000000000007","path":"field.cover"})";
    const std::string kBefore = R"({"animators":[],"covers":[)";
    const std::string kAfter =
        R"(],"files":[],"fonts":[],"formatVersion":8,"kind":"game.description","materials":[],"meshes":[],)"
        R"("programs":[],"scenes":[],"text":"cover 00000000000000e1 field.cover\n","texts":[],"textures":[]})";
    const auto kWritten = writeCookedGame(grown);
    const auto kRead = readCookedGame(kBefore + kEntry + kAfter);
    RAWFRAME_EXPECT(kWritten.has_value() && *kWritten == kBefore + kEntry + kAfter);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->cover("field.cover") != nullptr &&
                    kRead->cover("field.cover")->cover.low == 7);
    // Named twice, and more than a game may name.
    RAWFRAME_EXPECT(refused(readCookedGame(kBefore + kEntry + "," + kEntry + kAfter)));
    grown.covers.resize(kMaximumCookedGameNames + 1);
    const auto kOver = writeCookedGame(grown);
    RAWFRAME_EXPECT(refused(kOver) && kOver.error().description().find("covers") != std::string_view::npos);
}

RAWFRAME_TEST(ACookedGamesStandsKeepTheirBytes) {
    CookedGame wooded{.text = "stand 00000000000000e2 wood.stand\n"};
    wooded.stands = {{.path = "wood.stand", .stand = {.high = 1, .low = 8}}};
    const std::string kEntry = R"({"path":"wood.stand","stand":"00000000000000010000000000000008"})";
    const std::string kBefore =
        R"({"animators":[],"files":[],"fonts":[],"formatVersion":8,"kind":"game.description","materials":[],)"
        R"("meshes":[],"programs":[],"scenes":[],"stands":[)";
    const std::string kAfter = R"(],"text":"stand 00000000000000e2 wood.stand\n","texts":[],"textures":[]})";
    const auto kWritten = writeCookedGame(wooded);
    const auto kRead = readCookedGame(kBefore + kEntry + kAfter);
    RAWFRAME_EXPECT(kWritten.has_value() && *kWritten == kBefore + kEntry + kAfter);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->stand("wood.stand") != nullptr &&
                    kRead->stand("wood.stand")->stand.low == 8);
    // Named twice, and more than a game may name.
    RAWFRAME_EXPECT(refused(readCookedGame(kBefore + kEntry + "," + kEntry + kAfter)));
    wooded.stands.resize(kMaximumCookedGameNames + 1);
    const auto kOver = writeCookedGame(wooded);
    RAWFRAME_EXPECT(refused(kOver) && kOver.error().description().find("stands") != std::string_view::npos);
}

RAWFRAME_TEST(ACookedGamesLightVolumesKeepTheirBytes) {
    CookedGame lit{.text = "volume 00000000000000e3 hall.volume\n"};
    lit.volumes = {{.path = "hall.volume", .volume = {.high = 1, .low = 9}}};
    const auto kWritten = writeCookedGame(lit);
    RAWFRAME_EXPECT(kWritten.has_value());
    if (!kWritten.has_value()) {
        return;
    }
    const std::string kEntry = R"({"path":"hall.volume","volume":"00000000000000010000000000000009"})";
    const std::size_t kAt = kWritten->find(R"("volumes":[)" + kEntry + "]");
    RAWFRAME_EXPECT(kAt != std::string::npos);
    const auto kRead = readCookedGame(*kWritten);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->volume("hall.volume") != nullptr &&
                    kRead->volume("hall.volume")->volume.low == 9);
    // Named twice.
    std::string twice = *kWritten;
    twice.insert(twice.find(kEntry), kEntry + ",");
    RAWFRAME_EXPECT(refused(readCookedGame(twice)));
}

RAWFRAME_TEST(ACookedGameIsRefusedInAnyOtherForm) {
    CookedGame twice = sample();
    twice.files.push_back(twice.files[0]);
    RAWFRAME_EXPECT(refused(writeCookedGame(twice)));
    CookedGame unnamed = sample();
    unnamed.files[0].path.clear();
    RAWFRAME_EXPECT(refused(writeCookedGame(unnamed)));
    CookedGame noEntry = sample();
    noEntry.programs[0].entry.clear();
    RAWFRAME_EXPECT(refused(writeCookedGame(noEntry)));
    CookedGame noSources = sample();
    noSources.programs[1].sources = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noSources)));
    CookedGame noScene = sample();
    noScene.scenes[0].scene = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noScene)));
    CookedGame noMesh = sample();
    noMesh.meshes[0].mesh = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noMesh)));
    CookedGame noGraph = sample();
    noGraph.animators[0].graph = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noGraph)));
    CookedGame noText = sample();
    noText.texts[1].document = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noText)));
    CookedGame noTexture = sample();
    noTexture.textures[0].texture = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noTexture)));
    CookedGame noFont = sample();
    noFont.fonts[0].font = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(noFont)));

    const std::string kGood = *writeCookedGame(sample());
    const std::string kTail =
        ",\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[],\"meshes\":[],"
        "\"programs\":[],"
        "\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}";
    const std::string kProgramsHead = "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game."
                                      "description\",\"materials\":[],"
                                      "\"meshes\":[],\"programs\":[";
    const std::string kProgramsTail = "],\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}";
    const std::string kScenesHead = "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game."
                                    "description\",\"materials\":[],"
                                    "\"meshes\":[],\"programs\":[],"
                                    "\"scenes\":[";
    const std::string kScenesTail = "],\"text\":\"\",\"texts\":[],\"textures\":[]}";
    const std::vector<std::string> kBad = {
        kGood.substr(0, kGood.size() - 1),
        "{\"animators\":[],\"files\": []" + kTail,
        "{\"animators\":[],\"files\":[]" +
            std::string{",\"formatVersion\":3,\"kind\":\"game.description\",\"meshes\":[],\"programs\":[]"
                        ",\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}"},
        "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[]"
        ",\"meshes\":["
        "],\"programs\":[]"
        ",\"text\":\"\",\"texts\":[],\"textures\":[]}",
        "{\"animators\":[],\"extra\":0,\"files\":[]" + kTail,
        "{\"animators\":[],\"files\":[{\"path\":\"b\",\"text\":\"\",\"texts\":[],\"textures\":[]},{\"path\":\"a\","
        "\"text\":\"\","
        "\"texts\":[],\"textures\":[]}]" +
            kTail,
        "{\"animators\":[],\"files\":[{\"path\":\"a\",\"text\":\"\",\"x\":\"\"}]" + kTail,
        kProgramsHead + "{\"entry\":\"a\",\"path\":\"a\",\"sources\":\"F9F0181057571ECD398D86D2C34A641F\"}" +
            kProgramsTail,
        kProgramsHead + "{\"entry\":\"a\",\"path\":\"a\",\"sources\":\"00000000000000000000000000000000\"}" +
            kProgramsTail,
        kScenesHead + "{\"path\":\"a\",\"scene\":\"00000000000000000000000000000000\"}" + kScenesTail,
        kScenesHead +
            "{\"path\":\"b\",\"scene\":\"52771075251e7361deaecf4939c72e56\"},{\"path\":\"a\",\"scene\":"
            "\"52771075251e7361deaecf4939c72e56\"}" +
            kScenesTail,
        kScenesHead + "{\"path\":\"a\"}" + kScenesTail,
        "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[]"
        ","
        "\"programs\":[],\"scenes\":[]"
        ",\"text\":\"\",\"texts\":[],\"textures\":[]}",
        "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[]"
        ",\"meshes\":["
        "{\"mesh\":"
        "\"00000000000000000000000000000000\",\"path\":\"a\"}],\"programs\":[],\"scenes\":[],\"text\":\"\",\"texts\":[]"
        ","
        "\"textures\":[]}",
        // Format 3 had no animators.
        "{\"files\":[]" + std::string{",\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[]"
                                      ",\"meshes\":[],\"programs\":[]"
                                      ",\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}"},
        "{\"animators\":[{\"graph\":\"00000000000000000000000000000000\",\"path\":\"a\"}]" +
            std::string{",\"files\":[]"} + kTail,
        // Format 4 had no texts.
        "{\"animators\":[],\"files\":[],\"formatVersion\":4,\"kind\":\"game.description\",\"meshes\":[],"
        "\"programs\":[],\"scenes\":[],\"text\":\"\"}",
        "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[]"
        ",\"meshes\":["
        "],"
        "\"programs\":[],\"scenes\":[],\"text\":\"\",\"texts\":[{\"document\":\"00000000000000000000000000000000\","
        "\"path\":\"a\"}],\"textures\":[]}",
        // Format 5 had no textures.
        "{\"animators\":[],\"files\":[],\"formatVersion\":5,\"kind\":\"game.description\",\"meshes\":[],"
        "\"programs\":[],\"scenes\":[],\"text\":\"\",\"texts\":[]}",
        "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[]"
        ",\"meshes\":["
        "],"
        "\"programs\":[],\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[{\"path\":\"a\","
        "\"texture\":\"00000000000000000000000000000000\"}]}",
        // Format 6 had no materials.
        "{\"animators\":[],\"files\":[],\"formatVersion\":6,\"kind\":\"game.description\",\"meshes\":[],"
        "\"programs\":[],\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}",
        // Format 7 had no fonts.
        "{\"animators\":[],\"files\":[],\"formatVersion\":7,\"kind\":\"game.description\",\"materials\":[],"
        "\"meshes\":[],\"programs\":[],\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}",
        // A font's resource is never nought.
        "{\"animators\":[],\"files\":[],\"fonts\":[{\"font\":\"00000000000000000000000000000000\",\"path\":\"a\"}],"
        "\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[],\"meshes\":[],\"programs\":[],"
        "\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}",
        // A material's resource is never nought.
        "{\"animators\":[],\"files\":[],\"fonts\":[],\"formatVersion\":8,\"kind\":\"game.description\",\"materials\":[{"
        "\"material\":\"00000000000000000000000000000000\",\"path\":\"a\"}],\"meshes\":[],\"programs\":[],"
        "\"scenes\":[],\"text\":\"\",\"texts\":[],\"textures\":[]}",
        // A game without visual effects has no part for them.
        "{\"animators\":[],\"files\":[]" + kTail.substr(0, kTail.size() - 1) + ",\"vfx\":[]}",
    };
    for (const std::string& bad : kBad) {
        RAWFRAME_EXPECT(refused(readCookedGame(bad)));
    }
    RAWFRAME_EXPECT(readCookedGame("{\"animators\":[],\"files\":[]" + kTail).has_value());
}

RAWFRAME_TEST(HostileCookedGamesReadOnlyAsTheyWrite) {
    // A client reads its game from content it fetched.
    const auto kWritten = writeCookedGame(sample());
    RAWFRAME_EXPECT(kWritten.has_value());
    if (!kWritten.has_value()) {
        return;
    }
    test::Mutations mutations;
    std::size_t read = 0;
    for (int round = 0; round < 20'000; ++round) {
        const std::string kDamaged = mutations.mutate(*kWritten, "\"{}[],:\\ 0a\n\x00\xff");
        const auto kRead = readCookedGame(kDamaged);
        if (!kRead.has_value()) {
            RAWFRAME_EXPECT(refused(kRead));
            continue;
        }
        ++read;
        const auto kAgain = writeCookedGame(*kRead);
        RAWFRAME_EXPECT(kAgain.has_value() && *kAgain == kDamaged);
    }
    RAWFRAME_EXPECT(read > 0);
}

RAWFRAME_TEST(ACookedGamesAnalysesKeepTheirBytes) {
    CookedGame timed{.text = "analysis 00000000000000d1 music.wav\n"};
    timed.analyses = {{.path = "music.wav", .analysis = {.high = 1, .low = 6}}};
    const std::string kEntry = R"({"analysis":"00000000000000010000000000000006","path":"music.wav"})";
    const std::string kBefore = R"({"analyses":[)";
    const std::string kAfter =
        R"(],"animators":[],"files":[],"fonts":[],"formatVersion":8,"kind":"game.description","materials":[],)"
        R"("meshes":[],"programs":[],"scenes":[],"text":"analysis 00000000000000d1 music.wav\n","texts":[],)"
        R"("textures":[]})";
    const auto kWritten = writeCookedGame(timed);
    const auto kRead = readCookedGame(kBefore + kEntry + kAfter);
    RAWFRAME_EXPECT(kWritten.has_value() && *kWritten == kBefore + kEntry + kAfter);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->analysis("music.wav") != nullptr &&
                    kRead->analysis("music.wav")->analysis.low == 6);
    // Named twice, none in a part that is there, and one of no resource.
    RAWFRAME_EXPECT(refused(readCookedGame(kBefore + kEntry + "," + kEntry + kAfter)) &&
                    refused(readCookedGame(kBefore + kAfter)));
    timed.analyses[0].analysis = {};
    RAWFRAME_EXPECT(refused(writeCookedGame(timed)));
}
