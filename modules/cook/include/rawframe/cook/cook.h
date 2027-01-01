#pragma once

// Cooking: authored sources, each identified by its `.rfmeta`
// sidecar, turned by registered importers into immutable content-addressed
// artifacts, a content manifest naming them, and a receipt that
// proves the cook. Import tooling only: nothing here enters a client or a
// server.

#include "rawframe/audio/sounds.h"
#include "rawframe/base/sha256.h"
#include "rawframe/content/identity.h"
#include "rawframe/content/sidecar.h"
#include "rawframe/document/json.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::cook {

/// A subasset an importer finds in a source and cooks:
/// its key, which the source's sidecar maps to the resource it becomes.
struct Subasset {
    std::string key;
    content::ResourceTypeId type;
    content::RepresentationId representation;
    std::vector<std::byte> bytes;

    friend bool operator==(const Subasset&, const Subasset&) = default;
};

/// What an importer makes of one source: the source's own resource, its
/// subassets in key order, and what it reports of the cook, written into
/// the receipt beside the source: counts by name, as the variant
/// report, in the importer's order.
struct Artifact {
    content::ResourceTypeId type;
    content::RepresentationId representation;
    std::vector<std::byte> bytes;
    std::vector<Subasset> subassets;
    std::vector<std::pair<std::string, std::int64_t>> report;

    friend bool operator==(const Artifact&, const Artifact&) = default;
};

/// What one cook reads besides its source: other files under the sources,
/// named relative to the source's directory, and the files a directory
/// holds. Every read is recorded with a digest of what it saw; a cached
/// artifact is reused only while every read would see the same again
/// (the key is every input, and these are inputs the importer
/// found). Nothing outside the sources is read, and a read is the same bytes
/// every time it is asked, so the two cooks of one source see one input.
class Reads {
public:
    /// One read as recorded: a file's path, or a directory's with the
    /// suffix it was listed for, relative to the sources, and the digest of
    /// the bytes or the listing. Or a resource asked for that no source is.
    struct Read {
        std::string path;
        /// Empty for a file; for a listing, the suffix listed.
        std::string suffix;
        bool listing = false;
        base::Sha256Digest digest{};
        /// With no path and no digest; none for a file and a listing.
        std::optional<content::ResourceId> lacking;
    };

    /// `sources` is canonical; `directory` is the source's, relative to it;
    /// `subassets` is the source's sidecar's map; `target` the cook's target
    /// profile; `resources` every source under `sources` by the resource it is,
    /// which outlives this.
    using Resources = std::map<content::ResourceId, std::string>;
    Reads(std::filesystem::path sources,
          std::filesystem::path directory,
          std::map<std::string, content::ResourceId, std::less<>> subassets = {},
          std::string target = "any",
          const Resources* resources = nullptr);

    /// The target profile the cook is for (`CookRequest::target`), which an
    /// importer whose output differs by device chooses its form by: a
    /// texture's block compression. It is in every cook key.
    [[nodiscard]] std::string_view target() const noexcept {
        return target_;
    }

    /// The bytes of the file at `path`, relative to the source's directory.
    /// Refused (`BadRead`) when it is absolute, lies outside the sources, or
    /// cannot be read.
    [[nodiscard]] result::Result<std::span<const std::byte>> file(std::string_view path);
    /// The bytes of the source that is resource `id`, wherever it lies; none
    /// where no source is, as the one of another game a mod is for, which is
    /// recorded too: the day there is one, the artifact is cooked again. Its
    /// sidecar is read with it, so that a cook sees the resource become another
    /// file.
    [[nodiscard]] result::Result<std::optional<std::span<const std::byte>>> source(content::ResourceId id);
    /// Every regular file under the directory at `path`, at any depth, whose
    /// name ends in `suffix`: paths relative to that directory, with `/`,
    /// sorted. Refused as `file` is.
    [[nodiscard]] result::Result<std::vector<std::string>> files(std::string_view path, std::string_view suffix);

    /// The resource the sidecar maps the subasset `key` to, so what an
    /// importer cooks can name another of the source's subassets. Refused
    /// (`UnmappedSubasset`, naming the key) when it maps it to none: an
    /// identity is given by whoever authors the sidecar, never by a cook.
    [[nodiscard]] result::Result<content::ResourceId> subasset(std::string_view key);

    /// Makes `subasset` give a key the sidecar does not map a new identity
    /// from `fresh`, rather than refuse it: what `mapSubassets` cooks with.
    void assignWith(std::function<content::ResourceId()> fresh);
    /// The keys given identities so, and the identities.
    [[nodiscard]] const std::map<std::string, content::ResourceId, std::less<>>& assigned() const noexcept {
        return assigned_;
    }

    /// Keeps what a compiler the importer ran said of the source, its first
    /// 64 KiB: a failure's error holds one line of it.
    void say(std::string_view text);
    [[nodiscard]] const std::string& said() const noexcept {
        return said_;
    }

    /// Every read so far, in path order.
    [[nodiscard]] std::vector<Read> reads() const;

    /// The digest of a listing: each name and a line feed, in order.
    [[nodiscard]] static base::Sha256Digest digestOfListing(std::span<const std::string> names);

private:
    [[nodiscard]] result::Result<std::filesystem::path> resolve(std::string_view path) const;
    [[nodiscard]] result::Result<std::span<const std::byte>> within(const std::string& key);

    std::filesystem::path sources_;
    std::filesystem::path directory_;
    std::map<std::string, std::vector<std::byte>> files_;
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> listings_;
    std::set<content::ResourceId> lacking_;
    std::map<std::string, content::ResourceId, std::less<>> subassets_;
    std::function<content::ResourceId()> fresh_;
    std::map<std::string, content::ResourceId, std::less<>> assigned_;
    std::string target_;
    const Resources* resources_ = nullptr;
    std::string said_;
};

/// A setting an importer takes at the top of a sidecar's `settings`, as an
/// editor shows it: its name, its kind, what it is when omitted (as
/// text: `true`, `srgb`, `0`), and, for a text, the values it may be. A
/// setting at its fallback is omitted from the sidecar: the importer
/// refuses it written out.
struct SettingField {
    enum class Kind : std::uint8_t {
        Truth,
        Text,
        Integer
    };
    std::string_view name;
    Kind kind = Kind::Truth;
    std::string_view fallback;
    std::span<const std::string_view> choices;
};

/// One registered importer: who it is, what settings it takes, and how it
/// cooks. Selection is by the sidecar's `importer`, never by extension.
struct Importer {
    std::string_view identity;
    /// The settings an editor offers; none for an importer that
    /// takes none, and a setting not here (a texture's environment) is
    /// kept as the sidecar has it.
    std::span<const SettingField> fields;
    /// The settings in the one form that enters the cook key, defaults
    /// written out; refused when they are not this importer's.
    result::Result<std::string> (*normalize)(const document::Value* settings) = nullptr;
    /// Cooks the source's bytes under normalized settings, reading anything
    /// else it needs through `reads`. Must give the same bytes for the same
    /// inputs: every cook is done twice and compared. It may hold what it
    /// runs besides this tool. Several sources may be cooked by it at once.
    std::function<result::Result<Artifact>(std::span<const std::byte> source, std::string_view settings, Reads& reads)>
        cook;
    /// A digest of all this importer is made of: its own code, all it links,
    /// and the compiler and its options. The build works it out
    /// (cmake/importer_digests.cmake), and in the key it stands for the tool,
    /// so any tool with the same importer reuses what it made. Empty: the
    /// tool's own digest stands there.
    std::string_view madeOf;
    /// The digest of the tools the importer runs besides this one, in its
    /// key; nought for none.
    base::Sha256Digest tools{};
    /// Takes a source seconds: a picture to compress, a program to compile, the
    /// walls of a room to work out, minutes of music to encode.
    /// Such a source is cooked after every other.
    bool slow = false;
    /// Cooked on the thread that asked for the cook, never beside others: for
    /// one that compiles Kest, whose compiler goes as deep into the stack as
    /// a program nests, where some systems give any other thread a small one.
    bool onCallingThread = false;
};

/// One source a cook is about to cook or reuse: how many were begun before
/// it, how many the sidecars name, and its path under the sources.
struct CookStep {
    std::size_t index = 0;
    std::size_t count = 0;
    std::string_view source;
};

/// The target profiles a cook may be for; another is refused.
inline constexpr std::array<std::string_view, 6> kTargets = {"any", "desktop", "web", "android", "ios", "android-etc2"};

struct CookRequest {
    /// The authored sources, and the sidecars beside them.
    std::filesystem::path sources;
    /// Where the artifacts, manifest, and receipt go; never inside the
    /// sources.
    std::filesystem::path output;
    /// A derived-data cache, reused across cooks; none cooks everything.
    std::optional<std::filesystem::path> cache;
    /// The most bytes the cache is left with: past it, what was used longest
    /// ago goes.
    std::uintmax_t cacheBytes = std::uintmax_t{8} << 30U;
    std::span<const Importer> importers;
    /// The digest of the tool doing the cook: in the receipt, and in the key
    /// of an importer that does not say what it is made of.
    base::Sha256Digest toolchain{};
    /// The target profile the artifacts are for (`kTargets`): `any` and
    /// `desktop` (and `web`, whose browsers are a desktop's for now) cook a
    /// texture to BC7, `android` and `ios` to ASTC 4x4, and `android-etc2`,
    /// for phones without ASTC, to ETC2 with EAC alpha.
    std::string target = "any";
    /// The `variants_per_package`: the most material variants the
    /// artifacts' reports may count together.
    std::int64_t maximumVariants = 4096;
    /// What a client holds of a game's sounds decoded.
    std::int64_t heldSoundBytes = static_cast<std::int64_t>(audio::kHeldSoundBytes);
    /// How many sources are cooked at once. What is published, its order and
    /// what is reported are the same for any number.
    std::size_t atOnce = 1;
    /// Told each source before it is cooked, in order and on the calling
    /// thread, and asked whether to go on: false stops the cook there,
    /// publishing nothing, as a failure would. None cooks every source.
    std::function<bool(const CookStep&)> step;
    /// Told each failure as soon as it is known, on the calling thread, with
    /// what a compiler said of the source.
    std::function<void(const result::Error& failure, std::string_view said)> refused;
    /// Cook each source once and not twice, but the first of each importer:
    /// for daily work. The receipt then says `single_cook`, which no Build is
    /// packed from, unless every artifact was cooked twice before. What was
    /// cooked once is in the cache as such: a cook that asks for two cooks it
    /// once more and compares, and where the two differ cooks it a second
    /// time and goes by its own two (`CookReport::differed`).
    bool once = false;
    /// Cook the slow sources (`Importer::slow`) also when another was refused,
    /// though nothing is published: to have them in the cache for the next.
    bool goesOn = false;
};

struct CookReport {
    std::size_t cooked = 0;
    std::size_t reused = 0;
    /// Of those cooked, how many a cook asked for one had left in the cache
    /// otherwise: this cook's own two were the same, and took its place.
    std::size_t differed = 0;
    /// The material variants the artifacts' reports count.
    std::int64_t variants = 0;
    /// The pictures kept uncompressed for their sides alone that take a
    /// megabyte or more for it, by source, a model's own with its key behind
    /// it: an author learns of it here, cooked now or before.
    struct Uncompressed {
        std::int64_t width = 0;
        std::int64_t height = 0;
    };
    std::map<std::string, Uncompressed, std::less<>> uncompressed;
    /// The games whose sounds, but for those streamed or on demand, take more
    /// decoded than a client holds, by source: how much, and the clips that do,
    /// each by its source, the longest first.
    struct HeldSounds {
        std::int64_t bytes = 0;
        std::vector<std::pair<std::string, std::int64_t>> clips;
    };
    std::map<std::string, HeldSounds, std::less<>> heldSounds;
    /// The games whose sounds play what no source here cooks to, by source: the
    /// resources, which another Package has to bring. Without it no client starts,
    /// or a sound on demand goes unheard.
    std::map<std::string, std::vector<std::string>, std::less<>> soundsElsewhere;
    /// The states of the graphs' machines that a figure sent by a `target` comes to
    /// and never leaves, by source, each by its machine's node and its name.
    std::map<std::string, std::vector<std::string>, std::less<>> deadEnds;
    /// The states and shots that an enum which sends their node has no case for, by
    /// game, each by its graph's path, its node and its name.
    std::map<std::string, std::vector<std::string>, std::less<>> unsaidStates;
    /// Every failure, in source order; any at all publishes nothing.
    std::vector<result::Error> failures;
    /// What a compiler said of a source that failed, whole, by the source
    /// (`Reads::say`): a game's program that does not compile.
    std::map<std::string, std::string, std::less<>> said;
    /// Stopped by its request's `step` before every source was cooked:
    /// nothing published, the last manifest and receipt left as they were.
    bool stopped = false;
    /// How many slow sources were left, as another was refused before them.
    std::size_t left = 0;
};

/// Scans `sources` for sidecars (`<source file>.rfmeta`) in path order,
/// cooks each source with its importer (twice, compared, unless asked for
/// once), the slow ones last
/// and only if no other was refused, or takes its
/// artifact from the cache after verifying it and every read that made it,
/// writes each artifact and subasset to `objects/<digest>` under the output
/// (each subasset under the resource its sidecar maps it to, and refused as
/// `UnmappedSubasset` when it maps it to none), and, only if nothing failed,
/// publishes `content.manifest` and `cook.receipt` there, and then deletes the
/// objects that neither this manifest nor the one before it names and that no
/// cook has written or found there for an hour. Errors are the
/// request's own (an unreadable sources directory, an output inside it);
/// what failed while cooking is in the report, each failure's last `path`
/// its file and one before that the place in it.
[[nodiscard]] result::Result<CookReport> cookSources(const CookRequest& request);

/// What `mapSubassets` did: each sidecar it wrote, by its path under the
/// sources, with the keys it added; and what failed, in sidecar order.
struct MapReport {
    std::vector<std::pair<std::string, std::vector<std::string>>> written;
    std::vector<result::Error> failures;
};

/// Gives each subasset an importer finds in a source, and the source's
/// sidecar does not map, an identity from `fresh`, and writes each sidecar
/// that gained one (identity is given by authoring tooling, never
/// by a cook). A key already mapped keeps its identity, and one the source
/// no longer has stays. A source that does not cook for another reason is a
/// failure, and its sidecar is left as it was. With `only`, a source's
/// path under the sources, that source alone is mapped: an import maps
/// what it brought, not every source again. Errors are the
/// request's own (an unreadable sources directory).
[[nodiscard]] result::Result<MapReport> mapSubassets(const std::filesystem::path& sources,
                                                     std::span<const Importer> importers,
                                                     const std::function<content::ResourceId()>& fresh,
                                                     const std::optional<std::string>& only = std::nullopt);

/// The digest of a file, for a toolchain's identity.
[[nodiscard]] result::Result<base::Sha256Digest> digestOfFile(const std::filesystem::path& path);

} // namespace rawframe::cook
