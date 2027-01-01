#pragma once

// A game as a process reads it: its description, the documents the
// description names, and its Kest files, from which each program it names
// compiles with the engine's own library. One owner reads them, once
// for the Runtime, and every part of the process that plays, hears, or
// controls the game takes them from it rather than opening paths itself.
// They come from a directory in development, or from the Runtime's content
// as the cook made them, and are the same game either way.
// Directories exist only where there are files (RAWFRAME_FILE_SYSTEM):
// a web client reads its game from content.

#include "rawframe/animation/resources.h"
#include "rawframe/base/bits128.h"
#include "rawframe/base/platform.h"
#include "rawframe/base/sha256.h"
#include "rawframe/composition/participant.h"
#include "rawframe/content/composition_record.h"
#include "rawframe/content/identity.h"
#include "rawframe/execution/share.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/kest/program.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/result/result.h"
#include "rawframe/scatter/scatter.h"
#include "rawframe/scene/scene.h"
#include "rawframe/sequence/sequence.h"
#include "rawframe/sound_analysis/analysis.h"
#include "rawframe/tilemap/tilemap.h"
#include "rawframe/vfx/vfx.h"
#include "rawframe/world/layer.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/loading_picture.h"
#include "rawframe/world_kest/mod.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::world_kest {

/// A string table or translation a `text` line names, by the resource it
/// is.
struct GameText {
    std::string path;
    base::Bits128 document{};
};

/// A texture a `texture` line names, by the identity the line gives it and
/// the resource it is; or one a mesh's source holds.
struct GameTextureResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 texture{};
};

/// A tilemap a `tilemap` line names, by the identity the line gives it and
/// the resource it is, and its tiles, read cooked where the game
/// reads its meshes and null where it does not.
struct GameTilemapResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 tilemap{};
    std::shared_ptr<const tilemap::Tilemap> map;
};

/// A sequence a `sequence` line names, by the identity the line gives it
/// and the resource it is, and its keys: read from its source in
/// development and cooked from content, the same text either way.
struct GameSequenceResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 sequence{};
    std::shared_ptr<const sequence::Sequence> timeline;
};

/// A visual effect a `vfx` line names, by the identity the line gives it and
/// the resource it is, and its document: read from its source in
/// development and cooked from content, the same text either way.
struct GameVfxResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 vfx{};
    /// The document's text, which the game's digest covers, and what it
    /// says.
    std::string text;
    std::shared_ptr<const vfx::Vfx> document;
};

/// The resource a cover is cooked into: its document's text, checked, as it
/// was written.
inline constexpr base::Bits128 kCoverType = base::parseBits128Hex("bb6eac303d564cdda841e713cf34c06a").value;
inline constexpr std::string_view kCoverRepresentation = "rawframe.cover.text";

/// A cover a `cover` line names, by the identity the line gives it and the
/// resource it is, and its document's text: read from its source in
/// development and cooked from content, the same either way. The client's
/// scene alone makes a cover of it.
struct GameCoverResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 cover{};
    std::string text;
};

/// The resource a stand is cooked into: its plants packed
/// (rawframe/stand/packed.h).
inline constexpr base::Bits128 kStandType = base::parseBits128Hex("5e0b7c41d29f4d6a93c8f10e64b7a25d").value;
inline constexpr std::string_view kStandRepresentation = "rawframe.stand.packed";

/// A stand a `stand` line names, by the identity the line gives it and the
/// resource it is. The client's scene draws it, and the physics is told what
/// is solid in it (`bodyStands`), the same from either.
struct GameStandResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 stand{};
    /// Its document's text in development, or its plants as cooked.
    std::string bytes;
    bool cooked = false;
};

/// The resource a light volume is cooked into: what its places see
/// (rawframe/light_volume/packed.h).
inline constexpr base::Bits128 kVolumeType = base::parseBits128Hex("71c3ae5802f94d6bb7d05e9c4a18f236").value;
inline constexpr std::string_view kVolumeRepresentation = "rawframe.light.volume";

/// A light volume a `volume` line names, by the identity the line gives it and
/// the resource it is.
struct GameVolumeResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 volume{};
    /// What its places see, as cooked. None in development: only a cook works
    /// it out.
    std::string bytes;
};

/// A sound's analysis an `analysis` line names, by the identity the line
/// gives it and the resource it is, and the analysis, read cooked where
/// the game reads its meshes and null where it does not.
struct GameAnalysisResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 resource{};
    std::shared_ptr<const sound_analysis::SoundAnalysis> analysis;
};

/// A scatter a `scatter` line names and its copies' placements:
/// computed from its sources in development, its terrain read beside it,
/// and read as cooked from content, so both place them alike.
struct GameScatterResource {
    std::string path;
    scatter::Placed placed;
};

/// A font a `font` line names, by the identity the line gives it and the
/// resource it is.
struct GameFontResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 font{};
};

/// A material a `material` line names, by the identity the line gives it
/// and the resource it is; or one a mesh's source holds.
struct GameMaterialResource {
    std::uint64_t id = 0;
    std::string path;
    base::Bits128 material{};
    /// Whether a mesh's source holds it: a key its sidecar keeps for what
    /// the source no longer has names no resource, and is no material.
    bool subasset = false;
};

/// A subasset a game reaches through a mesh line: the mesh's
/// sidecar maps each `material/` and `texture/` key to a resource, and the
/// game knows it by the resource's first half and by its path, the mesh's,
/// `#`, and its key.
[[nodiscard]] std::string subassetPath(std::string_view source, std::string_view key);
[[nodiscard]] constexpr std::uint64_t subassetIdentity(base::Bits128 resource) noexcept {
    return resource.high;
}

/// A scene a mod contributes to one of the game's points: the mod's
/// subject, the point, the scene's text, and its resource identity.
struct GameModScene {
    std::string mod;
    std::string point;
    std::string text;
    base::Bits128 identity{};
};

/// The program a taken mod's handlers are in: the mod's subject, the
/// entry among its own Kest sources, those sources, and the event points it
/// handles with which functions.
struct GameModProgram {
    std::string mod;
    std::string entry;
    std::vector<kest::SourceFile> files;
    std::vector<ModHandler> handlers;
    std::vector<ModProvider> providers;
    std::vector<ModReplacement> replacements;
};

/// Whether a game read from its sources reads its meshes and its stands:
/// cooked, from the Runtime's content, and whole, as a Runtime must; or named
/// only, each found by its sidecar and none read, for a tool that edits the
/// game's scenes and draws or collides with nothing, so `meshes()` and
/// `stands()` are empty. A program that draws nothing holds only what is solid
/// of the meshes (`physics3d::BodyMesh::solid`), and nothing of them in a game
/// without 3D physics.
enum class MeshReading : std::uint8_t {
    Cooked,
    Solid,
    Named,
};

class GameFiles {
public:
    /// No game: `named()` is false and nothing else is asked.
    GameFiles() = default;

#if RAWFRAME_FILE_SYSTEM
    /// The game whose description is at `path`, in development: the
    /// documents and scenes it names read beside it, a scene an instance
    /// names found by the sidecar under the description's directory that
    /// names it, and its Kest files every `.kest` file under that
    /// directory. Programs compile from the
    /// files as they are when asked, so a changed file is seen. Each mesh
    /// is the resource its sidecar names, read from `content`: the
    /// runtime decodes no source format, so a game with meshes needs its
    /// sources cooked. Each animator's graph is read beside it too, and the
    /// clips and masks it names and their skeletons by the sidecars under
    /// the description's directory that name them. `more` is as `parseGame`
    /// has it.
    [[nodiscard]] static result::Result<GameFiles> fromDirectory(const std::filesystem::path& path,
                                                                 game_content::GameContent* content = nullptr,
                                                                 MeshReading meshes = MeshReading::Cooked,
                                                                 const execution::Helpers& helpers = {},
                                                                 std::vector<result::Error>* more = nullptr);
#endif
    /// The same game from its files held in memory, by their paths relative
    /// to the description's directory: `description` is the description's
    /// own path among them. Read exactly as from a directory, except that
    /// nothing is watched for a reload. For tests and development clients
    /// that hold a game's sources rather than a disk's.
    [[nodiscard]] static result::Result<GameFiles> fromHeld(std::string_view description,
                                                            std::vector<std::pair<std::string, std::string>> files,
                                                            game_content::GameContent* content = nullptr,
                                                            const execution::Helpers& helpers = {},
                                                            MeshReading meshes = MeshReading::Cooked,
                                                            std::vector<result::Error>* more = nullptr);
    /// The game whose cooked description is `description` in `content`:
    /// its documents from the description's record, each scene from
    /// the scene resource it names, each mesh from the mesh resource
    /// it names, each animator's graph from the graph resource it
    /// names, the clips, masks, and skeletons below it by their
    /// identities, and each program's files from the Kest sources resource
    /// it names.
    /// Admits their representations, and waits for each read. Refused when
    /// a read fails, a record does not read, or the description uses a
    /// name the record does not answer. `helpers` share what is decoded, here
    /// as in the others.
    [[nodiscard]] static result::Result<GameFiles> fromContent(game_content::GameContent& content,
                                                               content::ResourceId description,
                                                               const execution::Helpers& helpers = {},
                                                               LoadingPlace* loading = nullptr,
                                                               MeshReading reading = MeshReading::Cooked);

    [[nodiscard]] bool named() const noexcept {
        return named_;
    }
    [[nodiscard]] const std::string& text() const noexcept {
        return text_;
    }
    [[nodiscard]] const GameDescription& description() const noexcept {
        return description_;
    }
    /// Replicates each entity's layer too, as an editor's preview asks of
    /// both its server and its client so the client hides a layer;
    /// a game that replicates nothing is left as it is.
    void replicateLayers() {
        if (!description_.replicated.empty() &&
            !std::ranges::contains(description_.replicated, std::string{world::Layer::kComponentName})) {
            description_.replicated.emplace_back(world::Layer::kComponentName);
        }
    }
    /// The document the description names `name`; refused (`unreadable_file`)
    /// for a name it does not use.
    [[nodiscard]] result::Result<std::string_view> document(std::string_view name) const;
    /// The scene the description names `name` (a `scene` line), its text;
    /// refused (`unreadable_file`) for a name it does not use.
    [[nodiscard]] result::Result<std::string_view> scene(std::string_view name) const;
    /// That scene read: given away as it was read with the files the first time,
    /// since a large one takes long to read and much room to keep, and read again
    /// from its text after that. From any thread.
    [[nodiscard]] result::Result<scene::Scene> takeScene(std::string_view name) const;
    /// That scene's resource identity: the resource read from content, or
    /// in development the identity its sidecar gives, if it has one.
    [[nodiscard]] std::optional<base::Bits128> sceneIdentity(std::string_view name) const;
    /// The scene of resource identity `scene` that an instance names,
    /// its text: one of the scenes the game's scenes instance, however far
    /// down, all read when the files were. Refused (`unreadable_file`) for
    /// any other.
    [[nodiscard]] result::Result<std::string_view> sceneById(base::Bits128 scene) const;
    /// Every text document the description names, by its resource, in the
    /// order of its lines: in development the identity its sidecar gives,
    /// which must name `rawframe.text`, and from content the one the record
    /// names. Only the identities are read here; a client reads the
    /// resources, and a dedicated server never does.
    [[nodiscard]] const std::vector<GameText>& texts() const noexcept {
        return texts_;
    }
    /// Every texture the description names, by its resource, in the order
    /// of its lines: in development the identity its sidecar gives, which
    /// must name `rawframe.texture`, and from content the one the record
    /// names. Only the identities are read here; a client reads the
    /// resources, and a dedicated server never does.
    [[nodiscard]] const std::vector<GameTextureResource>& textures() const noexcept {
        return textures_;
    }
    /// Every tilemap the description names, in the order of its lines: in
    /// development the identity its sidecar gives, which must name
    /// `rawframe.tilemap`, and from content the one the record names; each
    /// read and checked where meshes are, so the server's bodies and the
    /// client's tiles are one map.
    [[nodiscard]] const std::vector<GameTilemapResource>& tilemaps() const noexcept {
        return tilemaps_;
    }
    /// Every sequence the description names, read, in the order of its
    /// lines.
    [[nodiscard]] const std::vector<GameSequenceResource>& sequences() const noexcept {
        return sequences_;
    }
    /// Every visual effect the description names, read, in the order of its
    /// lines.
    [[nodiscard]] const std::vector<GameVfxResource>& vfx() const noexcept {
        return vfx_;
    }
    /// Every cover the description names, read, in the order of its lines.
    [[nodiscard]] const std::vector<GameCoverResource>& covers() const noexcept {
        return covers_;
    }
    /// Every stand the description names, in the order of its lines.
    [[nodiscard]] const std::vector<GameStandResource>& stands() const noexcept {
        return stands_;
    }
    /// Every volume the description names, in the order of its lines.
    [[nodiscard]] const std::vector<GameVolumeResource>& volumes() const noexcept {
        return volumes_;
    }
    /// Every sound analysis the description names, in the order of its
    /// lines: in development the subasset `analysis/sound` the sound's
    /// sidecar maps, which must name `rawframe.audio`, and from content the
    /// one the record names; each read where meshes are, so the server and
    /// every client count the same beats.
    [[nodiscard]] const std::vector<GameAnalysisResource>& analyses() const noexcept {
        return analyses_;
    }
    /// Every scatter the description names, placed, in the order of its
    /// lines.
    [[nodiscard]] const std::vector<GameScatterResource>& scatters() const noexcept {
        return scatters_;
    }
    /// Every font the description names, by its resource, in the order of
    /// its lines: in development the identity its sidecar gives, which must
    /// name `rawframe.font`, and from content the one the record names. Only
    /// the identities are read here; a client reads the resources, and a
    /// dedicated server never does.
    [[nodiscard]] const std::vector<GameFontResource>& fonts() const noexcept {
        return fonts_;
    }
    /// Every material the description names, by its resource, in the order
    /// of its lines: in development the identity its sidecar gives, which
    /// must name `rawframe.material`, and from content the one the record
    /// names. Only the identities are read here; a client reads the
    /// resources, and a dedicated server never does.
    [[nodiscard]] const std::vector<GameMaterialResource>& materials() const noexcept {
        return materials_;
    }
    /// Every mesh the description names, decoded, by the identity its line
    /// gives it, in the order of its lines; for a game read with
    /// `MeshReading::Solid` what is solid of each, and no mesh.
    [[nodiscard]] const std::vector<physics3d::BodyMesh>& meshes() const noexcept {
        return meshes_;
    }
    /// The resource each is read from, at the revision it was.
    [[nodiscard]] const std::vector<content::PinnedResourceRef>& meshResources() const noexcept {
        return meshResources_;
    }
    /// Whether they can be read again as they were: not from content that
    /// may change meanwhile (`GameContent::followed`).
    [[nodiscard]] bool meshesReadable() const noexcept {
        return meshesReadable_;
    }
    /// Lets go of the triangles of those that are no ground, once what draws
    /// them has them; what is solid of them stays, and so do all that are not
    /// `meshesReadable`.
    void letMeshesGo() noexcept;
    /// Reads again those let go of, for a scene opened anew.
    [[nodiscard]] result::Status readMeshesAgain(content::ContentStore& store, const execution::Helpers& helpers);
    /// What is solid in each stand that has any of it, as the physics takes
    /// it, by the identity the stand's line gives it, in the order of the lines.
    [[nodiscard]] const std::vector<physics3d::BodyStand>& bodyStands() const noexcept {
        return bodyStands_;
    }
    /// The graph of the animator whose line names `path`, its text;
    /// refused (`unreadable_file`) for a path no animator line names.
    [[nodiscard]] result::Result<std::string_view> animatorGraph(std::string_view path) const;
    /// The clip, mask, or skeleton of resource identity `id` that the
    /// game's graphs name, or their clips do, its text, or a clip's cooked form;
    /// refused (`unreadable_file`) for any other.
    [[nodiscard]] result::Result<std::string_view> animationDocument(base::Bits128 id) const;
    /// Where that document was read from; empty for a cooked game's, and for one
    /// it has not.
    [[nodiscard]] std::string_view animationPath(base::Bits128 id) const noexcept;
    /// The scenes the Composition's mods contribute, once the game has taken
    /// them under its policy: in the record's mod order,
    /// each mod's in the order of its lines. None for a game not read from a
    /// Composition, whose required points its own scenes must fill.
    [[nodiscard]] const std::vector<GameModScene>& modScenes() const noexcept {
        return modScenes_;
    }
    /// The claims of taken mods that the game's `prefer` lines set aside.
    [[nodiscard]] const std::vector<SetAsideClaim>& setAside() const noexcept {
        return setAside_;
    }
    /// The Builds of the taken mods, as the Composition names them: in
    /// subject order, each subject once.
    [[nodiscard]] const std::vector<content::BuildReference>& modBuilds() const noexcept {
        return modBuilds_;
    }
    /// The programs of the taken mods that handle events, in the record's
    /// mod order.
    [[nodiscard]] const std::vector<GameModProgram>& modPrograms() const noexcept {
        return modPrograms_;
    }
    /// Compiles a mod's program with the engine's library, as untrusted code
    /// is compiled: from its own sources alone, never the game's.
    [[nodiscard]] static result::Result<std::shared_ptr<const kest::Program>> compileMod(
        const GameModProgram& program, const kest::CompileSettings& settings = {}, std::string* report = nullptr);
    /// Compiles the program the description names `name`. One whose files cannot
    /// change, as they can in a directory, is compiled once and shared, by those
    /// who ask with the same settings; `report` is empty then. From any thread.
    [[nodiscard]] result::Result<std::shared_ptr<const kest::Program>>
    compile(std::string_view name, const kest::CompileSettings& settings = {}, std::string* report = nullptr) const;
    /// The same, and nobody else gets it: for a machine that is debugged, whose
    /// breakpoints are written into its program where no other stands on it.
    [[nodiscard]] result::Result<std::shared_ptr<const kest::Program>> compileAlone(
        std::string_view name, const kest::CompileSettings& settings = {}, std::string* report = nullptr) const;
    /// Everything the game is, as one digest: the description, each
    /// document, each scene, each scene instanced, each mesh, each
    /// animation document, each text document's identity, and each Kest
    /// file, as they were read.
    [[nodiscard]] const base::Sha256Digest& digest() const noexcept {
        return digest_;
    }
#if RAWFRAME_FILE_SYSTEM
    /// The directory the game is read from in development, whose files a
    /// reload watches; none for a game from content.
    [[nodiscard]] const std::optional<std::filesystem::path>& directory() const noexcept {
        return directory_;
    }
#endif

private:
    /// How a game's files are read in development, from a directory or
    /// from memory (game_files.cpp).
    struct Reader;
    [[nodiscard]] static result::Result<GameFiles> fromReader(std::string_view description,
                                                              const Reader& reader,
                                                              game_content::GameContent* content,
                                                              MeshReading reading,
                                                              const execution::Helpers& helpers,
                                                              std::vector<result::Error>* more);
    struct Named {
        std::string name;
        std::string text;
        /// A scene's or an animation document's resource identity, when known.
        std::optional<base::Bits128> identity;
    };
    /// A program the description names: its entry among the files of one
    /// of `sources_`.
    struct Program {
        std::string name;
        std::string entry;
        std::size_t sources = 0;
    };

    /// What was made of the files once and is asked for again (game_files.cpp).
    struct Made;

    /// Reads every scene the game's scenes instance, however far down,
    /// with `read`, and the game's scenes themselves.
    result::Status readInstanced(const std::function<result::Result<std::string>(base::Bits128)>& read);
    /// Reads and decodes the description's meshes, the resources
    /// `resources` names in the order of its lines, from `content`.
    result::Status readMeshes(game_content::GameContent* content,
                              const std::vector<base::Bits128>& resources,
                              const execution::Helpers& helpers,
                              MeshReading reading);
    /// Reads and parses each of `tilemaps_` from `content`.
    result::Status readTilemaps(game_content::GameContent* content);
    /// Reads each of `analyses_` from `content`.
    result::Status readAnalyses(game_content::GameContent* content);
    /// Reads every clip and mask the animators' graphs name, every skeleton
    /// those clips name, and each animator's subset mask, each once, with
    /// `read`, which is asked for a document of a kind by its identity and names
    /// it by its path where it has one. `cooked` says that a clip comes in its cooked
    /// form, which one of a source is brought to.
    result::Status
    readAnimations(const std::function<result::Result<Named>(base::Bits128, animation::DocumentKind)>& read,
                   bool cooked);
    /// Takes the mods of the Composition `content` is, if it is one, under
    /// the game's policy, and reads the scenes they contribute; with none,
    /// checks that the game fills its own required points.
    result::Status readMods(game_content::GameContent* content);
    /// Takes what is solid out of each stand read.
    result::Status readBodyStands();
    /// The digest of what has been read, set last, and the indexes of names.
    void seal();

    bool named_ = false;
    std::string text_;
    GameDescription description_;
    std::vector<Named> documents_;
    std::vector<Named> scenes_;
    NameIndex documentsByName_;
    NameIndex scenesByName_;
    /// Every scene an instance names, by identity, in identity order.
    std::vector<std::pair<base::Bits128, std::string>> instanced_;
    std::vector<Program> programs_;
    /// The components the entities of all those scenes hold, each once.
    std::vector<std::string> heldComponents_;
    std::shared_ptr<Made> made_;
    std::vector<GameMaterialResource> materials_;
    std::vector<physics3d::BodyMesh> meshes_;
    std::vector<GameText> texts_;
    std::vector<GameTextureResource> textures_;
    std::vector<GameTilemapResource> tilemaps_;
    std::vector<GameScatterResource> scatters_;
    std::vector<GameSequenceResource> sequences_;
    std::vector<GameVfxResource> vfx_;
    std::vector<GameCoverResource> covers_;
    std::vector<GameStandResource> stands_;
    std::vector<physics3d::BodyStand> bodyStands_;
    std::vector<GameVolumeResource> volumes_;
    std::vector<GameAnalysisResource> analyses_;
    std::vector<GameFontResource> fonts_;
    std::vector<content::BuildReference> modBuilds_;
    std::vector<SetAsideClaim> setAside_;
    std::vector<GameModScene> modScenes_;
    std::vector<GameModProgram> modPrograms_;
    /// The digest of each mesh's cooked bytes, in the same order.
    std::vector<content::PinnedResourceRef> meshResources_;
    bool meshesReadable_ = false;
    /// The digest of each tilemap's cooked bytes, where they were read.
    std::vector<base::Sha256Digest> tilemapDigests_;
    /// The same of each analysis.
    std::vector<base::Sha256Digest> analysisDigests_;
    /// Each animator's graph, in the order of its lines.
    std::vector<Named> graphs_;
    /// Every clip, mask, and skeleton below them, by identity, in identity
    /// order.
    std::vector<Named> animations_;
    /// The one of `animations_` of identity `id`, or null.
    [[nodiscard]] const Named* animationOf(base::Bits128 id) const noexcept;
    /// Each set of Kest files a program compiles from: one read from a
    /// directory, or one for each Kest sources resource named.
    std::vector<std::vector<kest::SourceFile>> sources_;
    base::Sha256Digest digest_{};
#if RAWFRAME_FILE_SYSTEM
    std::optional<std::filesystem::path> directory_;
#endif
};

/// The Runtime's game files: `named()` when the configuration names a game.
inline constexpr composition::Capability<GameFiles> kGameFiles{"rawframe.world_kest.game_files"};

} // namespace rawframe::world_kest
