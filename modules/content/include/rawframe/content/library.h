#pragma once

// A library: the Builds one machine holds.
// Each Build's manifest and signature are under `builds/<root>/`, named by
// its root hash's 64 hexadecimal digits; the blobs of every Build are in one
// content-addressed store, `sha256/<2>/<62>`, so a blob two Builds share is
// held once and an update fetches only what the store lacks; and the key set
// pinned for each publisher is `keys/<publisher>.keys`. An installed library
// (rawframe.install) also keeps the Compositions it has installed under
// `compositions/`, names the active one and those retained for rollback in
// `installed`, and writes under `staging/` before it publishes. This module
// reads the layout and names its paths; nothing else spells them.

#include "rawframe/base/platform.h"
#include "rawframe/base/sha256.h"
#include "rawframe/content/build_manifest.h"
#include "rawframe/content/identity.h"
#include "rawframe/content/source.h"
#include "rawframe/result/result.h"
#include "rawframe/signature/signature.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include <filesystem>
#endif

namespace rawframe::content {

/// A Build's own files, in a library's `builds/<root>/` or a packed Build's
/// directory.
inline constexpr std::string_view kBuildManifestName = "build.manifest";
inline constexpr std::string_view kBuildSignatureName = "build.manifest.sig";

/// `builds/` and the root's 64 hexadecimal digits.
[[nodiscard]] std::string buildDirectoryOf(const base::Sha256Digest& root);
/// `sha256/`, the blob digest's first two hexadecimal digits, `/`, and the
/// other 62.
[[nodiscard]] std::string blobPathOf(const ContentDigest& blob);
/// `keys/<publisher>.keys`.
[[nodiscard]] std::string keysPathOf(std::string_view publisher);
/// `compositions/` and the CompositionId's 64 hexadecimal digits.
[[nodiscard]] std::string compositionPathOf(const base::Sha256Digest& composition);
/// The records a mirror serves: `releases/` and a Release's
/// 64 hexadecimal digits, and `channels/<publisher>/<name>/<channel>`, a
/// subject's channel pointer. Each signature is beside its record, under
/// the same name with `.sig`; a library keeps the sequence of the pointer
/// it last followed under the pointer's name with `.sequence`.
[[nodiscard]] std::string releasePathOf(const base::Sha256Digest& release);
[[nodiscard]] std::string channelPathOf(std::string_view subject, std::string_view channel);
/// Beside a channel's own pointer: the one to the newest game that the engine of
/// version `engine` built, and the one to the newest engine's game.
[[nodiscard]] std::string
enginePointerPathOf(std::string_view subject, std::string_view channel, std::string_view engine);
[[nodiscard]] std::string newestPointerPathOf(std::string_view subject, std::string_view channel);
inline constexpr std::string_view kSignatureSuffix = ".sig";
inline constexpr std::string_view kSequenceSuffix = ".sequence";
/// The installed pointer, and where an update stages what it writes.
inline constexpr std::string_view kInstalledName = "installed";
inline constexpr std::string_view kStagingName = "staging";

/// What the installed pointer says: the Composition the
/// library has active, if any, and those retained for rollback, newest
/// first. A launcher writes it; a Runtime reads from it which Composition
/// it plays.
struct Installed {
    std::optional<base::Sha256Digest> active;
    std::vector<base::Sha256Digest> retained;
};

/// The pointer's ceiling.
inline constexpr std::uint64_t kMaximumInstalled = std::uint64_t{64} << 10U;

/// The pointer's canonical record, `{schema: 1, active?, retained}`, each
/// Composition by its `sha256:` digest.
[[nodiscard]] result::Result<std::string> writeInstalled(const Installed& installed);
/// Reads one; refused (`ManifestInvalid`) out of that form.
[[nodiscard]] result::Result<Installed> readInstalled(std::string_view text);

class Library {
public:
#if RAWFRAME_FILE_SYSTEM
    /// The library at `root`, which must be a directory
    /// (`SourceUnavailable`), read as a directory source reads: no link
    /// followed, no other filesystem entered.
    [[nodiscard]] static result::Result<Library> directory(const std::filesystem::path& root);
#endif

    /// A library's files held in memory by their paths within it, as a web
    /// client holds what it fetched. Refuses (`InvalidLocator`) a path
    /// `validLocator` does not accept.
    [[nodiscard]] static result::Result<Library>
    memory(std::vector<std::pair<std::string, std::vector<std::byte>>> files);

    /// The key set pinned for `publisher`, at most 16 KiB; refused as its
    /// read or `readPublisherKeySet` refuses. Blocks.
    [[nodiscard]] result::Result<signature::PublisherKeySet> keys(std::string_view publisher) const;

    /// The manifest of the Build of root hash `root`, read as
    /// `readBuildManifest` reads one against `publisher`; refused
    /// (`SourceUnavailable`) when the library holds none. Blocks.
    [[nodiscard]] result::Result<BuildManifest> manifest(const base::Sha256Digest& root,
                                                         const signature::PublisherKeySet& publisher) const;

    /// The Build of root hash `root`, verified against `publisher` as
    /// `ContentSource::build` verifies one, its blobs read from the store.
    /// Blocks.
    [[nodiscard]] result::Result<BuildContent> build(const base::Sha256Digest& root,
                                                     const signature::PublisherKeySet& publisher) const;

    /// What heal finds: every blob of `manifest`'s Build that the
    /// store lacks or that does not verify as the order verifies it,
    /// once each, in the manifest's order; none when every resource reads.
    /// A Build whose chunks all verify but do not make a resource is the
    /// publisher's fault, not the store's, and is refused (`DigestMismatch`).
    /// Blocks, and reads every blob.
    [[nodiscard]] result::Result<std::vector<ContentDigest>> damaged(const BuildManifest& manifest) const;

    /// The record of the Composition the library has active: its
    /// installed pointer read, and the record it names under
    /// `compositions/`, which must be the Composition the pointer names
    /// (`DigestMismatch`). Refused (`SourceUnavailable`) where the library
    /// has no pointer, or none active. Blocks.
    [[nodiscard]] result::Result<std::string> activeComposition() const;

private:
    explicit Library(std::shared_ptr<const ContentSource::Implementation> files) noexcept : files_(std::move(files)) {
    }
    std::shared_ptr<const ContentSource::Implementation> files_;
};

} // namespace rawframe::content
