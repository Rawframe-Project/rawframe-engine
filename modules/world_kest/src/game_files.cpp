#include "rawframe/world_kest/game_files.h"

#include "game_reads.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/variant.h"
#include "rawframe/base/threads.h"
#include "rawframe/composition/composition.h"
#include "rawframe/content/named_path.h"
#include "rawframe/content/reads_ahead.h"
#include "rawframe/content/sidecar.h"
#include "rawframe/document/json.h"
#include "rawframe/document/source_text.h"
#include "rawframe/execution/job_scope.h"
#include "rawframe/kest_library/library.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/scene/scene.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/world_kest/cooked_game.h"
#include "rawframe/world_kest/cooked_mod.h"
#include "rawframe/world_kest/errors.h"
#include "rawframe/world_kest/mod.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <span>

#if RAWFRAME_FILE_SYSTEM
#include <fstream>
#endif

namespace rawframe::world_kest {

std::unexpected<result::Error> unreadable(std::string_view why, std::string_view where) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::NotFound, kWorldKestDomain, code(WorldKestError::UnreadableFile), why)
            .error()
            .withContext("path", where)};
}

result::Result<content::VerifiedContent>
waitedFor(result::Result<execution::AsyncHandle<content::VerifiedContent>> started) {
    RAWFRAME_TRY_ASSIGN(execution::AsyncHandle<content::VerifiedContent> read, std::move(started));
    // Cancelled only when the Runtime is stopping as it composes.
    return execution::toResult(read.wait(),
                               execution::CancellationMapping{.errorClass = result::ErrorClass::Unavailable,
                                                              .domain = kWorldKestDomain,
                                                              .code = code(WorldKestError::UnreadableFile),
                                                              .description = "a game's read was cancelled"});
}

namespace {

/// The most clips and skeletons a game's animators reach.
constexpr std::size_t kMaximumAnimationDocuments = 4096;

/// The largest sidecar or Kest file a game reads.
constexpr std::size_t kLargestFile = std::size_t{1} << 20U;
/// The largest description: the lines one may have, 128 bytes each, where a
/// line naming a mesh takes some 40.
constexpr std::size_t kLargestDescription = kMaximumGameLines * 128;
static_assert(kLargestDescription == std::size_t{8} << 20U);
/// The largest document, a scene or a terrain: what its own reader takes, as
/// the cook does, so that a game that cooks can be opened.
constexpr std::size_t kLargestDocument = document::ReadLimits{}.maximumBytes;
/// The largest stand: the plants one may have, 128 bytes a line, where one
/// takes some 15.
constexpr std::size_t kLargestStand = std::size_t{1} << 27U;

/// The most bytes the file at `path`, relative to the game, may have.
std::size_t mostOf(std::string_view path, std::string_view description) {
    if (path == description) {
        return kLargestDescription;
    }
    if (path.ends_with(".stand")) {
        return kLargestStand;
    }
    return path.ends_with(".kest") || path.ends_with(content::kSidecarSuffix) ? kLargestFile : kLargestDocument;
}

result::Result<void> fits(std::string_view path, std::uintmax_t bytes, std::size_t most) {
    if (bytes <= most) {
        return {};
    }
    return std::unexpected<result::Error>{unreadable("a game file is larger than it may be", path)
                                              .error()
                                              .withContext("bytes", std::to_string(bytes))
                                              .withContext("most", std::to_string(most))};
}

} // namespace

struct GameFiles::Reader {
    /// A file by its path relative to the game's directory, no larger than
    /// `mostOf` says.
    std::function<result::Result<std::string>(std::string_view path)> bytes;
    std::function<bool(std::string_view path)> exists;
    /// Every file's relative path, `/` between parts.
    std::function<result::Result<std::vector<std::string>>()> list;

    /// The file, its lines ended as a game's are wherever it was checked
    /// out.
    [[nodiscard]] result::Result<std::string> read(std::string_view path) const {
        RAWFRAME_TRY_ASSIGN(std::string file, bytes(path));
        document::endLinesWithLineFeeds(file);
        return file;
    }
};

namespace {

/// The graph that the variant at `path`, `text`, makes, as the cook makes it.
template <typename Reader>
result::Result<std::string> variedGraph(const Reader& reader, std::string_view path, std::string_view text) {
    const auto kSaying = [path](auto refused) {
        return std::unexpected<result::Error>{std::move(refused).error().withContext("path", path)};
    };
    auto variant = animation::readVariant(text);
    if (!variant.has_value()) {
        return kSaying(std::move(variant));
    }
    const std::string kGraph = pathBeside(path, variant->graph);
    if (kGraph.starts_with("..") || variant->graph.starts_with('/')) {
        return unreadable("a variant's graph lies in the game's directory", path);
    }
    RAWFRAME_TRY_ASSIGN(const std::string kText, reader.read(kGraph));
    auto graph = animation::readGraph(kText);
    if (!graph.has_value()) {
        return std::unexpected<result::Error>{std::move(graph).error().withContext("path", kGraph)};
    }
    auto made = animation::varied(std::move(*graph), *variant);
    if (!made.has_value()) {
        return kSaying(std::move(made));
    }
    return animation::writeGraph(*made);
}

/// Sources by the identity their sidecars give them, as relative paths.
using Sources = std::vector<std::pair<base::Bits128, std::string>>;

/// The source of each sidecar the reader lists that `importer` cooks, by
/// the identity it gives it. A sidecar that does not read is no one's.
template <typename Reader> result::Result<Sources> sourcesBySidecar(const Reader& reader, std::string_view importer) {
    Sources sources;
    RAWFRAME_TRY_ASSIGN(const std::vector<std::string> kPaths, reader.list());
    for (const std::string& path : kPaths) {
        if (!path.ends_with(content::kSidecarSuffix)) {
            continue;
        }
        RAWFRAME_TRY_ASSIGN(const std::string kText, reader.read(path));
        const auto kSidecar = content::readSidecar(kText);
        if (kSidecar.has_value() && kSidecar->importer == importer) {
            sources.emplace_back(kSidecar->id.value, path.substr(0, path.size() - content::kSidecarSuffix.size()));
        }
    }
    return sources;
}

/// Every `.kest` file the reader lists, by its relative path, in path order.
template <typename Reader> result::Result<std::vector<kest::SourceFile>> kestFilesOf(const Reader& reader) {
    std::vector<kest::SourceFile> files;
    RAWFRAME_TRY_ASSIGN(const std::vector<std::string> kPaths, reader.list());
    for (const std::string& path : kPaths) {
        if (!path.ends_with(".kest")) {
            continue;
        }
        if (files.size() == kest_library::kMaximumGameFiles) {
            return unreadable("a game has more Kest files than a game may", path);
        }
        RAWFRAME_TRY_ASSIGN(std::string text, reader.read(path));
        files.push_back(kest::SourceFile{.path = path, .text = std::move(text)});
    }
    std::ranges::sort(files, {}, &kest::SourceFile::path);
    return files;
}

#if RAWFRAME_FILE_SYSTEM
result::Result<std::string> readText(const std::filesystem::path& path, std::size_t most = kLargestFile) {
    std::error_code error;
    const std::uintmax_t kSize = std::filesystem::file_size(path, error);
    if (error) {
        return unreadable(std::filesystem::exists(path, error) ? "a game file cannot be read"
                                                               : "a game file does not exist",
                          path.string());
    }
    RAWFRAME_TRY(fits(path.string(), kSize, most));
    std::ifstream file{path, std::ios::binary};
    std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    if (!file.is_open() || text.size() != kSize) {
        return unreadable("a game file cannot be read", path.string());
    }
    return text;
}

/// The text of the file a game names `named`, which is in its directory.
result::Result<std::string>
readNamed(const std::filesystem::path& directory, std::string_view named, std::size_t most = kLargestFile) {
    const std::optional<std::filesystem::path> kFile = content::fileWithin(directory, named);
    if (!kFile) {
        return unreadable("a game names its files by a path within its own directory that every system reads alike",
                          named);
    }
    return readText(*kFile, most);
}

/// Every regular file under `directory`, by its path relative to it.
result::Result<std::vector<std::string>> filesUnder(const std::filesystem::path& directory) {
    std::vector<std::string> paths;
    std::error_code error;
    for (auto entry = std::filesystem::recursive_directory_iterator{directory, error};
         !error && entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(error)) {
        std::error_code unknown;
        if (entry->is_regular_file(unknown)) {
            paths.push_back(entry->path().lexically_relative(directory).generic_string());
        }
    }
    if (error) {
        return unreadable("a game's directory cannot be listed", directory.string());
    }
    return paths;
}
#endif

/// Every document name the description uses.
std::vector<std::string> documentNames(const GameDescription& description) {
    std::vector<std::string> names;
    if (description.controls && !description.controls->actions.empty()) {
        names.push_back(description.controls->actions);
    }
    if (!description.styles.empty()) {
        names.push_back(description.styles);
    }
    if (!description.ui.empty()) {
        names.push_back(description.ui);
    }
    if (description.audio) {
        names.push_back(description.audio->mixer);
        if (!description.audio->acoustics.empty()) {
            names.push_back(description.audio->acoustics);
        }
        if (!description.audio->music.empty()) {
            names.push_back(description.audio->music);
        }
        for (const GameSound& sound : description.audio->sounds) {
            names.push_back(sound.path);
        }
    }
    std::ranges::sort(names);
    const auto kRepeated = std::ranges::unique(names);
    names.erase(kRepeated.begin(), kRepeated.end());
    return names;
}

/// Every program name the description uses.
std::vector<std::string> programNames(const GameDescription& description) {
    std::vector<std::string> names = {description.program};
    if (description.controls && description.controls->program != description.program) {
        names.push_back(description.controls->program);
    }
    return names;
}

std::unexpected<result::Error> invalid(std::string_view why, std::string_view name) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::DataLoss, kWorldKestDomain, code(WorldKestError::CookedGameInvalid), why)
            .error()
            .withContext("name", name)};
}

/// Joins the meshes' subassets to a game's own textures and materials, whose
/// identities it looks up rather than searches for, since each may be
/// thousands.
class SubassetsOf {
public:
    SubassetsOf(std::vector<GameTextureResource>& textures, std::vector<GameMaterialResource>& materials)
        : textures_(&textures), materials_(&materials) {
        for (const GameTextureResource& kTexture : textures) {
            textureIds_.insert(kTexture.id);
        }
        for (const GameMaterialResource& kMaterial : materials) {
            materialIds_.insert(kMaterial.id);
        }
    }

    /// Adds a mesh's material and texture subassets, by their keys and
    /// resources; false when one's identity is a material's or texture's the
    /// game already has.
    [[nodiscard]] bool add(std::string_view mesh, std::span<const std::pair<std::string, base::Bits128>> subassets) {
        for (const auto& [kKey, kResource] : subassets) {
            const std::uint64_t kId = subassetIdentity(kResource);
            if (kKey.starts_with("material/")) {
                if (!materialIds_.insert(kId).second) {
                    return false;
                }
                materials_->push_back(GameMaterialResource{
                    .id = kId, .path = subassetPath(mesh, kKey), .material = kResource, .subasset = true});
            } else if (kKey.starts_with("texture/")) {
                if (!textureIds_.insert(kId).second) {
                    return false;
                }
                textures_->push_back(
                    GameTextureResource{.id = kId, .path = subassetPath(mesh, kKey), .texture = kResource});
            }
        }
        return true;
    }

private:
    std::vector<GameTextureResource>* textures_;
    std::vector<GameMaterialResource>* materials_;
    std::set<std::uint64_t> textureIds_;
    std::set<std::uint64_t> materialIds_;
};

/// Those of a cooked game's names that begin with `prefix`: they stand
/// together, since the names are in order.
template <typename Named> std::span<const Named> under(const std::vector<Named>& named, std::string_view prefix) {
    const auto kFirst = std::ranges::lower_bound(named, prefix, {}, [](const Named& each) {
        return std::string_view{each.path};
    });
    const auto kEnd = std::find_if_not(kFirst, named.end(), [prefix](const Named& each) {
        return each.path.starts_with(prefix);
    });
    return {kFirst, kEnd};
}

std::string hexOf(base::Bits128 id) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(id, digits);
    return std::string{digits.data(), digits.size()};
}

/// Those bytes as text.
result::Result<std::string> readResource(content::ContentStore& store, const content::ResourceRef& reference) {
    RAWFRAME_TRY_ASSIGN(const content::VerifiedContent kRead, waitedFor(store.read(reference)));
    const std::span<const std::byte> kBytes = kRead.bytes();
    return std::string{reinterpret_cast<const char*>(kBytes.data()), kBytes.size()};
}

} // namespace

std::string subassetPath(std::string_view source, std::string_view key) {
    return std::string{source} + "#" + std::string{key};
}

namespace {

/// Each of the scenes `texts` hold as a worker read it, none where none did,
/// and `meanwhile` done on this thread: what waits for the disk, since a worker
/// that waited would run the disk's other tasks.
std::vector<std::optional<result::Result<scene::Scene>>>
scenesBeside(std::ranges::random_access_range auto&& texts, const execution::Helpers& helpers, const auto& meanwhile) {
    std::vector<std::optional<result::Result<scene::Scene>>> made(std::ranges::size(texts));
    if (helpers.executor == nullptr) {
        meanwhile();
        return made;
    }
    // Waits for its jobs as it goes, whatever comes of the rest.
    auto jobs = execution::JobScope::create(*helpers.executor, helpers.owner, *helpers.scope);
    for (std::size_t at = 0; jobs.has_value() && at < made.size(); ++at) {
        jobs->run([&into = made[at], &text = texts[at]](execution::CancellationToken) {
            into = scene::readScene(text);
            return result::Status{};
        });
    }
    meanwhile();
    if (jobs.has_value()) {
        static_cast<void>(jobs->join());
    }
    return made;
}

std::unexpected<result::Error> modRefused(std::string_view why, std::string_view mod) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kWorldKestDomain, code(WorldKestError::ModRefused), why)
            .error()
            .withContext("mod", mod)};
}

} // namespace

result::Status GameFiles::readMods(game_content::GameContent* content) {
    const game_content::ComposedBuild* game = content != nullptr ? content->composedGame() : nullptr;
    if (game == nullptr) {
        return checkMods(description_, "", {}, heldComponents_).transform([](const std::vector<SetAsideClaim>&) {});
    }
    const content::ResourceTypeId kModType{kCookedModType};
    const content::ResourceTypeId kSceneType{scene::kSceneType};
    const std::array<content::AdmittedRepresentation, 1> kAdmitted = {content::AdmittedRepresentation{
        .type = kModType, .representation = *content::RepresentationId::parse(kCookedModRepresentation)}};
    std::vector<ComposedMod> mods;
    std::vector<CookedMod> cooked;
    for (const game_content::ComposedBuild& build : content->composedMods()) {
        if (mods.empty()) {
            RAWFRAME_TRY(content->admit(kAdmitted));
        }
        // A mod's Build holds its one description.
        const auto kIsMod = [&kModType](const content::ManifestEntry& entry) {
            return entry.type == kModType;
        };
        const auto kEntry = std::ranges::find_if(build.entries, kIsMod);
        if (kEntry == build.entries.end() || std::ranges::count_if(build.entries, kIsMod) != 1) {
            return modRefused("a mod's Build holds one mod description", build.reference.subject);
        }
        RAWFRAME_TRY_ASSIGN(const std::string kRecord,
                            readResource(content->store(), content::ResourceRef{.id = kEntry->id, .type = kModType}));
        RAWFRAME_TRY_ASSIGN(CookedMod read, readCookedMod(kRecord));
        RAWFRAME_TRY_ASSIGN(ModDescription description, parseMod(read.text));
        mods.push_back(ComposedMod{.subject = build.reference.subject, .description = std::move(description)});
        cooked.push_back(std::move(read));
    }
    RAWFRAME_TRY_ASSIGN(setAside_, checkMods(description_, game->reference.subject, mods, heldComponents_));
    // A claim the game's preference gave another mod is taken no further.
    for (const SetAsideClaim& claim : setAside_) {
        ModDescription& description = std::ranges::find(mods, claim.mod, &ComposedMod::subject)->description;
        std::erase_if(description.contributions, [&claim](const ModContribution& each) {
            return each.point == claim.point;
        });
        std::erase_if(description.handlers, [&claim](const ModHandler& each) {
            return each.point == claim.point;
        });
        std::erase_if(description.providers, [&claim](const ModProvider& each) {
            return each.point == claim.point;
        });
        std::erase_if(description.replacements, [&claim](const ModReplacement& each) {
            return each.point == claim.point;
        });
    }
    for (const game_content::ComposedBuild& build : content->composedMods()) {
        modBuilds_.push_back(build.reference);
    }
    // Taken: each contributed scene, as the mod's record names it.
    for (std::size_t at = 0; at < mods.size(); ++at) {
        for (const ModContribution& contribution : mods[at].description.contributions) {
            const CookedGameScene* const kScene = cooked[at].scene(contribution.scene);
            if (kScene == nullptr) {
                return modRefused("a cooked mod does not name the resource of a scene it contributes",
                                  mods[at].subject);
            }
            RAWFRAME_TRY_ASSIGN(
                std::string text,
                readResource(content->store(),
                             content::ResourceRef{.id = content::ResourceId{kScene->scene}, .type = kSceneType}));
            modScenes_.push_back(GameModScene{.mod = mods[at].subject,
                                              .point = contribution.point,
                                              .text = std::move(text),
                                              .identity = kScene->scene});
        }
        // The program its functions are in, from the mod's own sources.
        if (mods[at].description.program.empty()) {
            continue;
        }
        if (cooked[at].programs.size() != 1 || cooked[at].programs[0].path != mods[at].description.program) {
            return modRefused("a cooked mod does not name the sources of the program its functions are in",
                              mods[at].subject);
        }
        const content::ResourceTypeId kSourcesType{kest_library::kGameSourcesType};
        RAWFRAME_TRY_ASSIGN(const std::string kSources,
                            readResource(content->store(),
                                         content::ResourceRef{.id = content::ResourceId{cooked[at].programs[0].sources},
                                                              .type = kSourcesType}));
        RAWFRAME_TRY_ASSIGN(std::vector<kest::SourceFile> files, kest_library::readGameSources(kSources));
        modPrograms_.push_back(GameModProgram{.mod = mods[at].subject,
                                              .entry = cooked[at].programs[0].entry,
                                              .files = std::move(files),
                                              .handlers = mods[at].description.handlers,
                                              .providers = mods[at].description.providers,
                                              .replacements = mods[at].description.replacements});
    }
    return {};
}

result::Result<std::shared_ptr<const kest::Program>>
GameFiles::compileMod(const GameModProgram& program, const kest::CompileSettings& settings, std::string* report) {
    return kest_library::compile(program.entry, program.files, settings, report);
}

result::Status GameFiles::readTilemaps(game_content::GameContent* content) {
    if (tilemaps_.empty()) {
        return {};
    }
    if (content == nullptr) {
        return unreadable("a game's tilemaps are read cooked, from the Runtime's content", tilemaps_.front().path);
    }
    const content::ResourceTypeId kTilemapType{tilemap::kTilemapType};
    const std::array<content::AdmittedRepresentation, 1> kAdmitted = {content::AdmittedRepresentation{
        .type = kTilemapType, .representation = *content::RepresentationId::parse(tilemap::kTilemapRepresentation)}};
    RAWFRAME_TRY(content->admit(kAdmitted));
    for (GameTilemapResource& each : tilemaps_) {
        auto bytes = readResource(content->store(),
                                  content::ResourceRef{.id = content::ResourceId{each.tilemap}, .type = kTilemapType});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        auto parsed = tilemap::parseTilemap(*bytes);
        if (!parsed.has_value()) {
            return std::unexpected<result::Error>{std::move(parsed).error().withContext("name", each.path)};
        }
        each.map = std::make_shared<const tilemap::Tilemap>(std::move(*parsed));
        tilemapDigests_.push_back(base::sha256(std::as_bytes(std::span{bytes->data(), bytes->size()})));
    }
    return {};
}

result::Status GameFiles::readAnalyses(game_content::GameContent* content) {
    if (analyses_.empty()) {
        return {};
    }
    if (content == nullptr) {
        return unreadable("a game's sound analyses are read cooked, from the Runtime's content",
                          analyses_.front().path);
    }
    const content::ResourceTypeId kAnalysisType{sound_analysis::kSoundAnalysisType};
    const std::array<content::AdmittedRepresentation, 1> kAdmitted = {content::AdmittedRepresentation{
        .type = kAnalysisType,
        .representation = *content::RepresentationId::parse(sound_analysis::kSoundAnalysisRepresentation)}};
    RAWFRAME_TRY(content->admit(kAdmitted));
    for (GameAnalysisResource& each : analyses_) {
        auto bytes = readResource(
            content->store(), content::ResourceRef{.id = content::ResourceId{each.resource}, .type = kAnalysisType});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        const std::span<const std::byte> kBytes = std::as_bytes(std::span{bytes->data(), bytes->size()});
        auto read = sound_analysis::read(kBytes);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", each.path)};
        }
        each.analysis = std::make_shared<const sound_analysis::SoundAnalysis>(std::move(*read));
        analysisDigests_.push_back(base::sha256(kBytes));
    }
    return {};
}

result::Status GameFiles::readAnimations(
    const std::function<result::Result<std::string>(base::Bits128, animation::DocumentKind)>& read) {
    std::vector<std::pair<base::Bits128, std::string>> found;
    // Reads `id` as a document of `kind` unless it has been, and says
    // whether it was new.
    const auto kReadOnce = [&found, &read](base::Bits128 id, animation::DocumentKind kind) -> result::Result<bool> {
        if (std::ranges::contains(found, id, &std::pair<base::Bits128, std::string>::first)) {
            return false;
        }
        if (found.size() == kMaximumAnimationDocuments) {
            return unreadable("a game's animators reach more than 4,096 clips and skeletons", "");
        }
        RAWFRAME_TRY_ASSIGN(std::string text, read(id, kind));
        if (animation::documentKind(text) != kind) {
            return unreadable("an animation document is not of the kind that names it expects", hexOf(id));
        }
        found.emplace_back(id, std::move(text));
        return true;
    };
    for (const Named& graph : graphs_) {
        auto parsed = animation::readGraph(graph.text);
        if (!parsed.has_value()) {
            return std::unexpected<result::Error>{std::move(parsed).error().withContext("path", graph.name)};
        }
        for (const base::Bits128 kMask : animation::masksOf(*parsed)) {
            RAWFRAME_TRY_ASSIGN(const bool kNew, kReadOnce(kMask, animation::DocumentKind::Mask));
            if (kNew) {
                RAWFRAME_TRY(animation::readMask(found.back().second));
            }
        }
        for (const base::Bits128 kClip : animation::clipsOf(*parsed)) {
            RAWFRAME_TRY_ASSIGN(const bool kNew, kReadOnce(kClip, animation::DocumentKind::Clip));
            if (!kNew) {
                continue;
            }
            RAWFRAME_TRY_ASSIGN(const animation::Clip kRead, animation::readClip(found.back().second));
            if (kRead.skeleton.has_value()) {
                RAWFRAME_TRY(kReadOnce(*kRead.skeleton, animation::DocumentKind::Skeleton));
            }
        }
    }
    // Each animator's server subset, a mask its graph need not name.
    for (const GameAnimator& animator : description_.animators) {
        if (!animator.subset.has_value()) {
            continue;
        }
        RAWFRAME_TRY_ASSIGN(const bool kNew, kReadOnce(*animator.subset, animation::DocumentKind::Mask));
        if (kNew) {
            RAWFRAME_TRY(animation::readMask(found.back().second));
        }
    }
    std::ranges::sort(found, {}, &std::pair<base::Bits128, std::string>::first);
    animations_ = std::move(found);
    return {};
}

struct GameFiles::Made {
    struct Compiled {
        std::string name;
        kest::CompileSettings settings;
        std::shared_ptr<const kest::Program> program;
    };
    base::Mutex mutex;
    /// The game's scenes by name until each is taken.
    std::map<std::string, scene::Scene, std::less<>> scenes;
    std::vector<Compiled> compiled;
};

result::Status GameFiles::readInstanced(const std::function<result::Result<std::string>(base::Bits128)>& read) {
    made_ = made_ != nullptr ? std::move(made_) : std::make_shared<Made>();
    // Breadth first over every scene's instances; each scene once.
    std::vector<std::pair<std::string_view, const std::string*>> pending;
    for (const Named& scene : scenes_) {
        pending.emplace_back(scene.text, &scene.name);
    }
    // Reserved whole, so the texts `pending` views never move.
    std::vector<std::pair<base::Bits128, std::string>> found;
    found.reserve(scene::kMaximumInstances);
    while (!pending.empty()) {
        const auto [kText, kName] = pending.back();
        pending.pop_back();
        const auto kRead = kName != nullptr ? made_->scenes.find(*kName) : made_->scenes.end();
        RAWFRAME_TRY_ASSIGN(scene::Scene scene,
                            kRead != made_->scenes.end()
                                ? result::Result<scene::Scene>{std::move(made_->scenes.extract(kRead).mapped())}
                                : scene::readScene(kText));
        for (const scene::SceneEntity& entity : scene.entities) {
            for (const scene::SceneComponent& component : entity.components) {
                if (!std::ranges::contains(heldComponents_, component.name)) {
                    heldComponents_.push_back(component.name);
                }
            }
        }
        for (const scene::SceneInstance& instance : scene.instances) {
            if (std::ranges::contains(found, instance.scene, &std::pair<base::Bits128, std::string>::first)) {
                continue;
            }
            if (found.size() == scene::kMaximumInstances) {
                return unreadable("a game's scenes instance more than 4,096 scenes", "");
            }
            RAWFRAME_TRY_ASSIGN(std::string text, read(instance.scene));
            found.emplace_back(instance.scene, std::move(text));
            pending.emplace_back(found.back().second, nullptr);
        }
        if (kName != nullptr) {
            made_->scenes.emplace(*kName, std::move(scene));
        }
    }
    std::ranges::sort(found, {}, &std::pair<base::Bits128, std::string>::first);
    instanced_ = std::move(found);
    return {};
}

result::Result<GameFiles> GameFiles::fromReader(std::string_view description,
                                                const Reader& reader,
                                                game_content::GameContent* content,
                                                MeshReading reading,
                                                const execution::Helpers& helpers) {
    GameFiles game;
    game.named_ = true;
    RAWFRAME_TRY_ASSIGN(game.text_, reader.read(description));
    RAWFRAME_TRY_ASSIGN(game.description_, parseGame(game.text_));
    for (std::string& name : documentNames(game.description_)) {
        RAWFRAME_TRY_ASSIGN(std::string text, reader.read(name));
        game.documents_.push_back(Named{.name = std::move(name), .text = std::move(text)});
    }
    for (const std::string& name : sceneNames(game.description_)) {
        RAWFRAME_TRY_ASSIGN(std::string text, reader.read(name));
        std::optional<base::Bits128> identity;
        const std::string kSidecar = name + std::string{content::kSidecarSuffix};
        if (reader.exists(kSidecar)) {
            RAWFRAME_TRY_ASSIGN(const std::string kSidecarText, reader.read(kSidecar));
            const auto kRead = content::readSidecar(kSidecarText);
            if (kRead.has_value() && kRead->importer == "rawframe.scene") {
                identity = kRead->id.value;
            }
        }
        game.scenes_.push_back(Named{.name = name, .text = std::move(text), .identity = identity});
    }
    // A scene an instance names, and an animator's clip or skeleton, by the
    // sidecar that names it; the directory is listed only for a game that
    // asks.
    const auto kBySidecar = [&reader](std::string_view importer, std::string_view what) {
        return [&reader, importer, what, sources = std::optional<Sources>{}](
                   base::Bits128 id) mutable -> result::Result<std::string> {
            if (!sources.has_value()) {
                RAWFRAME_TRY_ASSIGN(sources, sourcesBySidecar(reader, importer));
            }
            const auto kFound = std::ranges::find(*sources, id, &Sources::value_type::first);
            if (kFound == sources->end()) {
                return unreadable(what, hexOf(id));
            }
            return reader.read(kFound->second);
        };
    };
    RAWFRAME_TRY(game.readInstanced(
        kBySidecar("rawframe.scene", "no scene beside the game has the identity an instance names")));
    for (const GameAnimator& animator : game.description_.animators) {
        RAWFRAME_TRY_ASSIGN(std::string text, reader.read(animator.path));
        if (animation::documentKind(text) == animation::DocumentKind::Variant) {
            RAWFRAME_TRY_ASSIGN(text, variedGraph(reader, animator.path, text));
        }
        game.graphs_.push_back(Named{.name = animator.path, .text = std::move(text)});
    }
    RAWFRAME_TRY(game.readAnimations(
        [animations = kBySidecar("rawframe.animation",
                                 "no clip or skeleton beside the game has the identity an animator reaches")](
            base::Bits128 id, animation::DocumentKind) mutable {
            return animations(id);
        }));
    // Each mesh, by the resource its sidecar names, and the subassets its
    // sidecar maps.
    std::vector<base::Bits128> meshes;
    std::vector<std::pair<std::string, std::vector<std::pair<std::string, base::Bits128>>>> subassets;
    for (const GameMesh& declared : game.description_.meshes) {
        const auto kSidecarText = reader.read(declared.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || !makesMeshes((*kSidecarRead)->importer)) {
            return unreadable(
                "a mesh the game names has a sidecar naming rawframe.mesh, rawframe.blockout, or rawframe.terrain",
                declared.path);
        }
        meshes.push_back((*kSidecarRead)->id.value);
        auto& mapped = subassets.emplace_back(declared.path, std::vector<std::pair<std::string, base::Bits128>>{});
        for (const auto& [kKey, kId] : (*kSidecarRead)->subassets) {
            mapped.second.emplace_back(kKey, kId.value);
        }
    }
    if (reading != MeshReading::Named) {
        RAWFRAME_TRY(game.readMeshes(content, meshes, helpers, reading));
    }
    // Each text document, by the resource its sidecar names.
    for (const std::string& text : game.description_.texts) {
        const auto kSidecarText = reader.read(text + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || (*kSidecarRead)->importer != "rawframe.text") {
            return unreadable("a text document the game names has a sidecar naming rawframe.text", text);
        }
        game.texts_.push_back(GameText{.path = text, .document = (*kSidecarRead)->id.value});
    }
    // Each tilemap, by the resource its sidecar names.
    for (const GameTilemap& tilemap : game.description_.tilemaps) {
        const auto kSidecarText = reader.read(tilemap.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() ||
            (*kSidecarRead)->importer != "rawframe.tilemap") {
            return unreadable("a tilemap the game names has a sidecar naming rawframe.tilemap", tilemap.path);
        }
        game.tilemaps_.push_back(
            GameTilemapResource{.id = tilemap.id, .path = tilemap.path, .tilemap = (*kSidecarRead)->id.value});
    }
    if (reading != MeshReading::Named) {
        RAWFRAME_TRY(game.readTilemaps(content));
    }
    // Each sound's analysis, by the subasset its sidecar maps.
    for (const GameAnalysis& each : game.description_.analyses) {
        const auto kSidecarText = reader.read(each.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || (*kSidecarRead)->importer != "rawframe.audio" ||
            !(*kSidecarRead)->subassets.contains(sound_analysis::kSoundAnalysisSubasset)) {
            return unreadable("a sound the game analyzes has a sidecar naming rawframe.audio and mapping its analysis",
                              each.path);
        }
        const content::ResourceId kMapped =
            (*kSidecarRead)->subassets.find(sound_analysis::kSoundAnalysisSubasset)->second;
        game.analyses_.push_back(GameAnalysisResource{.id = each.id, .path = each.path, .resource = kMapped.value});
    }
    if (reading == MeshReading::Cooked) {
        RAWFRAME_TRY(game.readAnalyses(content));
    }
    // Each sequence, by the resource its sidecar names, read from its
    // source.
    for (const GameSequence& each : game.description_.sequences) {
        const auto kSidecarText = reader.read(each.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() ||
            (*kSidecarRead)->importer != "rawframe.sequence") {
            return unreadable("a sequence the game names has a sidecar naming rawframe.sequence", each.path);
        }
        RAWFRAME_TRY_ASSIGN(const std::string kText, reader.read(each.path));
        auto read = sequence::parseSequence(kText);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", each.path)};
        }
        game.sequences_.push_back(
            GameSequenceResource{.id = each.id,
                                 .path = each.path,
                                 .sequence = (*kSidecarRead)->id.value,
                                 .timeline = std::make_shared<const sequence::Sequence>(std::move(*read))});
    }
    // Each visual effect, by the resource its sidecar names, read from its
    // source.
    for (const GameVfx& each : game.description_.vfx) {
        const auto kSidecarText = reader.read(each.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || (*kSidecarRead)->importer != "rawframe.vfx") {
            return unreadable("a visual effect the game names has a sidecar naming rawframe.vfx", each.path);
        }
        RAWFRAME_TRY_ASSIGN(const std::string kText, reader.read(each.path));
        auto read = vfx::readVfx(kText);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", each.path)};
        }
        game.vfx_.push_back(GameVfxResource{.id = each.id,
                                            .path = each.path,
                                            .vfx = (*kSidecarRead)->id.value,
                                            .text = kText,
                                            .document = std::make_shared<const vfx::Vfx>(std::move(*read))});
    }
    // Each cover, by the resource its sidecar names, read from its
    // source.
    for (const GameCover& each : game.description_.covers) {
        const auto kSidecarText = reader.read(each.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || (*kSidecarRead)->importer != "rawframe.cover") {
            return unreadable("a cover the game names has a sidecar naming rawframe.cover", each.path);
        }
        RAWFRAME_TRY_ASSIGN(std::string text, reader.read(each.path));
        game.covers_.push_back(GameCoverResource{
            .id = each.id, .path = each.path, .cover = (*kSidecarRead)->id.value, .text = std::move(text)});
    }
    // Each stand the same.
    for (const GameStand& each : game.description_.stands) {
        const auto kSidecarText = reader.read(each.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || (*kSidecarRead)->importer != "rawframe.stand") {
            return unreadable("a stand the game names has a sidecar naming rawframe.stand", each.path);
        }
        if (reading == MeshReading::Named) {
            continue;
        }
        RAWFRAME_TRY_ASSIGN(std::string text, reader.read(each.path));
        game.stands_.push_back(GameStandResource{
            .id = each.id, .path = each.path, .stand = (*kSidecarRead)->id.value, .bytes = std::move(text)});
    }
    // Each light volume named, and none of what it holds: a cook alone works
    // that out.
    for (const GameVolume& each : game.description_.volumes) {
        const auto kSidecarText = reader.read(each.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() ||
            (*kSidecarRead)->importer != "rawframe.light_volume") {
            return unreadable("a volume the game names has a sidecar naming rawframe.light_volume", each.path);
        }
        game.volumes_.push_back(
            GameVolumeResource{.id = each.id, .path = each.path, .volume = (*kSidecarRead)->id.value, .bytes = {}});
    }
    // Each scatter placed from its text and the terrain it names, beside
    // it, as the cook places it.
    for (const std::string& path : game.description_.scatters) {
        RAWFRAME_TRY_ASSIGN(const std::string kText, reader.read(path));
        auto read = scatter::parseScatter(kText);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", path)};
        }
        std::optional<terrain::Terrain> ground;
        if (!read->terrain.empty()) {
            const std::string kGround = pathBeside(path, read->terrain);
            RAWFRAME_TRY_ASSIGN(const std::string kGroundText, reader.read(kGround));
            auto parsed = terrain::parseTerrain(kGroundText);
            if (!parsed.has_value()) {
                return std::unexpected<result::Error>{std::move(parsed).error().withContext("name", kGround)};
            }
            ground = std::move(*parsed);
        }
        auto placed = scatter::placements(*read, ground.has_value() ? &*ground : nullptr);
        if (!placed.has_value()) {
            return std::unexpected<result::Error>{std::move(placed).error().withContext("name", path)};
        }
        game.scatters_.push_back(GameScatterResource{
            .path = path, .placed = scatter::Placed{.prefab = read->prefab, .placements = std::move(*placed)}});
    }
    // Each texture, by the resource its sidecar names.
    for (const GameTexture& texture : game.description_.textures) {
        const auto kSidecarText = reader.read(texture.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() ||
            (*kSidecarRead)->importer != "rawframe.texture") {
            return unreadable("a texture the game names has a sidecar naming rawframe.texture", texture.path);
        }
        game.textures_.push_back(
            GameTextureResource{.id = texture.id, .path = texture.path, .texture = (*kSidecarRead)->id.value});
    }
    // Each font, by the resource its sidecar names.
    for (const GameFont& font : game.description_.fonts) {
        const auto kSidecarText = reader.read(font.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() || (*kSidecarRead)->importer != "rawframe.font") {
            return unreadable("a font the game names has a sidecar naming rawframe.font", font.path);
        }
        game.fonts_.push_back(GameFontResource{.id = font.id, .path = font.path, .font = (*kSidecarRead)->id.value});
    }
    // Each material, by the resource its sidecar names: a surface, a post
    // process, or a canvas material.
    for (const GameMaterial& material : game.description_.materials) {
        const auto kSidecarText = reader.read(material.path + std::string{content::kSidecarSuffix});
        const auto kSidecarRead =
            kSidecarText.has_value() ? std::optional{content::readSidecar(*kSidecarText)} : std::nullopt;
        if (!kSidecarRead.has_value() || !kSidecarRead->has_value() ||
            ((*kSidecarRead)->importer != "rawframe.material" && (*kSidecarRead)->importer != "rawframe.postprocess" &&
             (*kSidecarRead)->importer != "rawframe.canvasmaterial")) {
            return unreadable("a material the game names has a sidecar naming rawframe.material, "
                              "rawframe.postprocess, or rawframe.canvasmaterial",
                              material.path);
        }
        game.materials_.push_back(
            GameMaterialResource{.id = material.id, .path = material.path, .material = (*kSidecarRead)->id.value});
    }
    SubassetsOf joined{game.textures_, game.materials_};
    for (const auto& [kMesh, kMapped] : subassets) {
        if (!joined.add(kMesh, kMapped)) {
            return unreadable("a mesh's subasset whose identity the game gives another", kMesh);
        }
    }
    RAWFRAME_TRY_ASSIGN(std::vector<kest::SourceFile> files, kestFilesOf(reader));
    game.sources_.push_back(std::move(files));
    for (std::string& name : programNames(game.description_)) {
        game.programs_.push_back(Program{.name = name, .entry = name, .sources = 0});
    }
    RAWFRAME_TRY(game.readMods(nullptr));
    RAWFRAME_TRY(game.readBodyStands());
    game.seal();
    return game;
}

#if RAWFRAME_FILE_SYSTEM
result::Result<GameFiles> GameFiles::fromDirectory(const std::filesystem::path& path,
                                                   game_content::GameContent* content,
                                                   MeshReading meshes,
                                                   const execution::Helpers& helpers) {
    const std::filesystem::path kDirectory = path.parent_path().empty() ? "." : path.parent_path();
    const std::string kDescription = path.filename().string();
    const Reader kReader{.bytes =
                             [&kDirectory, &kDescription](std::string_view relative) {
                                 // The description is the caller's to name, not the game's.
                                 return relative == kDescription
                                            ? readText(kDirectory / kDescription, kLargestDescription)
                                            : readNamed(kDirectory, relative, mostOf(relative, kDescription));
                             },
                         .exists =
                             [&kDirectory](std::string_view relative) {
                                 const auto kFile = content::fileWithin(kDirectory, relative);
                                 std::error_code error;
                                 return kFile && std::filesystem::is_regular_file(*kFile, error);
                             },
                         .list =
                             [&kDirectory] {
                                 return filesUnder(kDirectory);
                             }};
    RAWFRAME_TRY_ASSIGN(GameFiles game, fromReader(kDescription, kReader, content, meshes, helpers));
    game.directory_ = kDirectory;
    return game;
}
#endif

result::Result<GameFiles> GameFiles::fromHeld(std::string_view description,
                                              std::vector<std::pair<std::string, std::string>> files,
                                              game_content::GameContent* content,
                                              const execution::Helpers& helpers,
                                              MeshReading meshes) {
    std::ranges::sort(files, {}, &std::pair<std::string, std::string>::first);
    const auto kFind = [&files](std::string_view path) {
        const auto kAt = std::ranges::lower_bound(files, path, {}, &std::pair<std::string, std::string>::first);
        return kAt != files.end() && kAt->first == path ? &*kAt : nullptr;
    };
    const Reader kReader{.bytes = [&kFind, description](std::string_view path) -> result::Result<std::string> {
                             const auto* file = kFind(path);
                             if (file == nullptr) {
                                 return unreadable("a game file is not held", path);
                             }
                             RAWFRAME_TRY(fits(path, file->second.size(), mostOf(path, description)));
                             return file->second;
                         },
                         .exists =
                             [&kFind](std::string_view path) {
                                 return kFind(path) != nullptr;
                             },
                         .list = [&files]() -> result::Result<std::vector<std::string>> {
                             std::vector<std::string> paths;
                             for (const auto& file : files) {
                                 paths.push_back(file.first);
                             }
                             return paths;
                         }};
    return fromReader(description, kReader, content, meshes, helpers);
}

namespace {

/// What the game shows while the rest of it is read; none where it says nothing
/// of it or nobody draws it.
LoadingPlace::Answer loadingPictureOf(game_content::GameContent& content,
                                      const GameDescription& description,
                                      const CookedGame& cooked,
                                      const std::optional<content::AdmittedRepresentation>& image) {
    if (description.loading.empty() || !image.has_value()) {
        return nullptr;
    }
    const CookedGameFile* const kFile = cooked.file(description.loading);
    if (kFile == nullptr) {
        return invalid("the cooked description does not hold a document it names", description.loading);
    }
    auto layers = readLoading(kFile->text);
    if (!layers.has_value()) {
        return std::unexpected<result::Error>{std::move(layers).error().withContext("name", description.loading)};
    }
    auto picture = std::make_shared<LoadingPicture>();
    picture->layers = std::move(*layers);
    RAWFRAME_TRY(content.admit(std::span{&*image, 1}));
    std::size_t bytes = 0;
    for (const LoadingLayer& layer : picture->layers.layers) {
        if (layer.image == 0 ||
            std::ranges::contains(picture->images, layer.image, &std::pair<std::uint64_t, std::string>::first)) {
            continue;
        }
        const auto kDeclared = std::ranges::find(description.textures, layer.image, &GameTexture::id);
        const CookedGameTexture* const kTexture =
            kDeclared != description.textures.end() ? cooked.texture(kDeclared->path) : nullptr;
        if (kTexture == nullptr) {
            return invalid("a loading's image is one a texture line names", layer.name);
        }
        RAWFRAME_TRY_ASSIGN(
            std::string read,
            readResource(content.store(),
                         content::ResourceRef{.id = content::ResourceId{kTexture->texture}, .type = image->type}));
        // The cook counts at least as much (`loadingImageBytes`).
        bytes += read.size();
        if (bytes > kMaximumLoadingBytes) {
            return invalid("a loading's images take more than they may", layer.name);
        }
        picture->images.emplace_back(layer.image, std::move(read));
    }
    return picture;
}

} // namespace

result::Result<GameFiles> GameFiles::fromContent(game_content::GameContent& content,
                                                 content::ResourceId description,
                                                 const execution::Helpers& helpers,
                                                 LoadingPlace* loading,
                                                 MeshReading reading) {
    const content::ResourceTypeId kGameType{kCookedGameType};
    const content::ResourceTypeId kSourcesType{kest_library::kGameSourcesType};
    const content::ResourceTypeId kSceneType{scene::kSceneType};
    const content::ResourceTypeId kGraphType{animation::kGraphType};
    const content::ResourceTypeId kClipType{animation::kClipType};
    const content::ResourceTypeId kSkeletonType{animation::kSkeletonType};
    const content::ResourceTypeId kMaskType{animation::kMaskType};
    const std::array<content::AdmittedRepresentation, 7> kAdmitted = {
        content::AdmittedRepresentation{.type = kGameType,
                                        .representation = *content::RepresentationId::parse(kCookedGameRepresentation)},
        content::AdmittedRepresentation{
            .type = kSourcesType,
            .representation = *content::RepresentationId::parse(kest_library::kGameSourcesRepresentation)},
        content::AdmittedRepresentation{
            .type = kSceneType, .representation = *content::RepresentationId::parse(scene::kSceneRepresentation)},
        content::AdmittedRepresentation{
            .type = kGraphType, .representation = *content::RepresentationId::parse(animation::kGraphRepresentation)},
        content::AdmittedRepresentation{
            .type = kClipType, .representation = *content::RepresentationId::parse(animation::kClipRepresentation)},
        content::AdmittedRepresentation{.type = kSkeletonType,
                                        .representation =
                                            *content::RepresentationId::parse(animation::kSkeletonRepresentation)},
        content::AdmittedRepresentation{
            .type = kMaskType, .representation = *content::RepresentationId::parse(animation::kMaskRepresentation)}};
    RAWFRAME_TRY(content.admit(kAdmitted));
    RAWFRAME_TRY_ASSIGN(const std::string kRecord,
                        readResource(content.store(), content::ResourceRef{.id = description, .type = kGameType}));
    RAWFRAME_TRY_ASSIGN(const CookedGame kCooked, readCookedGame(kRecord));

    GameFiles game;
    game.named_ = true;
    game.text_ = kCooked.text;
    RAWFRAME_TRY_ASSIGN(game.description_, parseGame(game.text_));
    if (loading != nullptr) {
        loading->answer(loadingPictureOf(content, game.description_, kCooked, loading->asked()));
    }
    for (std::string& name : documentNames(game.description_)) {
        const CookedGameFile* const kFile = kCooked.file(name);
        if (kFile == nullptr) {
            return invalid("the cooked description does not hold a document it names", name);
        }
        game.documents_.push_back(Named{.name = std::move(name), .text = kFile->text});
    }
    for (const std::string& name : sceneNames(game.description_)) {
        const CookedGameScene* const kScene = kCooked.scene(name);
        if (kScene == nullptr) {
            return invalid("the cooked description does not name the resource of a scene it names", name);
        }
        RAWFRAME_TRY_ASSIGN(
            std::string text,
            readResource(content.store(),
                         content::ResourceRef{.id = content::ResourceId{kScene->scene}, .type = kSceneType}));
        game.scenes_.push_back(Named{.name = name, .text = std::move(text), .identity = kScene->scene});
    }
    std::vector<base::Bits128> meshes;
    for (const GameMesh& declared : game.description_.meshes) {
        const CookedGameMesh* const kMesh = kCooked.mesh(declared.path);
        if (kMesh == nullptr) {
            return invalid("the cooked description does not name the resource of a mesh it names", declared.path);
        }
        meshes.push_back(kMesh->mesh);
    }
    result::Status meshesRead;
    std::vector<std::optional<result::Result<scene::Scene>>> scenes =
        scenesBeside(game.scenes_ | std::views::transform(&Named::text), helpers, [&] {
            meshesRead = game.readMeshes(&content, meshes, helpers, reading);
        });
    game.made_ = std::make_shared<Made>();
    for (std::size_t at = 0; at < scenes.size(); ++at) {
        // Those no worker read are read below.
        if (scenes[at].has_value()) {
            RAWFRAME_TRY_ASSIGN(scene::Scene scene, std::move(*scenes[at]));
            game.made_->scenes.emplace(game.scenes_[at].name, std::move(scene));
        }
    }
    RAWFRAME_TRY(std::move(meshesRead));
    RAWFRAME_TRY(game.readInstanced([&content, &kSceneType](base::Bits128 scene) {
        return readResource(content.store(),
                            content::ResourceRef{.id = content::ResourceId{scene}, .type = kSceneType});
    }));
    for (const std::string& path : game.description_.texts) {
        const CookedGameText* const kText = kCooked.textDocument(path);
        if (kText == nullptr) {
            return invalid("the cooked description does not name the resource of a text document it names", path);
        }
        game.texts_.push_back(GameText{.path = path, .document = kText->document});
    }
    for (const GameTilemap& tilemap : game.description_.tilemaps) {
        const CookedGameTilemap* const kTilemap = kCooked.tilemap(tilemap.path);
        if (kTilemap == nullptr) {
            return invalid("the cooked description does not name the resource of a tilemap it names", tilemap.path);
        }
        game.tilemaps_.push_back(
            GameTilemapResource{.id = tilemap.id, .path = tilemap.path, .tilemap = kTilemap->tilemap});
    }
    RAWFRAME_TRY(game.readTilemaps(&content));
    for (const GameAnalysis& each : game.description_.analyses) {
        const CookedGameAnalysis* const kAnalysis = kCooked.analysis(each.path);
        if (kAnalysis == nullptr) {
            return invalid("the cooked description does not name the analysis of a sound it analyzes", each.path);
        }
        game.analyses_.push_back(
            GameAnalysisResource{.id = each.id, .path = each.path, .resource = kAnalysis->analysis});
    }
    RAWFRAME_TRY(game.readAnalyses(&content));
    // Each sequence as cooked.
    if (!game.description_.sequences.empty()) {
        const content::ResourceTypeId kSequenceType{sequence::kSequenceType};
        const std::array<content::AdmittedRepresentation, 1> kSequenceAdmitted = {content::AdmittedRepresentation{
            .type = kSequenceType,
            .representation = *content::RepresentationId::parse(sequence::kSequenceRepresentation)}};
        RAWFRAME_TRY(content.admit(kSequenceAdmitted));
    }
    for (const GameSequence& each : game.description_.sequences) {
        const CookedGameSequence* const kSequence = kCooked.sequence(each.path);
        if (kSequence == nullptr) {
            return invalid("the cooked description does not name the resource of a sequence it names", each.path);
        }
        auto bytes = readResource(content.store(),
                                  content::ResourceRef{.id = content::ResourceId{kSequence->sequence},
                                                       .type = content::ResourceTypeId{sequence::kSequenceType}});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        auto read = sequence::parseSequence(*bytes);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", each.path)};
        }
        game.sequences_.push_back(
            GameSequenceResource{.id = each.id,
                                 .path = each.path,
                                 .sequence = kSequence->sequence,
                                 .timeline = std::make_shared<const sequence::Sequence>(std::move(*read))});
    }
    // Each visual effect as cooked.
    if (!game.description_.vfx.empty()) {
        const content::ResourceTypeId kVfxType{vfx::kVfxType};
        const std::array<content::AdmittedRepresentation, 1> kVfxAdmitted = {content::AdmittedRepresentation{
            .type = kVfxType, .representation = *content::RepresentationId::parse(vfx::kVfxRepresentation)}};
        RAWFRAME_TRY(content.admit(kVfxAdmitted));
    }
    for (const GameVfx& each : game.description_.vfx) {
        const CookedGameVfx* const kVfx = kCooked.vfxNamed(each.path);
        if (kVfx == nullptr) {
            return invalid("the cooked description does not name the resource of a visual effect it names", each.path);
        }
        auto bytes = readResource(
            content.store(),
            content::ResourceRef{.id = content::ResourceId{kVfx->vfx}, .type = content::ResourceTypeId{vfx::kVfxType}});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        auto read = vfx::readVfx(*bytes);
        if (!read.has_value()) {
            return std::unexpected<result::Error>{std::move(read).error().withContext("name", each.path)};
        }
        game.vfx_.push_back(GameVfxResource{.id = each.id,
                                            .path = each.path,
                                            .vfx = kVfx->vfx,
                                            .text = std::string{*bytes},
                                            .document = std::make_shared<const vfx::Vfx>(std::move(*read))});
    }
    // Each cover as cooked.
    if (!game.description_.covers.empty()) {
        const std::array<content::AdmittedRepresentation, 1> kCoverAdmitted = {
            content::AdmittedRepresentation{.type = content::ResourceTypeId{kCoverType},
                                            .representation = *content::RepresentationId::parse(kCoverRepresentation)}};
        RAWFRAME_TRY(content.admit(kCoverAdmitted));
    }
    for (const GameCover& each : game.description_.covers) {
        const CookedGameCover* const kCover = kCooked.cover(each.path);
        if (kCover == nullptr) {
            return invalid("the cooked description does not name the resource of a cover it names", each.path);
        }
        auto bytes = readResource(content.store(),
                                  content::ResourceRef{.id = content::ResourceId{kCover->cover},
                                                       .type = content::ResourceTypeId{kCoverType}});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        game.covers_.push_back(
            GameCoverResource{.id = each.id, .path = each.path, .cover = kCover->cover, .text = std::string{*bytes}});
    }
    // Each stand as cooked.
    if (!game.description_.stands.empty()) {
        const std::array<content::AdmittedRepresentation, 1> kStandAdmitted = {
            content::AdmittedRepresentation{.type = content::ResourceTypeId{kStandType},
                                            .representation = *content::RepresentationId::parse(kStandRepresentation)}};
        RAWFRAME_TRY(content.admit(kStandAdmitted));
    }
    for (const GameStand& each : game.description_.stands) {
        const CookedGameStand* const kStand = kCooked.stand(each.path);
        if (kStand == nullptr) {
            return invalid("the cooked description does not name the resource of a stand it names", each.path);
        }
        auto bytes = readResource(content.store(),
                                  content::ResourceRef{.id = content::ResourceId{kStand->stand},
                                                       .type = content::ResourceTypeId{kStandType}});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        game.stands_.push_back(GameStandResource{
            .id = each.id, .path = each.path, .stand = kStand->stand, .bytes = std::string{*bytes}, .cooked = true});
    }
    // Each volume as cooked.
    if (!game.description_.volumes.empty()) {
        const std::array<content::AdmittedRepresentation, 1> kVolumeAdmitted = {content::AdmittedRepresentation{
            .type = content::ResourceTypeId{kVolumeType},
            .representation = *content::RepresentationId::parse(kVolumeRepresentation)}};
        RAWFRAME_TRY(content.admit(kVolumeAdmitted));
    }
    for (const GameVolume& each : game.description_.volumes) {
        const CookedGameVolume* const kVolume = kCooked.volume(each.path);
        if (kVolume == nullptr) {
            return invalid("the cooked description does not name the resource of a volume it names", each.path);
        }
        auto bytes = readResource(content.store(),
                                  content::ResourceRef{.id = content::ResourceId{kVolume->volume},
                                                       .type = content::ResourceTypeId{kVolumeType}});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", each.path)};
        }
        game.volumes_.push_back(GameVolumeResource{
            .id = each.id, .path = each.path, .volume = kVolume->volume, .bytes = std::string{*bytes}});
    }
    // Each scatter's placements as cooked.
    if (!game.description_.scatters.empty()) {
        const content::ResourceTypeId kPlacedType{scatter::kPlacedType};
        const std::array<content::AdmittedRepresentation, 1> kPlacedAdmitted = {content::AdmittedRepresentation{
            .type = kPlacedType, .representation = *content::RepresentationId::parse(scatter::kPlacedRepresentation)}};
        RAWFRAME_TRY(content.admit(kPlacedAdmitted));
    }
    for (const std::string& path : game.description_.scatters) {
        const CookedGameScatter* const kScatter = kCooked.scatter(path);
        if (kScatter == nullptr) {
            return invalid("the cooked description does not name the resource of a scatter it names", path);
        }
        auto bytes = readResource(content.store(),
                                  content::ResourceRef{.id = content::ResourceId{kScatter->placed},
                                                       .type = content::ResourceTypeId{scatter::kPlacedType}});
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{std::move(bytes).error().withContext("name", path)};
        }
        auto placed = scatter::parsePlaced(*bytes);
        if (!placed.has_value()) {
            return std::unexpected<result::Error>{std::move(placed).error().withContext("name", path)};
        }
        game.scatters_.push_back(GameScatterResource{.path = path, .placed = std::move(*placed)});
    }
    for (const GameTexture& texture : game.description_.textures) {
        const CookedGameTexture* const kTexture = kCooked.texture(texture.path);
        if (kTexture == nullptr) {
            return invalid("the cooked description does not name the resource of a texture it names", texture.path);
        }
        game.textures_.push_back(
            GameTextureResource{.id = texture.id, .path = texture.path, .texture = kTexture->texture});
    }
    for (const GameFont& font : game.description_.fonts) {
        const CookedGameFont* const kFont = kCooked.font(font.path);
        if (kFont == nullptr) {
            return invalid("the cooked description does not name the resource of a font it names", font.path);
        }
        game.fonts_.push_back(GameFontResource{.id = font.id, .path = font.path, .font = kFont->font});
    }
    for (const GameMaterial& material : game.description_.materials) {
        const CookedGameMaterial* const kMaterial = kCooked.material(material.path);
        if (kMaterial == nullptr) {
            return invalid("the cooked description does not name the resource of a material it names", material.path);
        }
        game.materials_.push_back(
            GameMaterialResource{.id = material.id, .path = material.path, .material = kMaterial->material});
    }
    // Each mesh's subassets, as the cook listed them under its path.
    SubassetsOf joined{game.textures_, game.materials_};
    for (const GameMesh& declared : game.description_.meshes) {
        const std::string kPrefix = subassetPath(declared.path, "");
        std::vector<std::pair<std::string, base::Bits128>> mapped;
        for (const CookedGameTexture& texture : under(kCooked.textures, kPrefix)) {
            mapped.emplace_back(texture.path.substr(kPrefix.size()), texture.texture);
        }
        for (const CookedGameMaterial& material : under(kCooked.materials, kPrefix)) {
            mapped.emplace_back(material.path.substr(kPrefix.size()), material.material);
        }
        if (!joined.add(declared.path, mapped)) {
            return invalid("a mesh's subasset whose identity the game gives another", declared.path);
        }
    }
    for (const GameAnimator& animator : game.description_.animators) {
        const CookedGameAnimator* const kAnimator = kCooked.animator(animator.path);
        if (kAnimator == nullptr) {
            return invalid("the cooked description does not name the resource of a graph it names", animator.path);
        }
        RAWFRAME_TRY_ASSIGN(
            std::string text,
            readResource(content.store(),
                         content::ResourceRef{.id = content::ResourceId{kAnimator->graph}, .type = kGraphType}));
        game.graphs_.push_back(Named{.name = animator.path, .text = std::move(text), .identity = kAnimator->graph});
    }
    RAWFRAME_TRY(game.readAnimations(
        [&content, &kClipType, &kSkeletonType, &kMaskType](base::Bits128 id, animation::DocumentKind kind) {
            const content::ResourceTypeId kType = kind == animation::DocumentKind::Clip   ? kClipType
                                                  : kind == animation::DocumentKind::Mask ? kMaskType
                                                                                          : kSkeletonType;
            return readResource(content.store(), content::ResourceRef{.id = content::ResourceId{id}, .type = kType});
        }));
    // Each Kest sources resource once, however many programs it holds.
    std::vector<base::Bits128> read;
    for (std::string& name : programNames(game.description_)) {
        const CookedGameProgram* const kProgram = kCooked.program(name);
        if (kProgram == nullptr) {
            return invalid("the cooked description does not name the sources of a program it names", name);
        }
        auto found = std::ranges::find(read, kProgram->sources);
        if (found == read.end()) {
            RAWFRAME_TRY_ASSIGN(
                const std::string kSources,
                readResource(content.store(),
                             content::ResourceRef{.id = content::ResourceId{kProgram->sources}, .type = kSourcesType}));
            RAWFRAME_TRY_ASSIGN(std::vector<kest::SourceFile> files, kest_library::readGameSources(kSources));
            game.sources_.push_back(std::move(files));
            read.push_back(kProgram->sources);
            found = read.end() - 1;
        }
        game.programs_.push_back(Program{.name = std::move(name),
                                         .entry = kProgram->entry,
                                         .sources = static_cast<std::size_t>(found - read.begin())});
    }
    RAWFRAME_TRY(game.readMods(&content));
    RAWFRAME_TRY(game.readBodyStands());
    game.seal();
    return game;
}

result::Result<std::string_view> GameFiles::document(std::string_view name) const {
    const auto kFound = std::ranges::find(documents_, name, &Named::name);
    if (kFound == documents_.end()) {
        return unreadable("the description names no such document", name);
    }
    return std::string_view{kFound->text};
}

result::Result<std::string_view> GameFiles::scene(std::string_view name) const {
    const auto kFound = std::ranges::find(scenes_, name, &Named::name);
    if (kFound == scenes_.end()) {
        return unreadable("the description names no such scene", name);
    }
    return std::string_view{kFound->text};
}

result::Result<scene::Scene> GameFiles::takeScene(std::string_view name) const {
    RAWFRAME_TRY_ASSIGN(const std::string_view kText, scene(name));
    {
        const std::lock_guard kLock{made_->mutex};
        if (const auto kRead = made_->scenes.find(name); kRead != made_->scenes.end()) {
            return std::move(made_->scenes.extract(kRead).mapped());
        }
    }
    return scene::readScene(kText);
}

std::optional<base::Bits128> GameFiles::sceneIdentity(std::string_view name) const {
    const auto kFound = std::ranges::find(scenes_, name, &Named::name);
    return kFound != scenes_.end() ? kFound->identity : std::nullopt;
}

result::Result<std::string_view> GameFiles::sceneById(base::Bits128 scene) const {
    const auto kFound = std::ranges::lower_bound(instanced_, scene, {}, &std::pair<base::Bits128, std::string>::first);
    if (kFound == instanced_.end() || kFound->first != scene) {
        return unreadable("no scene of the game's has that identity", "");
    }
    return std::string_view{kFound->second};
}

result::Result<std::string_view> GameFiles::animatorGraph(std::string_view path) const {
    const auto kFound = std::ranges::find(graphs_, path, &Named::name);
    if (kFound == graphs_.end()) {
        return unreadable("no animator of the game's names that graph", path);
    }
    return std::string_view{kFound->text};
}

result::Result<std::string_view> GameFiles::animationDocument(base::Bits128 id) const {
    const auto kFound = std::ranges::lower_bound(animations_, id, {}, &std::pair<base::Bits128, std::string>::first);
    if (kFound == animations_.end() || kFound->first != id) {
        return unreadable("no clip or skeleton the game's animators reach has that identity", "");
    }
    return std::string_view{kFound->second};
}

result::Result<std::shared_ptr<const kest::Program>>
GameFiles::compileAlone(std::string_view name, const kest::CompileSettings& settings, std::string* report) const {
    const auto kProgram = std::ranges::find(programs_, name, &Program::name);
    if (kProgram == programs_.end()) {
        return unreadable("the description names no such program", name);
    }
#if RAWFRAME_FILE_SYSTEM
    if (directory_) {
        const std::filesystem::path& directory = *directory_;
        const Reader kReader{.bytes =
                                 [&directory](std::string_view relative) {
                                     return readNamed(directory, relative);
                                 },
                             .exists = {},
                             .list =
                                 [&directory] {
                                     return filesUnder(directory);
                                 }};
        RAWFRAME_TRY_ASSIGN(const std::vector<kest::SourceFile> kNow, kestFilesOf(kReader));
        return kest_library::compile(kProgram->entry, kNow, settings, report);
    }
#endif
    return kest_library::compile(kProgram->entry, sources_[kProgram->sources], settings, report);
}

result::Result<std::shared_ptr<const kest::Program>>
GameFiles::compile(std::string_view name, const kest::CompileSettings& settings, std::string* report) const {
#if RAWFRAME_FILE_SYSTEM
    if (directory_) {
        return compileAlone(name, settings, report);
    }
#endif
    if (made_ == nullptr) {
        return unreadable("the description names no such program", name);
    }
    const std::lock_guard kLock{made_->mutex};
    for (const Made::Compiled& each : made_->compiled) {
        if (each.name == name && each.settings == settings) {
            return each.program;
        }
    }
    RAWFRAME_TRY_ASSIGN(auto program, compileAlone(name, settings, report));
    made_->compiled.push_back({.name = std::string{name}, .settings = settings, .program = program});
    return program;
}

} // namespace rawframe::world_kest
