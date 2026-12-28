#pragma once

// What every command of the authoring tool reads of a game and its scenes:
// files, digests, the component catalog from the game's program, and the
// scenes beside the description by their sidecars' identities.

#include "rawframe/authoring/authored_scene.h"
#include "rawframe/authoring/operations.h"
#include "rawframe/base/bits128.h"
#include "rawframe/document/json.h"
#include "rawframe/result/result.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::world_kest {
class GameFiles;
struct GameDescription;
} // namespace rawframe::world_kest

namespace rawframe::authoring_session {

/// A file's bytes, if it reads.
std::optional<std::string> readFile(const std::filesystem::path& path);

/// A document's generation between processes: `sha256:` and its digest.
std::string digestOf(std::string_view text);

/// The components the game's program declares, each field typed from its
/// layout, an `entity` field a reference.
result::Result<authoring::ComponentCatalog> catalogOf(const world_kest::GameFiles& files);

/// A slot of an outcome: its deltas, or the one error record.
document::Value slotValue(const result::Result<authoring::Committed>& outcome);

/// The assets a game declares by line: each by its kind, its
/// identity as 16 hex digits (what a component's field holds, as an
/// unsigned number), and its name, a file beside the description or a
/// label's table and key, in line order within each kind.
document::Value assetsOf(const world_kest::GameDescription& game);

/// The identity a scene's sidecar gives it, if it has one that reads.
std::optional<base::Bits128> sidecarIdentity(const std::filesystem::path& source);

/// Every scene under the game description's directory, by the identity its
/// sidecar gives it.
std::vector<std::pair<base::Bits128, std::filesystem::path>> scenesBeside(const std::filesystem::path& game);

/// Every file of `extension` (`.styles`, `.ui`) under the game
/// description's directory, in path order.
std::vector<std::filesystem::path> filesBeside(const std::filesystem::path& game, std::string_view extension);

/// A source under a game description's directory as its sidecar names it:
/// its path from that directory, with forward slashes, its
/// importer, and the resource it becomes, as hexadecimal digits.
struct SourceListed {
    std::string path;
    std::string importer;
    std::string id;
};

/// Every source under the game description's directory that has a sidecar
/// that reads, in path order: what the cook cooks, and an asset browser
/// shows.
[[nodiscard]] std::vector<SourceListed> sourcesBeside(const std::filesystem::path& game);

} // namespace rawframe::authoring_session
