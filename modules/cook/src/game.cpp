#include "rawframe/cook/game.h"

#include "carried.h"
#include "dead_ends.h"
#include "game_sounds.h"
#include "material_textures.h"
#include "project.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/resources.h"
#include "rawframe/animation/variant.h"
#include "rawframe/audio/acoustics.h"
#include "rawframe/audio/layout.h"
#include "rawframe/audio/music.h"
#include "rawframe/audio/sound.h"
#include "rawframe/cook/errors.h"
#include "rawframe/graph/graph.h"
#include "rawframe/input/actions.h"
#include "rawframe/localization/catalog.h"
#include "rawframe/sound_analysis/analysis.h"
#include "rawframe/texture_import/import.h"
#include "rawframe/ui/document.h"
#include "rawframe/ui/styles.h"
#include "rawframe/world_kest/cooked_game.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/loading_picture.h"
#include "rawframe/world_kest/program_check.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace rawframe::cook {

namespace {

std::unexpected<result::Error> refuse(std::string_view why, std::string_view name) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadReference), why)
            .error()
            .withContext("name", name)};
}

/// A document that does not read as its owner reads it: `why`, and the
/// reader's own reason, so an author learns which field to mend.
std::unexpected<result::Error> unreadable(std::string_view why, std::string_view name, const result::Error& reason) {
    return std::unexpected<result::Error>{
        carrying(refuse(std::string{why} + ": " + std::string{reason.description()}, name).error(), reason)};
}

std::string_view textOf(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           kCookDomain,
                                                           code(CookError::BadSidecar),
                                                           "a game description takes no settings")
                                                  .error()};
    }
    return std::string{};
}

/// The documents the description names, each read and kept by that name,
/// once however many of its lines name it: two sounds may be of one file.
class Documents {
public:
    Documents(Reads& reads, world_kest::CookedGame& game) : reads_(&reads), game_(&game) {
    }

    result::Result<std::string_view> keep(std::string_view path) {
        RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, reads_->file(path));
        if (kept_.emplace(path).second) {
            game_->files.push_back(
                world_kest::CookedGameFile{.path = std::string{path}, .text = std::string{textOf(kBytes)}});
        }
        return textOf(kBytes);
    }

private:
    Reads* reads_;
    world_kest::CookedGame* game_;
    std::set<std::string, std::less<>> kept_;
};

/// Whether a line of the game gives a material the texture `id`.
bool declaresTexture(const world_kest::GameDescription& description, std::uint64_t id) {
    return std::ranges::contains(description.textures, id, &world_kest::GameTexture::id) ||
           std::ranges::contains(description.renderTextures, id, &world_kest::GameRenderTexture::id) ||
           std::ranges::contains(description.groundTextures, id, &world_kest::GameGroundTexture::id);
}

/// Each image of a loading is a `texture` line's, and all of them are small
/// enough to be read before the player sees any of it.
result::Status checkLoadingImages(const world_kest::LoadingLayers& loading,
                                  const world_kest::GameDescription& description,
                                  Reads& reads) {
    std::set<std::uint64_t> seen;
    std::size_t bytes = 0;
    for (const world_kest::LoadingLayer& layer : loading.layers) {
        if (layer.image == 0 || !seen.insert(layer.image).second) {
            continue;
        }
        const auto kTexture = std::ranges::find(description.textures, layer.image, &world_kest::GameTexture::id);
        if (kTexture == description.textures.end()) {
            return refuse("a loading's image is one a texture line names", layer.name);
        }
        RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kSource, reads.file(kTexture->path));
        const auto kImage = texture_import::decodeImage(kSource, {.maximumSide = world_kest::kMaximumLoadingSide});
        if (!kImage.has_value()) {
            return unreadable(
                "a loading's image is a picture of 4096 pixels a side at the most", kTexture->path, kImage.error());
        }
        bytes += world_kest::loadingImageBytes(kImage->width, kImage->height);
        if (bytes > world_kest::kMaximumLoadingBytes) {
            return refuse("a loading's images together take 96 MiB of memory at the most", kTexture->path);
        }
    }
    return {};
}

/// The graph `text` is at `path`, or that its variant is of, whose nodes and states are
/// the same; none for one that does not read.
std::optional<animation::Graph> graphOf(std::string_view text, std::string_view path, Reads& reads) {
    std::string base;
    if (animation::documentKind(text) == animation::DocumentKind::Variant) {
        const auto kVariant = animation::readVariant(text);
        const auto kBytes = kVariant.has_value() ? reads.file(world_kest::pathBeside(path, kVariant->graph))
                                                 : std::unexpected<result::Error>{kVariant.error().clone()};
        if (!kBytes.has_value()) {
            return std::nullopt;
        }
        base = textOf(*kBytes);
        text = base;
    }
    auto graph = animation::readGraph(text);
    return graph.has_value() ? std::optional{*std::move(graph)} : std::nullopt;
}

result::Result<Artifact> cookGame(std::span<const std::byte> source, std::string_view, Reads& reads) {
    const std::string_view kText = textOf(source);
    std::vector<result::Error> more;
    auto read = world_kest::parseGame(kText, &more);
    // The first is the cook's failure, and the others are said under it.
    for (const result::Error& fault : more) {
        std::string said{fault.description()};
        for (const result::ContextField& each : fault.context()) {
            said += " (" + std::string{each.key} + ": " + std::string{each.value} + ")";
        }
        reads.say(said + "\n");
    }
    RAWFRAME_TRY_ASSIGN(const world_kest::GameDescription kDescription, std::move(read));
    world_kest::CookedGame game{.text = std::string{kText}};

    // Each program: an entry among the project's sources that compiles.
    std::vector<std::string> programs = {kDescription.program};
    if (kDescription.controls) {
        programs.push_back(kDescription.controls->program);
    }
    // Each once: the report is an object by its names.
    std::set<std::string> clips;
    std::set<std::string> unsaid;
    std::shared_ptr<const kest::Program> own;
    std::optional<KestProject> project;
    for (const std::string& program : programs) {
        if (std::ranges::contains(game.programs, program, &world_kest::CookedGameProgram::path)) {
            continue;
        }
        if (!project) {
            RAWFRAME_TRY_ASSIGN(KestProject found, projectBeside(reads, program));
            project = std::move(found);
        }
        RAWFRAME_TRY_ASSIGN(auto made, compiled(reads, *project, program));
        // The game's own is one a server can start, or nobody can play it.
        if (program == kDescription.program) {
            own = made;
            if (const auto kStarts = world_kest::checkProgram(kDescription, std::move(made)); !kStarts.has_value()) {
                return unreadable("a server cannot start this game's program", program, kStarts.error());
            }
        }
        game.programs.push_back(
            world_kest::CookedGameProgram{.path = program, .sources = project->sources, .entry = program});
    }

    // Each scene: the resource its sidecar names, cooked by rawframe.scene.
    for (const std::string& path : world_kest::sceneNames(kDescription)) {
        auto sidecarBytes = reads.file(path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a scene the description names has a sidecar", path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.scene") {
            return refuse("a scene the description names is cooked by rawframe.scene", path);
        }
        game.scenes.push_back(world_kest::CookedGameScene{.path = path, .scene = kSidecar.id.value});
    }

    // Each mesh: the resource its sidecar names, cooked by rawframe.mesh,
    // or by rawframe.blockout from a blockout's text. A material may sample the
    // textures a mesh brings, by the identity the game knows them by.
    std::set<std::uint64_t> brought;
    for (const world_kest::GameMesh& mesh : kDescription.meshes) {
        auto sidecarBytes = reads.file(mesh.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a mesh the description names has a sidecar", mesh.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (!world_kest::makesMeshes(kSidecar.importer)) {
            return refuse(
                "a mesh the description names is cooked by rawframe.mesh, rawframe.blockout, or rawframe.terrain",
                mesh.path);
        }
        game.meshes.push_back(world_kest::CookedGameMesh{.path = mesh.path, .mesh = kSidecar.id.value});
        // Its material and texture subassets, under its path.
        for (const auto& [kKey, kId] : kSidecar.subassets) {
            if (kKey.starts_with("material/")) {
                game.materials.push_back(world_kest::CookedGameMaterial{
                    .path = world_kest::subassetPath(mesh.path, kKey), .material = kId.value});
            } else if (kKey.starts_with("texture/")) {
                game.textures.push_back(world_kest::CookedGameTexture{.path = world_kest::subassetPath(mesh.path, kKey),
                                                                      .texture = kId.value});
                brought.insert(world_kest::subassetIdentity(kId.value));
            }
        }
    }
    // Each font: the resource its sidecar names, cooked by rawframe.font.
    for (const world_kest::GameFont& font : kDescription.fonts) {
        auto sidecarBytes = reads.file(font.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a font the description names has a sidecar", font.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.font") {
            return refuse("a font the description names is cooked by rawframe.font", font.path);
        }
        game.fonts.push_back(world_kest::CookedGameFont{.path = font.path, .font = kSidecar.id.value});
    }
    // Each texture: the resource its sidecar names, cooked by
    // rawframe.texture.
    for (const world_kest::GameTexture& texture : kDescription.textures) {
        auto sidecarBytes = reads.file(texture.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a texture the description names has a sidecar", texture.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.texture") {
            return refuse("a texture the description names is cooked by rawframe.texture", texture.path);
        }
        game.textures.push_back(world_kest::CookedGameTexture{.path = texture.path, .texture = kSidecar.id.value});
    }
    // Each tilemap: the resource its sidecar names, cooked by
    // rawframe.tilemap.
    for (const world_kest::GameTilemap& tilemap : kDescription.tilemaps) {
        auto sidecarBytes = reads.file(tilemap.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a tilemap the description names has a sidecar", tilemap.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.tilemap") {
            return refuse("a tilemap the description names is cooked by rawframe.tilemap", tilemap.path);
        }
        game.tilemaps.push_back(world_kest::CookedGameTilemap{.path = tilemap.path, .tilemap = kSidecar.id.value});
    }
    // Each scatter: the resource its sidecar names, its placements cooked by
    // rawframe.scatter.
    for (const std::string& scatter : kDescription.scatters) {
        auto sidecarBytes = reads.file(scatter + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a scatter the description names has a sidecar", scatter);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.scatter") {
            return refuse("a scatter the description names is cooked by rawframe.scatter", scatter);
        }
        game.scatters.push_back(world_kest::CookedGameScatter{.path = scatter, .placed = kSidecar.id.value});
    }
    // Each sequence: the resource its sidecar names, cooked by
    // rawframe.sequence.
    for (const world_kest::GameSequence& sequence : kDescription.sequences) {
        auto sidecarBytes = reads.file(sequence.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a sequence the description names has a sidecar", sequence.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.sequence") {
            return refuse("a sequence the description names is cooked by rawframe.sequence", sequence.path);
        }
        game.sequences.push_back(world_kest::CookedGameSequence{.path = sequence.path, .sequence = kSidecar.id.value});
    }
    // Each visual effect: the resource its sidecar names, cooked by
    // rawframe.vfx.
    for (const world_kest::GameVfx& vfx : kDescription.vfx) {
        auto sidecarBytes = reads.file(vfx.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a visual effect the description names has a sidecar", vfx.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.vfx") {
            return refuse("a visual effect the description names is cooked by rawframe.vfx", vfx.path);
        }
        game.vfx.push_back(world_kest::CookedGameVfx{.path = vfx.path, .vfx = kSidecar.id.value});
    }
    // Each cover: the resource its sidecar names, cooked by rawframe.cover.
    for (const world_kest::GameCover& cover : kDescription.covers) {
        auto sidecarBytes = reads.file(cover.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a cover the description names has a sidecar", cover.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.cover") {
            return refuse("a cover the description names is cooked by rawframe.cover", cover.path);
        }
        game.covers.push_back(world_kest::CookedGameCover{.path = cover.path, .cover = kSidecar.id.value});
    }
    // Each stand: the resource its sidecar names, cooked by rawframe.stand.
    for (const world_kest::GameStand& stand : kDescription.stands) {
        auto sidecarBytes = reads.file(stand.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a stand the description names has a sidecar", stand.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.stand") {
            return refuse("a stand the description names is cooked by rawframe.stand", stand.path);
        }
        game.stands.push_back(world_kest::CookedGameStand{.path = stand.path, .stand = kSidecar.id.value});
    }
    // Each volume: the resource its sidecar names, cooked by
    // rawframe.light_volume.
    for (const world_kest::GameVolume& volume : kDescription.volumes) {
        auto sidecarBytes = reads.file(volume.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a volume the description names has a sidecar", volume.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.light_volume") {
            return refuse("a volume the description names is cooked by rawframe.light_volume", volume.path);
        }
        game.volumes.push_back(world_kest::CookedGameVolume{.path = volume.path, .volume = kSidecar.id.value});
    }
    // Each sound's analysis: the subasset its sidecar maps, the sound
    // cooked by rawframe.audio and asked to be analyzed.
    for (const world_kest::GameAnalysis& analysis : kDescription.analyses) {
        auto sidecarBytes = reads.file(analysis.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a sound the description analyzes has a sidecar", analysis.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        const document::Value* const kAnalyze =
            kSidecar.settings.has_value() ? kSidecar.settings->find("analyze") : nullptr;
        const auto kMapped = kSidecar.subassets.find(sound_analysis::kSoundAnalysisSubasset);
        if (kSidecar.importer != "rawframe.audio" || kAnalyze == nullptr || !kAnalyze->truth().value_or(false) ||
            kMapped == kSidecar.subassets.end()) {
            return refuse("a sound the description analyzes is cooked by rawframe.audio with \"analyze\": true, its "
                          "analysis/sound mapped",
                          analysis.path);
        }
        game.analyses.push_back(
            world_kest::CookedGameAnalysis{.path = analysis.path, .analysis = kMapped->second.value});
    }

    // Each material: the resource its sidecar names, cooked by
    // rawframe.material, or by rawframe.postprocess or
    // rawframe.canvasmaterial for one of those domains. What it samples is the
    // game's, or it would be drawn with white in its place; all that are not are
    // told of together, a line each.
    std::string undeclared;
    std::size_t undeclaredCount = 0;
    for (const world_kest::GameMaterial& material : kDescription.materials) {
        auto sidecarBytes = reads.file(material.path + std::string{content::kSidecarSuffix});
        if (!sidecarBytes.has_value()) {
            return refuse("a material the description names has a sidecar", material.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.material" && kSidecar.importer != "rawframe.postprocess" &&
            kSidecar.importer != "rawframe.canvasmaterial") {
            return refuse("a material the description names is cooked by rawframe.material, rawframe.postprocess, "
                          "or rawframe.canvasmaterial",
                          material.path);
        }
        game.materials.push_back(world_kest::CookedGameMaterial{.path = material.path, .material = kSidecar.id.value});
        const auto kSampled = texturesOf(material.path, kSidecar.importer, reads);
        for (const std::uint64_t texture : kSampled.value_or(std::set<std::uint64_t>{})) {
            if (!brought.contains(texture) && !declaresTexture(kDescription, texture)) {
                undeclared += material.path + " samples " + graph::nodeIdText(texture) + "\n";
                ++undeclaredCount;
            }
        }
    }
    if (undeclaredCount != 0) {
        reads.say(undeclared);
        return refuse("a material samples a texture that no texture, rendertexture, groundtexture or mesh line of the "
                      "game brings, " +
                          std::to_string(undeclaredCount) + " in all, each on a line of its own",
                      undeclared.substr(0, undeclared.find('\n')));
    }

    // Each animator's graph: the resource its sidecar names, cooked by
    // rawframe.animation from a graph document. Its clips and their
    // skeleton are resources the graph names, cooked from their own
    // sidecars.
    for (const world_kest::GameAnimator& animator : kDescription.animators) {
        auto sidecarBytes = reads.file(animator.path + std::string{content::kSidecarSuffix});
        auto graphBytes = reads.file(animator.path);
        if (!sidecarBytes.has_value() || !graphBytes.has_value()) {
            return refuse("an animator's graph the description names has a sidecar", animator.path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        const std::optional<animation::DocumentKind> kKind = animation::documentKind(textOf(*graphBytes));
        if (kSidecar.importer != "rawframe.animation" ||
            (kKind != animation::DocumentKind::Graph && kKind != animation::DocumentKind::Variant)) {
            return refuse("an animator's graph is a graph document, or a variant of one, cooked by rawframe.animation",
                          animator.path);
        }
        // One that does not read fails by itself, as the document it is.
        if (const std::optional<animation::Graph> kGraph = graphOf(textOf(*graphBytes), animator.path, reads)) {
            RAWFRAME_TRY_ASSIGN(const auto kUnsaid, world_kest::checkAnimator(kDescription, *own, animator, *kGraph));
            for (const auto& [kNode, kName] : kUnsaid) {
                unsaid.insert(std::string{kUnsaidState} + animator.path + " " + graph::nodeIdText(kNode) + " " + kName);
            }
        }
        game.animators.push_back(world_kest::CookedGameAnimator{.path = animator.path, .graph = kSidecar.id.value});
    }

    // Each text document: the resource its sidecar names, cooked by
    // rawframe.text. Together they must make a catalog, so an
    // orphaned key or a translation reading an argument its source does not
    // fails here rather than on a client.
    std::vector<localization::TableDocument> tables;
    std::vector<localization::Translations> translations;
    for (const std::string& path : kDescription.texts) {
        auto sidecarBytes = reads.file(path + std::string{content::kSidecarSuffix});
        auto textBytes = reads.file(path);
        if (!sidecarBytes.has_value() || !textBytes.has_value()) {
            return refuse("a text document the description names has a sidecar", path);
        }
        RAWFRAME_TRY_ASSIGN(const content::Sidecar kSidecar, content::readSidecar(textOf(*sidecarBytes)));
        if (kSidecar.importer != "rawframe.text") {
            return refuse("a text document the description names is cooked by rawframe.text", path);
        }
        // A table is read as one; anything else must read as a translation.
        auto table = localization::readStrings(textOf(*textBytes));
        if (table.has_value()) {
            tables.push_back(localization::TableDocument{.id = kSidecar.id.value, .table = std::move(*table)});
        } else {
            auto translated = localization::readTranslations(textOf(*textBytes));
            if (!translated.has_value()) {
                return refuse("a text document reads as a string table or a translation", path);
            }
            translations.push_back(std::move(*translated));
        }
        game.texts.push_back(world_kest::CookedGameText{.path = path, .document = kSidecar.id.value});
    }
    if (!kDescription.texts.empty()) {
        auto catalog = localization::Catalog::build(tables, translations);
        if (!catalog.has_value()) {
            return std::unexpected<result::Error>{
                std::move(catalog).error().mappedTo(result::ErrorClass::InvalidArgument,
                                                    kCookDomain,
                                                    code(CookError::BadReference),
                                                    "the text documents a game names make a catalog")};
        }
    }
    if (!kDescription.locale.empty()) {
        const auto kLocale = localization::parseLocale(kDescription.locale);
        if (!kLocale.has_value() || !localization::intake(kDescription.locale).has_value() ||
            *localization::intake(kDescription.locale) != *kLocale) {
            return refuse("a game's default locale is a canonical tag CLDR knows", kDescription.locale);
        }
    }

    // Each document, read as its owner reads it.
    Documents documents{reads, game};
    if (kDescription.controls && !kDescription.controls->actions.empty()) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kActions, documents.keep(kDescription.controls->actions));
        const auto kRead = input::readActionSet(kActions);
        if (!kRead.has_value()) {
            return unreadable("an actions document does not read", kDescription.controls->actions, kRead.error());
        }
        // Not the reader's to refuse: an editor adds an action before it puts it anywhere.
        for (std::size_t action = 0; action < kRead->actions.size(); ++action) {
            if (std::ranges::none_of(kRead->contexts, [action](const input::Context& context) {
                    return std::ranges::contains(context.actions, action);
                })) {
                return refuse("an action that no context names is never on: name it in the \"actions\" of one of the "
                              "document's \"contexts\"",
                              kRead->actions[action].name);
            }
        }
    }
    if (!kDescription.styles.empty()) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kStyles, documents.keep(kDescription.styles));
        if (const auto kRead = ui::readStyles(kStyles); !kRead.has_value()) {
            return unreadable("a styles document does not read", kDescription.styles, kRead.error());
        }
    }
    if (!kDescription.ui.empty()) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kUi, documents.keep(kDescription.ui));
        if (const auto kRead = ui::readDocument(kUi); !kRead.has_value()) {
            return unreadable("a UI document does not read", kDescription.ui, kRead.error());
        }
    }
    if (!kDescription.loading.empty()) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kLoading, documents.keep(kDescription.loading));
        const auto kRead = world_kest::readLoading(kLoading);
        if (!kRead.has_value()) {
            return unreadable("a loading document does not read", kDescription.loading, kRead.error());
        }
        RAWFRAME_TRY(checkLoadingImages(*kRead, kDescription, reads));
    }
    if (kDescription.audio) {
        RAWFRAME_TRY_ASSIGN(const std::string_view kMixer, documents.keep(kDescription.audio->mixer));
        const auto kLayout = audio::readLayout(kMixer);
        if (!kLayout.has_value()) {
            return unreadable("a mixer document does not read", kDescription.audio->mixer, kLayout.error());
        }
        // Each sound, with why no stem of the music may be it.
        std::map<std::uint64_t, std::string_view> stems;
        for (const world_kest::GameSound& sound : kDescription.audio->sounds) {
            RAWFRAME_TRY_ASSIGN(const std::string_view kSound, documents.keep(sound.path));
            const auto kRead = audio::readSound(kSound, *kLayout);
            if (!kRead.has_value()) {
                return unreadable("a sound document does not read against the mixer", sound.path, kRead.error());
            }
            stems.emplace(sound.id, audio::whyNoStem(*kRead));
            const std::string_view kHow = kRead->loading == audio::Loading::Stream     ? kStreamedSound
                                          : kRead->loading == audio::Loading::OnDemand ? kDemandedSound
                                                                                       : kHeldSound;
            for (const audio::Variant& variant : kRead->variants) {
                clips.insert(soundOf(kHow, variant.resource));
            }
        }
        if (!kDescription.audio->acoustics.empty()) {
            RAWFRAME_TRY_ASSIGN(const std::string_view kAcoustics, documents.keep(kDescription.audio->acoustics));
            if (const auto kRead = audio::readAcoustics(kAcoustics); !kRead.has_value()) {
                return unreadable("an acoustics document does not read", kDescription.audio->acoustics, kRead.error());
            }
        }
        if (!kDescription.audio->music.empty()) {
            RAWFRAME_TRY_ASSIGN(const std::string_view kMusic, documents.keep(kDescription.audio->music));
            const auto kRead = audio::readMusic(kMusic);
            if (!kRead.has_value()) {
                return unreadable("a music document does not read", kDescription.audio->music, kRead.error());
            }
            for (const audio::MusicClip& clip : kRead->clips) {
                for (const audio::MusicStem& stem : clip.stems) {
                    const auto kSound = stems.find(stem.sound);
                    if (kSound == stems.end()) {
                        return refuse("a music stem names a sound the game does not declare",
                                      kDescription.audio->music);
                    }
                    if (!kSound->second.empty()) {
                        return refuse(kSound->second, kDescription.audio->music);
                    }
                }
            }
        }
    }

    RAWFRAME_TRY_ASSIGN(const std::string kWritten, world_kest::writeCookedGame(game));
    const auto kBytes = std::as_bytes(std::span{kWritten.data(), kWritten.size()});
    std::vector<std::pair<std::string, std::int64_t>> report;
    for (const std::string& clip : clips) {
        report.emplace_back(clip, 1);
    }
    for (const std::string& state : unsaid) {
        report.emplace_back(state, 1);
    }
    return Artifact{.type = content::ResourceTypeId{world_kest::kCookedGameType},
                    .representation = *content::RepresentationId::parse(world_kest::kCookedGameRepresentation),
                    .bytes = {kBytes.begin(), kBytes.end()},
                    .subassets = {},
                    .report = std::move(report)};
}

} // namespace

Importer gameImporter() noexcept {
    return Importer{.identity = "rawframe.game", .normalize = &normalize, .cook = &cookGame};
}

} // namespace rawframe::cook
