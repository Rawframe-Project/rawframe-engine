#pragma once

// A game description cooked: its text, the documents it names
// beside it (actions, mixer, sounds), each Kest program it names as a file
// of the game's Kest sources resource, and each scene, mesh,
// animator's graph, text document, texture, material,
// and font it names as a resource, all in one record. A process
// reads the game from it and opens no path: every name the text uses is
// answered from the record.
//
// The record is canonical:
//
//   {"animators": [{"graph", "path"}], "files": [{"path", "text"}], "fonts": [{"font", "path"}],
//    "formatVersion": 8, "kind": "game.description", "materials": [{"material", "path"}],
//    "meshes": [{"mesh", "path"}],
//    "programs": [{"entry", "path", "sources"}], "scenes": [{"path", "scene"}], "text",
//    "texts": [{"document", "path"}], "textures": [{"path", "texture"}]}
//
// `path` is as the description writes it; `sources` is the Kest sources
// resource, `scene` the scene resource, `mesh` the mesh resource, and
// `graph` the animation graph resource, `document` the string table or
// translation resource, `texture` the texture resource, `material` the
// material resource, `font` the font resource, as 32 hex digits, and `entry`
// the program's path among its files. Animators, files, fonts, materials,
// meshes, programs, scenes, texts, and textures are each in path order, each
// path once.
//
// Where a game has any, the record also holds "analyses" [{"analysis",
// "path"}], "scatters" [{"path", "placed"}], "sequences" [{"path",
// "sequence"}], and "tilemaps" [{"path", "tilemap"}], in path order the
// same: `analysis` is the sound analysis resource, `placed` a scatter's
// placements, `sequence` the sequence resource, and `tilemap` the tilemap
// resource.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_kest {

/// The resource type of a cooked game description, and its one
/// representation.
inline constexpr base::Bits128 kCookedGameType = base::parseBits128Hex("94011cff710065644e0f466b35941608").value;
inline constexpr std::string_view kCookedGameRepresentation = "rawframe.game.description";
/// The most of each kind one names: a streamed world names its chunks'
/// meshes by the thousand.
inline constexpr std::size_t kMaximumCookedGameNames = 16 * 1024;

/// A document the description names, by the name it uses.
struct CookedGameFile {
    std::string path;
    std::string text;
};

/// A program the description names: which Kest sources hold it, and where
/// among them.
struct CookedGameProgram {
    std::string path;
    base::Bits128 sources{};
    std::string entry;
};

/// A scene the description names, by the resource it is.
struct CookedGameScene {
    std::string path;
    base::Bits128 scene{};
};

/// A mesh the description names, by the resource it is.
struct CookedGameMesh {
    std::string path;
    base::Bits128 mesh{};
};

/// A material the description names, by the resource it is.
struct CookedGameMaterial {
    std::string path;
    base::Bits128 material{};
};

/// An animator's graph, by the resource it is.
struct CookedGameAnimator {
    std::string path;
    base::Bits128 graph{};
};

/// A string table or translation, by the resource it is.
struct CookedGameText {
    std::string path;
    base::Bits128 document{};
};

/// A texture the description names, by the resource it is.
struct CookedGameTexture {
    std::string path;
    base::Bits128 texture{};
};

/// A tilemap the description names, by the resource it is.
struct CookedGameTilemap {
    std::string path;
    base::Bits128 tilemap{};
};

/// A scatter the description names, by the resource its placements
/// are.
struct CookedGameScatter {
    std::string path;
    base::Bits128 placed{};
};

/// A sequence the description names, by the resource it is.
struct CookedGameSequence {
    std::string path;
    base::Bits128 sequence{};
};

/// A visual effect the description names, by the resource it is.
struct CookedGameVfx {
    std::string path;
    base::Bits128 vfx{};
};

/// A cover the description names, by the resource it is.
struct CookedGameCover {
    std::string path;
    base::Bits128 cover{};
};

/// A stand the description names, by the resource it is.
struct CookedGameStand {
    std::string path;
    base::Bits128 stand{};
};

/// A volume the description names, by the resource it is.
struct CookedGameVolume {
    std::string path;
    base::Bits128 volume{};
};

/// A sound's analysis the description names, by its sound's path and the
/// resource the analysis is.
struct CookedGameAnalysis {
    std::string path;
    base::Bits128 analysis{};
};

/// A font the description names, by the resource it is.
struct CookedGameFont {
    std::string path;
    base::Bits128 font{};
};

struct CookedGame {
    std::string text;
    std::vector<CookedGameFile> files;
    std::vector<CookedGameProgram> programs;
    std::vector<CookedGameScene> scenes;
    std::vector<CookedGameMesh> meshes;
    std::vector<CookedGameAnimator> animators;
    std::vector<CookedGameText> texts;
    std::vector<CookedGameTexture> textures;
    std::vector<CookedGameMaterial> materials;
    std::vector<CookedGameFont> fonts;
    /// Written only where there are any, so a game without one keeps the
    /// bytes it had.
    std::vector<CookedGameTilemap> tilemaps;
    /// The same of scatters.
    std::vector<CookedGameScatter> scatters;
    /// The same of sequences.
    std::vector<CookedGameSequence> sequences;
    /// The same of visual effects.
    std::vector<CookedGameVfx> vfx;
    /// The same of covers.
    std::vector<CookedGameCover> covers;
    /// The same of stands.
    std::vector<CookedGameStand> stands;
    /// The same of volumes.
    std::vector<CookedGameVolume> volumes;
    /// The same of analyses.
    std::vector<CookedGameAnalysis> analyses;

    // Each lookup below searches by halves: it reads a list in path order,
    // as `readCookedGame` gives it. In a game still being made, whose lists
    // `writeCookedGame` puts in order, it may miss what is there.

    /// The document the description names `path`, or none.
    [[nodiscard]] const CookedGameFile* file(std::string_view path) const noexcept;
    /// The program it names `path`, or none.
    [[nodiscard]] const CookedGameProgram* program(std::string_view path) const noexcept;
    /// The scene it names `path`, or none.
    [[nodiscard]] const CookedGameScene* scene(std::string_view path) const noexcept;
    /// The mesh it names `path`, or none.
    [[nodiscard]] const CookedGameMesh* mesh(std::string_view path) const noexcept;
    /// The text document it names `path`, or none.
    [[nodiscard]] const CookedGameText* textDocument(std::string_view path) const noexcept;
    /// The material it names `path`, or none.
    [[nodiscard]] const CookedGameMaterial* material(std::string_view path) const noexcept;
    /// The texture it names `path`, or none.
    [[nodiscard]] const CookedGameTexture* texture(std::string_view path) const noexcept;
    /// The font it names `path`, or none.
    [[nodiscard]] const CookedGameFont* font(std::string_view path) const noexcept;
    /// The tilemap it names `path`, or none.
    [[nodiscard]] const CookedGameTilemap* tilemap(std::string_view path) const noexcept;
    /// The scatter it names `path`, or none.
    [[nodiscard]] const CookedGameScatter* scatter(std::string_view path) const noexcept;
    /// The sequence it names `path`, or none.
    [[nodiscard]] const CookedGameSequence* sequence(std::string_view path) const noexcept;
    /// The visual effect it names `path`, or none.
    [[nodiscard]] const CookedGameVfx* vfxNamed(std::string_view path) const noexcept;
    /// The cover it names `path`, or none.
    [[nodiscard]] const CookedGameCover* cover(std::string_view path) const noexcept;
    /// The stand it names `path`, or none.
    [[nodiscard]] const CookedGameStand* stand(std::string_view path) const noexcept;
    /// The volume it names `path`, or none.
    [[nodiscard]] const CookedGameVolume* volume(std::string_view path) const noexcept;
    /// The analysis of the sound it names `path`, or none.
    [[nodiscard]] const CookedGameAnalysis* analysis(std::string_view path) const noexcept;
    /// The animator graph it names `path`, or none.
    [[nodiscard]] const CookedGameAnimator* animator(std::string_view path) const noexcept;
};

/// The record's bytes, its lists each put in path order; refused
/// (`cooked_game_invalid`) for a path empty or named twice, a program with
/// no entry or no sources, a scene, mesh, graph, text, or texture of no resource, or more
/// than kMaximumCookedGameNames of any.
[[nodiscard]] result::Result<std::string> writeCookedGame(const CookedGame& game);
/// Refuses (`cooked_game_invalid`) anything `writeCookedGame` would not have
/// written byte for byte.
[[nodiscard]] result::Result<CookedGame> readCookedGame(std::string_view bytes);

} // namespace rawframe::world_kest
