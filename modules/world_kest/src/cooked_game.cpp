#include "rawframe/world_kest/cooked_game.h"

#include "rawframe/document/json.h"
#include "rawframe/world_kest/errors.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

namespace {

using document::Value;

result::Error invalid(std::string_view why) {
    return result::fail(result::ErrorClass::DataLoss, kWorldKestDomain, code(WorldKestError::CookedGameInvalid), why)
        .error();
}

std::string hexOf(base::Bits128 value) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(value, digits);
    return std::string{digits.data(), digits.size()};
}

/// Whether a kind's names are what a cooked game holds: not too many, each
/// with a path, no path twice, in path order, and each with the resource
/// it is. Refused with the kind, and too many with their count.
template <typename Named, typename Whole>
result::Status wellFormedNames(std::string_view kind, const std::vector<Named>& named, const Whole& whole) {
    if (named.size() > kMaximumCookedGameNames) {
        return std::unexpected<result::Error>{
            invalid("a cooked game names at most " + std::to_string(kMaximumCookedGameNames) + " " + std::string{kind} +
                    ", and this one names " + std::to_string(named.size()))};
    }
    for (std::size_t at = 0; at < named.size(); ++at) {
        if (named[at].path.empty() || (at > 0 && !(named[at - 1].path < named[at].path)) || !whole(named[at])) {
            return std::unexpected<result::Error>{invalid("a cooked game's " + std::string{kind} +
                                                          " each have a path and what it names, no path twice, " +
                                                          "in path order")
                                                      .withContext("name", named[at].path)};
        }
    }
    return {};
}

result::Status wellFormed(const CookedGame& game) {
    static constexpr base::Bits128 kNone{};
    RAWFRAME_TRY(wellFormedNames("animators", game.animators, [](const CookedGameAnimator& animator) {
        return animator.graph != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("files", game.files, [](const CookedGameFile&) {
        return true;
    }));
    RAWFRAME_TRY(wellFormedNames("fonts", game.fonts, [](const CookedGameFont& font) {
        return font.font != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("materials", game.materials, [](const CookedGameMaterial& material) {
        return material.material != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("meshes", game.meshes, [](const CookedGameMesh& mesh) {
        return mesh.mesh != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("programs", game.programs, [](const CookedGameProgram& program) {
        return !program.entry.empty() && program.sources != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("scatters", game.scatters, [](const CookedGameScatter& scatter) {
        return scatter.placed != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("scenes", game.scenes, [](const CookedGameScene& scene) {
        return scene.scene != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("sequences", game.sequences, [](const CookedGameSequence& sequence) {
        return sequence.sequence != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("texts", game.texts, [](const CookedGameText& text) {
        return text.document != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("textures", game.textures, [](const CookedGameTexture& texture) {
        return texture.texture != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("tilemaps", game.tilemaps, [](const CookedGameTilemap& tilemap) {
        return tilemap.tilemap != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("visual effects", game.vfx, [](const CookedGameVfx& vfx) {
        return vfx.vfx != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("covers", game.covers, [](const CookedGameCover& cover) {
        return cover.cover != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("stands", game.stands, [](const CookedGameStand& stand) {
        return stand.stand != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("volumes", game.volumes, [](const CookedGameVolume& volume) {
        return volume.volume != kNone;
    }));
    RAWFRAME_TRY(wellFormedNames("analyses", game.analyses, [](const CookedGameAnalysis& analysis) {
        return analysis.analysis != kNone;
    }));
    return {};
}

/// The one of a kind's names whose path is `path`, or none: searched by
/// halves, since a cooked game holds them in path order, once for each
/// line of its description.
template <typename Named> const Named* found(const std::vector<Named>& named, std::string_view path) noexcept {
    const auto kFound = std::ranges::lower_bound(named, path, {}, [](const Named& each) {
        return std::string_view{each.path};
    });
    return kFound == named.end() || kFound->path != path ? nullptr : &*kFound;
}

/// A resource identity as 32 lowercase hex digits, not nought.
std::optional<base::Bits128> identityOf(const std::string* text) {
    const base::Bits128Parse kParsed = text != nullptr ? base::parseBits128Hex(*text) : base::Bits128Parse{};
    if (!kParsed.parsed || hexOf(kParsed.value) != *text) {
        return std::nullopt;
    }
    return kParsed.value;
}

/// The text of member `name` of an object with exactly `members` members.
const std::string* textOf(const Value& object, std::size_t members, std::string_view name) {
    if (object.kind() != Value::Kind::Object || object.names().size() != members) {
        return nullptr;
    }
    const Value* member = object.find(name);
    // A string's: a number's text is not one.
    return member == nullptr || member->kind() != Value::Kind::String ? nullptr : member->text();
}

} // namespace

const CookedGameFile* CookedGame::file(std::string_view path) const noexcept {
    return found(files, path);
}

const CookedGameProgram* CookedGame::program(std::string_view path) const noexcept {
    return found(programs, path);
}

const CookedGameScene* CookedGame::scene(std::string_view path) const noexcept {
    return found(scenes, path);
}

const CookedGameMesh* CookedGame::mesh(std::string_view path) const noexcept {
    return found(meshes, path);
}

const CookedGameMaterial* CookedGame::material(std::string_view path) const noexcept {
    return found(materials, path);
}

const CookedGameTilemap* CookedGame::tilemap(std::string_view path) const noexcept {
    return found(tilemaps, path);
}

const CookedGameScatter* CookedGame::scatter(std::string_view path) const noexcept {
    return found(scatters, path);
}

const CookedGameSequence* CookedGame::sequence(std::string_view path) const noexcept {
    return found(sequences, path);
}

const CookedGameVfx* CookedGame::vfxNamed(std::string_view path) const noexcept {
    return found(vfx, path);
}

const CookedGameCover* CookedGame::cover(std::string_view path) const noexcept {
    const auto kFound = std::ranges::find(covers, path, &CookedGameCover::path);
    return kFound == covers.end() ? nullptr : &*kFound;
}

const CookedGameStand* CookedGame::stand(std::string_view path) const noexcept {
    const auto kFound = std::ranges::find(stands, path, &CookedGameStand::path);
    return kFound == stands.end() ? nullptr : &*kFound;
}

const CookedGameVolume* CookedGame::volume(std::string_view path) const noexcept {
    const auto kFound = std::ranges::find(volumes, path, &CookedGameVolume::path);
    return kFound == volumes.end() ? nullptr : &*kFound;
}

const CookedGameAnalysis* CookedGame::analysis(std::string_view path) const noexcept {
    const auto kFound = std::ranges::find(analyses, path, &CookedGameAnalysis::path);
    return kFound == analyses.end() ? nullptr : &*kFound;
}

const CookedGameTexture* CookedGame::texture(std::string_view path) const noexcept {
    return found(textures, path);
}

const CookedGameFont* CookedGame::font(std::string_view path) const noexcept {
    return found(fonts, path);
}

const CookedGameText* CookedGame::textDocument(std::string_view path) const noexcept {
    return found(texts, path);
}

const CookedGameAnimator* CookedGame::animator(std::string_view path) const noexcept {
    return found(animators, path);
}

result::Result<std::string> writeCookedGame(const CookedGame& game) {
    CookedGame sorted = game;
    std::ranges::sort(sorted.files, {}, &CookedGameFile::path);
    std::ranges::sort(sorted.programs, {}, &CookedGameProgram::path);
    std::ranges::sort(sorted.scenes, {}, &CookedGameScene::path);
    std::ranges::sort(sorted.meshes, {}, &CookedGameMesh::path);
    std::ranges::sort(sorted.animators, {}, &CookedGameAnimator::path);
    std::ranges::sort(sorted.texts, {}, &CookedGameText::path);
    std::ranges::sort(sorted.textures, {}, &CookedGameTexture::path);
    std::ranges::sort(sorted.materials, {}, &CookedGameMaterial::path);
    std::ranges::sort(sorted.fonts, {}, &CookedGameFont::path);
    std::ranges::sort(sorted.tilemaps, {}, &CookedGameTilemap::path);
    std::ranges::sort(sorted.scatters, {}, &CookedGameScatter::path);
    std::ranges::sort(sorted.sequences, {}, &CookedGameSequence::path);
    std::ranges::sort(sorted.vfx, {}, &CookedGameVfx::path);
    std::ranges::sort(sorted.covers, {}, &CookedGameCover::path);
    std::ranges::sort(sorted.stands, {}, &CookedGameStand::path);
    std::ranges::sort(sorted.volumes, {}, &CookedGameVolume::path);
    std::ranges::sort(sorted.analyses, {}, &CookedGameAnalysis::path);
    RAWFRAME_TRY(wellFormed(sorted));
    Value files = Value::array();
    for (CookedGameFile& file : sorted.files) {
        Value each = Value::object();
        each.add("path", Value::string(std::move(file.path)));
        each.add("text", Value::string(std::move(file.text)));
        files.push(std::move(each));
    }
    Value programs = Value::array();
    for (CookedGameProgram& program : sorted.programs) {
        Value each = Value::object();
        each.add("entry", Value::string(std::move(program.entry)));
        each.add("path", Value::string(std::move(program.path)));
        each.add("sources", Value::string(hexOf(program.sources)));
        programs.push(std::move(each));
    }
    Value scenes = Value::array();
    for (CookedGameScene& scene : sorted.scenes) {
        Value each = Value::object();
        each.add("path", Value::string(std::move(scene.path)));
        each.add("scene", Value::string(hexOf(scene.scene)));
        scenes.push(std::move(each));
    }
    Value meshes = Value::array();
    for (CookedGameMesh& mesh : sorted.meshes) {
        Value each = Value::object();
        each.add("mesh", Value::string(hexOf(mesh.mesh)));
        each.add("path", Value::string(std::move(mesh.path)));
        meshes.push(std::move(each));
    }
    Value animators = Value::array();
    for (CookedGameAnimator& animator : sorted.animators) {
        Value each = Value::object();
        each.add("graph", Value::string(hexOf(animator.graph)));
        each.add("path", Value::string(std::move(animator.path)));
        animators.push(std::move(each));
    }
    Value texts = Value::array();
    for (CookedGameText& text : sorted.texts) {
        Value each = Value::object();
        each.add("document", Value::string(hexOf(text.document)));
        each.add("path", Value::string(std::move(text.path)));
        texts.push(std::move(each));
    }
    Value textures = Value::array();
    for (CookedGameTexture& texture : sorted.textures) {
        Value each = Value::object();
        each.add("path", Value::string(std::move(texture.path)));
        each.add("texture", Value::string(hexOf(texture.texture)));
        textures.push(std::move(each));
    }
    Value materials = Value::array();
    for (CookedGameMaterial& material : sorted.materials) {
        Value each = Value::object();
        each.add("material", Value::string(hexOf(material.material)));
        each.add("path", Value::string(std::move(material.path)));
        materials.push(std::move(each));
    }
    Value fonts = Value::array();
    for (CookedGameFont& font : sorted.fonts) {
        Value each = Value::object();
        each.add("font", Value::string(hexOf(font.font)));
        each.add("path", Value::string(std::move(font.path)));
        fonts.push(std::move(each));
    }
    Value record = Value::object();
    if (!sorted.analyses.empty()) {
        Value analyses = Value::array();
        for (CookedGameAnalysis& analysis : sorted.analyses) {
            Value each = Value::object();
            each.add("analysis", Value::string(hexOf(analysis.analysis)));
            each.add("path", Value::string(std::move(analysis.path)));
            analyses.push(std::move(each));
        }
        record.add("analyses", std::move(analyses));
    }
    record.add("animators", std::move(animators));
    record.add("files", std::move(files));
    record.add("fonts", std::move(fonts));
    record.add("formatVersion", Value::integer(8));
    record.add("kind", Value::string("game.description"));
    record.add("materials", std::move(materials));
    record.add("meshes", std::move(meshes));
    record.add("programs", std::move(programs));
    if (!sorted.scatters.empty()) {
        Value scatters = Value::array();
        for (CookedGameScatter& scatter : sorted.scatters) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(scatter.path)));
            each.add("placed", Value::string(hexOf(scatter.placed)));
            scatters.push(std::move(each));
        }
        record.add("scatters", std::move(scatters));
    }
    record.add("scenes", std::move(scenes));
    if (!sorted.sequences.empty()) {
        Value sequences = Value::array();
        for (CookedGameSequence& sequence : sorted.sequences) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(sequence.path)));
            each.add("sequence", Value::string(hexOf(sequence.sequence)));
            sequences.push(std::move(each));
        }
        record.add("sequences", std::move(sequences));
    }
    if (!sorted.vfx.empty()) {
        Value vfx = Value::array();
        for (CookedGameVfx& one : sorted.vfx) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(one.path)));
            each.add("vfx", Value::string(hexOf(one.vfx)));
            vfx.push(std::move(each));
        }
        record.add("vfx", std::move(vfx));
    }
    if (!sorted.volumes.empty()) {
        Value volumes = Value::array();
        for (CookedGameVolume& volume : sorted.volumes) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(volume.path)));
            each.add("volume", Value::string(hexOf(volume.volume)));
            volumes.push(std::move(each));
        }
        record.add("volumes", std::move(volumes));
    }
    if (!sorted.covers.empty()) {
        Value covers = Value::array();
        for (CookedGameCover& cover : sorted.covers) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(cover.path)));
            each.add("cover", Value::string(hexOf(cover.cover)));
            covers.push(std::move(each));
        }
        record.add("covers", std::move(covers));
    }
    if (!sorted.stands.empty()) {
        Value stands = Value::array();
        for (CookedGameStand& stand : sorted.stands) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(stand.path)));
            each.add("stand", Value::string(hexOf(stand.stand)));
            stands.push(std::move(each));
        }
        record.add("stands", std::move(stands));
    }
    record.add("text", Value::string(std::move(sorted.text)));
    record.add("texts", std::move(texts));
    record.add("textures", std::move(textures));
    if (!sorted.tilemaps.empty()) {
        Value tilemaps = Value::array();
        for (CookedGameTilemap& tilemap : sorted.tilemaps) {
            Value each = Value::object();
            each.add("path", Value::string(std::move(tilemap.path)));
            each.add("tilemap", Value::string(hexOf(tilemap.tilemap)));
            tilemaps.push(std::move(each));
        }
        record.add("tilemaps", std::move(tilemaps));
    }
    auto written = document::writeCanonicalRecord(record);
    if (!written.has_value()) {
        return std::unexpected<result::Error>{invalid("a cooked game's text is not what a record can hold")};
    }
    return written;
}

result::Result<CookedGame> readCookedGame(std::string_view bytes) {
    auto parsed = document::parseCanonicalRecord(bytes);
    if (!parsed.has_value()) {
        return std::unexpected<result::Error>{invalid("a cooked game is not a canonical record")};
    }
    const Value* kind = parsed->find("kind");
    const Value* version = parsed->find("formatVersion");
    const Value* files = parsed->find("files");
    const Value* programs = parsed->find("programs");
    const Value* scenes = parsed->find("scenes");
    const Value* meshes = parsed->find("meshes");
    const Value* animators = parsed->find("animators");
    const Value* texts = parsed->find("texts");
    const Value* textures = parsed->find("textures");
    const Value* materials = parsed->find("materials");
    const Value* fonts = parsed->find("fonts");
    // Tilemaps and scatters where a game has any.
    const Value* tilemaps = parsed->find("tilemaps");
    const Value* scatters = parsed->find("scatters");
    // Sequences, visual effects, covers, stands, light volumes and analyses the same.
    const Value* sequences = parsed->find("sequences");
    const Value* vfx = parsed->find("vfx");
    const Value* covers = parsed->find("covers");
    const Value* stands = parsed->find("stands");
    const Value* volumes = parsed->find("volumes");
    const Value* analyses = parsed->find("analyses");
    const std::array kOptional = {tilemaps, scatters, sequences, vfx, covers, stands, volumes, analyses};
    const auto kPresent = static_cast<std::size_t>(std::ranges::count_if(kOptional, [](const Value* part) {
        return part != nullptr;
    }));
    const std::string* text = textOf(*parsed, 12 + kPresent, "text");
    if (kind == nullptr || kind->text() == nullptr || *kind->text() != "game.description" || version == nullptr ||
        version->integer() != 8 || files == nullptr || files->kind() != Value::Kind::Array || programs == nullptr ||
        programs->kind() != Value::Kind::Array || scenes == nullptr || scenes->kind() != Value::Kind::Array ||
        meshes == nullptr || meshes->kind() != Value::Kind::Array || animators == nullptr ||
        animators->kind() != Value::Kind::Array || texts == nullptr || texts->kind() != Value::Kind::Array ||
        textures == nullptr || textures->kind() != Value::Kind::Array || materials == nullptr ||
        materials->kind() != Value::Kind::Array || fonts == nullptr || fonts->kind() != Value::Kind::Array ||
        text == nullptr || std::ranges::any_of(kOptional, [](const Value* part) {
            // An empty one is left out, so that a game has one record alone.
            return part != nullptr && (part->kind() != Value::Kind::Array || part->items().empty());
        })) {
        return std::unexpected<result::Error>{invalid("a cooked game is game.description, format 8, and its parts")};
    }
    CookedGame game{.text = *text};
    for (const Value& each : files->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::string* fileText = textOf(each, 2, "text");
        if (path == nullptr || fileText == nullptr) {
            return std::unexpected<result::Error>{invalid("a cooked game's file is a path and a text")};
        }
        game.files.push_back(CookedGameFile{.path = *path, .text = *fileText});
    }
    for (const Value& each : programs->items()) {
        const std::string* path = textOf(each, 3, "path");
        const std::string* entry = textOf(each, 3, "entry");
        const std::optional<base::Bits128> kSources = identityOf(textOf(each, 3, "sources"));
        if (path == nullptr || entry == nullptr || !kSources.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's program is a path, sources, and entry")};
        }
        game.programs.push_back(CookedGameProgram{.path = *path, .sources = *kSources, .entry = *entry});
    }
    for (const Value& each : scenes->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kScene = identityOf(textOf(each, 2, "scene"));
        if (path == nullptr || !kScene.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's scene is a path and a scene")};
        }
        game.scenes.push_back(CookedGameScene{.path = *path, .scene = *kScene});
    }
    for (const Value& each : meshes->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kMesh = identityOf(textOf(each, 2, "mesh"));
        if (path == nullptr || !kMesh.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's mesh is a path and a mesh")};
        }
        game.meshes.push_back(CookedGameMesh{.path = *path, .mesh = *kMesh});
    }
    for (const Value& each : animators->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kGraph = identityOf(textOf(each, 2, "graph"));
        if (path == nullptr || !kGraph.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's animator is a path and a graph")};
        }
        game.animators.push_back(CookedGameAnimator{.path = *path, .graph = *kGraph});
    }
    for (const Value& each : texts->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kDocument = identityOf(textOf(each, 2, "document"));
        if (path == nullptr || !kDocument.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's text is a path and a document")};
        }
        game.texts.push_back(CookedGameText{.path = *path, .document = *kDocument});
    }
    for (const Value& each : textures->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kTexture = identityOf(textOf(each, 2, "texture"));
        if (path == nullptr || !kTexture.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's texture is a path and a texture")};
        }
        game.textures.push_back(CookedGameTexture{.path = *path, .texture = *kTexture});
    }
    for (const Value& each : materials->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kMaterial = identityOf(textOf(each, 2, "material"));
        if (path == nullptr || !kMaterial.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's material is a path and a material")};
        }
        game.materials.push_back(CookedGameMaterial{.path = *path, .material = *kMaterial});
    }
    for (const Value& each : fonts->items()) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kFont = identityOf(textOf(each, 2, "font"));
        if (path == nullptr || !kFont.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's font is a path and a font")};
        }
        game.fonts.push_back(CookedGameFont{.path = *path, .font = *kFont});
    }
    for (const Value& each : tilemaps != nullptr ? tilemaps->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kTilemap = identityOf(textOf(each, 2, "tilemap"));
        if (path == nullptr || !kTilemap.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's tilemap is a path and a tilemap")};
        }
        game.tilemaps.push_back(CookedGameTilemap{.path = *path, .tilemap = *kTilemap});
    }
    for (const Value& each : scatters != nullptr ? scatters->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kPlaced = identityOf(textOf(each, 2, "placed"));
        if (path == nullptr || !kPlaced.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's scatter is a path and its placements")};
        }
        game.scatters.push_back(CookedGameScatter{.path = *path, .placed = *kPlaced});
    }
    for (const Value& each : sequences != nullptr ? sequences->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kSequence = identityOf(textOf(each, 2, "sequence"));
        if (path == nullptr || !kSequence.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's sequence is a path and a sequence")};
        }
        game.sequences.push_back(CookedGameSequence{.path = *path, .sequence = *kSequence});
    }
    for (const Value& each : analyses != nullptr ? analyses->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kAnalysis = identityOf(textOf(each, 2, "analysis"));
        if (path == nullptr || !kAnalysis.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's analysis is a path and an analysis")};
        }
        game.analyses.push_back(CookedGameAnalysis{.path = *path, .analysis = *kAnalysis});
    }
    for (const Value& each : vfx != nullptr ? vfx->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kVfx = identityOf(textOf(each, 2, "vfx"));
        if (path == nullptr || !kVfx.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's vfx is a path and a visual effect")};
        }
        game.vfx.push_back(CookedGameVfx{.path = *path, .vfx = *kVfx});
    }
    for (const Value& each : covers != nullptr ? covers->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kCover = identityOf(textOf(each, 2, "cover"));
        if (path == nullptr || !kCover.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's cover is a path and a cover")};
        }
        game.covers.push_back(CookedGameCover{.path = *path, .cover = *kCover});
    }
    for (const Value& each : stands != nullptr ? stands->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kStand = identityOf(textOf(each, 2, "stand"));
        if (path == nullptr || !kStand.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's stand is a path and a stand")};
        }
        game.stands.push_back(CookedGameStand{.path = *path, .stand = *kStand});
    }
    for (const Value& each : volumes != nullptr ? volumes->items() : std::span<const Value>{}) {
        const std::string* path = textOf(each, 2, "path");
        const std::optional<base::Bits128> kVolume = identityOf(textOf(each, 2, "volume"));
        if (path == nullptr || !kVolume.has_value()) {
            return std::unexpected<result::Error>{invalid("a cooked game's light volume is a path and a volume")};
        }
        game.volumes.push_back(CookedGameVolume{.path = *path, .volume = *kVolume});
    }
    RAWFRAME_TRY(wellFormed(game));
    return game;
}

} // namespace rawframe::world_kest
