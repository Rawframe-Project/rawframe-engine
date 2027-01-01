#include "rawframe/cook/cook.h"

#include "carried.h"
#include "dead_ends.h"
#include "game_sounds.h"
#include "put.h"
#include "rawframe/base/threads.h"
#include "rawframe/content/manifest.h"
#include "rawframe/content/named_path.h"
#include "rawframe/cook/errors.h"
#include "rawframe/document/source_text.h"
#include "rawframe/execution/executor.h"
#include "uncompressed.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>
#include <numeric>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <version>

namespace rawframe::cook {

namespace {

using document::Value;

/// The largest source a cook reads, and the largest artifact it keeps.
constexpr std::uintmax_t kLargestFile = std::uintmax_t{1} << 30U;

result::Error failure(CookError error, std::string_view why, std::string_view where) {
    return result::fail(result::ErrorClass::InvalidArgument, kCookDomain, code(error), why)
        .error()
        .withContext("path", where);
}

std::string hexOf(std::span<const std::byte> bytes) {
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string made;
    for (const std::byte kByte : bytes) {
        made.push_back(kHex[std::to_integer<unsigned>(kByte) >> 4U]);
        made.push_back(kHex[std::to_integer<unsigned>(kByte) & 0xFU]);
    }
    return made;
}

std::string hexOf(base::Bits128 value) {
    std::array<char, base::kBits128HexDigits> digits{};
    base::formatBits128Hex(value, digits);
    return std::string{digits.data(), digits.size()};
}

std::optional<std::vector<std::byte>> readFile(const std::filesystem::path& path) {
    std::error_code error;
    const std::uintmax_t kSize = std::filesystem::file_size(path, error);
    if (error || kSize > kLargestFile) {
        return std::nullopt;
    }
    std::ifstream file{path, std::ios::binary};
    std::vector<std::byte> bytes(static_cast<std::size_t>(kSize));
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file || file.peek() != std::char_traits<char>::eof()) {
        return std::nullopt;
    }
    return bytes;
}

/// A file of the sources: its lines ended the one way whatever the checkout
/// ends them with, so it cooks to the same bytes under the same key.
std::optional<std::vector<std::byte>> readSource(const std::filesystem::path& path) {
    std::optional<std::vector<std::byte>> file = readFile(path);
    if (file.has_value()) {
        document::endLinesWithLineFeeds(*file);
    }
    return file;
}

bool writeText(const std::filesystem::path& path, std::string_view text) {
    return put(path, {std::as_bytes(std::span{text.data(), text.size()})});
}

/// A read as a cache record or a receipt writes it.
Value valueOf(const Reads::Read& read) {
    Value made = Value::object();
    if (read.lacking.has_value()) {
        made.add("lacking", Value::string(hexOf(read.lacking->value)));
        return made;
    }
    made.add("path", Value::string(read.path));
    if (read.listing) {
        made.add("suffix", Value::string(read.suffix));
    }
    made.add("digest", Value::string("sha256:" + hexOf(read.digest)));
    return made;
}

Value valueOf(std::span<const Reads::Read> reads) {
    Value made = Value::array();
    for (const Reads::Read& read : reads) {
        made.push(valueOf(read));
    }
    return made;
}

/// Every read a cache record names, done again, if each sees what it saw:
/// none when one would not, or is not a read at all.
std::optional<std::vector<Reads::Read>>
readAgain(const std::filesystem::path& sources, const Reads::Resources& resources, const Value* reads) {
    if (reads == nullptr || reads->kind() != Value::Kind::Array) {
        return std::nullopt;
    }
    Reads again{sources, {}, {}, "any", &resources};
    for (const Value& read : reads->items()) {
        if (const Value* lacking = read.find("lacking"); lacking != nullptr) {
            const base::Bits128Parse kId = base::parseBits128Hex(lacking->text() != nullptr ? *lacking->text() : "");
            if (!kId.parsed) {
                return std::nullopt;
            }
            const auto kSource = again.source(content::ResourceId{kId.value});
            if (!kSource.has_value() || kSource->has_value()) {
                return std::nullopt;
            }
            continue;
        }
        const Value* path = read.find("path");
        const Value* suffix = read.find("suffix");
        const Value* digest = read.find("digest");
        if (path == nullptr || path->text() == nullptr || digest == nullptr || digest->text() == nullptr ||
            (suffix != nullptr && suffix->text() == nullptr)) {
            return std::nullopt;
        }
        base::Sha256Digest seen{};
        if (suffix != nullptr) {
            const auto kNames = again.files(*path->text(), *suffix->text());
            if (!kNames.has_value()) {
                return std::nullopt;
            }
            seen = Reads::digestOfListing(*kNames);
        } else {
            const auto kBytes = again.file(*path->text());
            if (!kBytes.has_value()) {
                return std::nullopt;
            }
            seen = base::sha256(*kBytes);
        }
        if (*digest->text() != "sha256:" + hexOf(seen)) {
            return std::nullopt;
        }
    }
    return again.reads();
}

/// How often an artifact was cooked, as a cache record and a receipt say it.
constexpr std::string_view kOnce = "single_cook";
constexpr std::string_view kTwice = "double_cook";

/// One source, read and ready to cook.
struct Planned {
    std::string source;
    content::ResourceId id;
    const Importer* importer = nullptr;
    std::string settings;
    std::vector<std::byte> bytes;
    base::Sha256Digest digest{};
    std::map<std::string, content::ResourceId, std::less<>> subassets;
};

/// The C++ library this tool is built with, which the build does not name.
constexpr std::string_view kLibrary =
#define RAWFRAME_TEXT_OF(macro) #macro
#define RAWFRAME_TEXT(macro) RAWFRAME_TEXT_OF(macro)
#if defined(_MSVC_STL_UPDATE)
    "msvc " RAWFRAME_TEXT(_MSVC_STL_UPDATE);
#elif defined(_LIBCPP_VERSION)
    "libc++ " RAWFRAME_TEXT(_LIBCPP_VERSION);
#elif defined(__GLIBCXX__) && defined(__GLIBC__)
    "libstdc++ " RAWFRAME_TEXT(__GLIBCXX__) " glibc " RAWFRAME_TEXT(__GLIBC__) "." RAWFRAME_TEXT(__GLIBC_MINOR__);
#else
    "";
#endif
#undef RAWFRAME_TEXT
#undef RAWFRAME_TEXT_OF

/// The cook key: every input the artifact depends on, and what made it.
base::Sha256Digest keyOf(const CookRequest& request, const Planned& planned) {
    base::Sha256 key;
    const auto kField = [&key](std::string_view text) {
        const auto kLength = static_cast<std::uint32_t>(text.size());
        const std::array<std::byte, 4> kPrefix = {static_cast<std::byte>(kLength >> 24U),
                                                  static_cast<std::byte>(kLength >> 16U),
                                                  static_cast<std::byte>(kLength >> 8U),
                                                  static_cast<std::byte>(kLength)};
        key.update(kPrefix);
        key.update(text);
    };
    kField("rawframe.cook.key.v2");
    kField(planned.importer->madeOf);
    if (planned.importer->madeOf.empty()) {
        key.update(request.toolchain);
    }
    kField(kLibrary);
    kField(planned.importer->identity);
    // What the importer runs besides this tool, where it runs anything.
    if (planned.importer->tools != base::Sha256Digest{}) {
        key.update(planned.importer->tools);
    }
    kField(planned.settings);
    key.update(planned.digest);
    // The subasset map: what the artifacts name each other by.
    for (const auto& [kSubasset, kId] : planned.subassets) {
        kField(kSubasset);
        kField(hexOf(kId.value));
    }
    kField(request.target);
    kField("primary");
    return key.finish();
}

/// A cached object's bytes, if they are there and have `digest`.
std::optional<std::vector<std::byte>> cachedObject(const std::filesystem::path& cache, const Value* digest) {
    const auto kDigest =
        digest != nullptr && digest->text() != nullptr ? content::ContentDigest::parse(*digest->text()) : std::nullopt;
    if (!kDigest.has_value()) {
        return std::nullopt;
    }
    const std::filesystem::path kPath = cache / "objects" / hexOf(kDigest->bytes);
    auto bytes = readFile(kPath);
    if (!bytes.has_value() || !content::sameDigest(content::ContentDigest::of(*bytes), *kDigest)) {
        return std::nullopt;
    }
    markUsed(kPath);
    return bytes;
}

/// What a cache record says an object is, if it says it.
std::optional<std::pair<content::ResourceTypeId, content::RepresentationId>> kindOf(const Value& record) {
    const Value* type = record.find("type");
    const Value* representation = record.find("representation");
    if (type == nullptr || representation == nullptr || type->text() == nullptr || representation->text() == nullptr) {
        return std::nullopt;
    }
    const auto kRepresentation = content::RepresentationId::parse(*representation->text());
    const base::Bits128Parse kType = base::parseBits128Hex(*type->text());
    if (!kRepresentation.has_value() || !kType.parsed) {
        return std::nullopt;
    }
    return std::pair{content::ResourceTypeId{kType.value}, *kRepresentation};
}

/// An importer's report as a cache record or a receipt writes it.
Value valueOf(std::span<const std::pair<std::string, std::int64_t>> report) {
    Value made = Value::object();
    for (const auto& [kName, kCount] : report) {
        made.add(kName, Value::integer(kCount));
    }
    return made;
}

/// A cached artifact, if the cache has one for this key that verifies: the
/// key names a digest, the object under it has that digest, each subasset's
/// too, and every read that made it would read the same now.
struct Cached {
    Artifact artifact;
    std::vector<Reads::Read> reads;
    /// Made by a cook that was asked for one, and never compared.
    bool once = false;
};

std::optional<Cached> fromCache(const std::filesystem::path& sources,
                                const Reads::Resources& resources,
                                const std::filesystem::path& cache,
                                const std::string& key) {
    const auto kRecord = readFile(cache / "keys" / key);
    if (!kRecord.has_value()) {
        return std::nullopt;
    }
    const std::string kText{reinterpret_cast<const char*>(kRecord->data()), kRecord->size()};
    auto parsed = document::parseCanonical(kText);
    if (!parsed.has_value()) {
        return std::nullopt;
    }
    const auto kKind = kindOf(*parsed);
    auto bytes = cachedObject(cache, parsed->find("digest"));
    const Value* subassets = parsed->find("subassets");
    if (!kKind.has_value() || !bytes.has_value() || subassets == nullptr || subassets->kind() != Value::Kind::Array) {
        return std::nullopt;
    }
    Artifact artifact{.type = kKind->first, .representation = kKind->second, .bytes = std::move(*bytes)};
    const Value* report = parsed->find("report");
    if (report == nullptr || report->kind() != Value::Kind::Object) {
        return std::nullopt;
    }
    for (std::size_t at = 0; at < report->names().size(); ++at) {
        const std::optional<std::int64_t> kCount = report->items()[at].integer();
        if (!kCount.has_value()) {
            return std::nullopt;
        }
        artifact.report.emplace_back(report->names()[at], *kCount);
    }
    for (const Value& subasset : subassets->items()) {
        const Value* named = subasset.find("key");
        const auto kSubassetKind = kindOf(subasset);
        auto subassetBytes = cachedObject(cache, subasset.find("digest"));
        if (named == nullptr || named->text() == nullptr || !kSubassetKind.has_value() || !subassetBytes.has_value()) {
            return std::nullopt;
        }
        artifact.subassets.push_back(Subasset{.key = *named->text(),
                                              .type = kSubassetKind->first,
                                              .representation = kSubassetKind->second,
                                              .bytes = std::move(*subassetBytes)});
    }
    auto reads = readAgain(sources, resources, parsed->find("reads"));
    if (!reads.has_value()) {
        return std::nullopt;
    }
    markUsed(cache / "keys" / key);
    const Value* determinism = parsed->find("determinism");
    return Cached{.artifact = std::move(artifact),
                  .reads = std::move(*reads),
                  .once = determinism != nullptr && determinism->text() != nullptr && *determinism->text() == kOnce};
}

void toCache(const std::filesystem::path& cache,
             const std::string& key,
             const Artifact& artifact,
             std::span<const Reads::Read> reads,
             bool once) {
    // A cache is only ever a saving: failing to fill it fails nothing.
    const auto kKept = [&cache](Value& record,
                                content::ResourceTypeId type,
                                const content::RepresentationId& representation,
                                std::span<const std::byte> bytes) {
        const content::ContentDigest kDigest = content::ContentDigest::of(bytes);
        record.add("type", Value::string(hexOf(type.value)));
        record.add("representation", Value::string(std::string{representation.text()}));
        record.add("digest", Value::string(kDigest.text()));
        return put(cache / "objects" / hexOf(kDigest.bytes), {bytes});
    };
    Value record = Value::object();
    bool kept = kKept(record, artifact.type, artifact.representation, artifact.bytes);
    Value subassets = Value::array();
    for (const Subasset& subasset : artifact.subassets) {
        Value made = Value::object();
        made.add("key", Value::string(subasset.key));
        kept = kept && kKept(made, subasset.type, subasset.representation, subasset.bytes);
        subassets.push(std::move(made));
    }
    record.add("subassets", std::move(subassets));
    record.add("report", valueOf(artifact.report));
    record.add("reads", valueOf(reads));
    record.add("determinism", Value::string(std::string{once ? kOnce : kTwice}));
    if (kept) {
        static_cast<void>(writeText(cache / "keys" / key, document::write(record)));
    }
}

/// What a cook keeps in its cache, a folder each.
constexpr std::array<std::string_view, 4> kCacheFolders = {"keys", "objects", "programs", "toolchains"};

/// Deletes what of the cache was used longest ago until it holds `most`
/// bytes. What another cook reads or deletes meanwhile is a miss there, or
/// is gone already here.
void boundCache(const std::filesystem::path& cache, std::uintmax_t most) {
    struct File {
        std::filesystem::file_time_type used;
        std::filesystem::path path;
        std::uintmax_t bytes = 0;
    };
    std::vector<File> files;
    std::uintmax_t held = 0;
    for (const std::string_view kFolder : kCacheFolders) {
        std::error_code ended;
        for (std::filesystem::directory_iterator each{cache / kFolder, ended};
             !ended && each != std::filesystem::directory_iterator{};
             each.increment(ended)) {
            std::error_code untimed;
            std::error_code unsized;
            File file{.used = each->last_write_time(untimed), .path = each->path(), .bytes = each->file_size(unsized)};
            if (!untimed && !unsized) {
                held += file.bytes;
                files.push_back(std::move(file));
            }
        }
    }
    if (held <= most) {
        return;
    }
    std::ranges::sort(files, {}, &File::used);
    for (const File& kFile : files) {
        if (held <= most) {
            return;
        }
        std::error_code ignored;
        std::filesystem::remove(kFile.path, ignored);
        held -= kFile.bytes;
    }
}

/// Deletes the artifacts of `output` that neither of two manifests names and no
/// cook has written or found there for an hour: another cook into the same
/// output may be about to name them. Only files named as a cook names them, and
/// none where `objects` is a link or the cache's: others may use those.
void boundOutput(const std::filesystem::path& output,
                 std::span<const content::ManifestEntry> before,
                 std::span<const content::ManifestEntry> now) {
    std::error_code unread;
    if (std::filesystem::symlink_status(output / "objects", unread).type() != std::filesystem::file_type::directory) {
        return;
    }
    std::set<std::string, std::less<>> named;
    for (const auto& kEntries : {before, now}) {
        for (const content::ManifestEntry& kEntry : kEntries) {
            named.insert(kEntry.locator);
        }
    }
    std::vector<std::filesystem::path> left;
    std::error_code ended;
    for (std::filesystem::directory_iterator each{output / "objects", ended};
         !ended && each != std::filesystem::directory_iterator{};
         each.increment(ended)) {
        const std::string kName = each->path().filename().string();
        const bool kDigest = kName.size() == 2 * sizeof(base::Sha256Digest) &&
                             kName.find_first_not_of("0123456789abcdef") == std::string::npos;
        std::error_code unknown;
        if (kDigest && !named.contains("objects/" + kName) && each->is_regular_file(unknown) &&
            abandoned(each->path())) {
            left.push_back(each->path());
        }
    }
    for (const std::filesystem::path& kPath : left) {
        // One that is still being read stays, for the next cook.
        std::error_code ignored;
        std::filesystem::remove(kPath, ignored);
    }
}

/// A failure where `output` has not every artifact that `named` names: another
/// cook into the same output, or anybody else, deleted some since they were put or
/// found there. It names the first and counts them, as a whole folder may be gone.
/// By one listing, which asks nothing of the files themselves.
std::optional<result::Error> goneFrom(const std::filesystem::path& output,
                                      std::span<const content::ManifestEntry> named) {
    std::set<std::string, std::less<>> there;
    std::error_code ended;
    for (std::filesystem::directory_iterator each{output / "objects", ended};
         !ended && each != std::filesystem::directory_iterator{};
         each.increment(ended)) {
        there.insert("objects/" + each->path().filename().string());
    }
    // A folder that is not there holds nothing; one that cannot be listed says
    // nothing of its files.
    if (ended && ended != std::errc::no_such_file_or_directory) {
        return failure(CookError::WriteFailed, "the output's artifacts cannot be listed", "objects")
            .withContext("error", ended.message());
    }
    const auto kGone = [&there](const content::ManifestEntry& entry) {
        return !there.contains(entry.locator);
    };
    const auto kFirst = std::ranges::find_if(named, kGone);
    if (kFirst == named.end()) {
        return std::nullopt;
    }
    return failure(CookError::WriteFailed, "artifacts are gone from the output; cook again", kFirst->locator)
        .withContext("resource", hexOf(kFirst->id.value))
        .withContext("gone", std::to_string(std::ranges::count_if(named, kGone)));
}

/// Whether the file at `sidecar` and the source it is beside are the sources'
/// own, by names every system has: none a link out of them.
bool ownPair(const std::filesystem::path& sources, std::string_view sidecar) {
    return content::fileWithin(sources, sidecar) &&
           content::fileWithin(sources, sidecar.substr(0, sidecar.size() - content::kSidecarSuffix.size()));
}

constexpr std::string_view kNotOwn = "a source that is a link out of the sources, or by a name not every system has";

/// Every sidecar under `sources`, relative to it, in path order: never in
/// the order a directory lists.
result::Result<std::vector<std::string>> sidecarsUnder(const std::filesystem::path& sources) {
    std::error_code error;
    std::vector<std::string> sidecars;
    for (auto entry = std::filesystem::recursive_directory_iterator{sources, error};
         !error && entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(error)) {
        const std::string kName = entry->path().filename().string();
        std::error_code unknown;
        if (entry->is_regular_file(unknown) && kName.ends_with(content::kSidecarSuffix) &&
            kName.size() > content::kSidecarSuffix.size()) {
            sidecars.push_back(entry->path().lexically_relative(sources).generic_string());
        }
    }
    if (error) {
        return std::unexpected<result::Error>{
            failure(CookError::BadRequest, "the sources cannot be listed", sources.string())};
    }
    std::ranges::sort(sidecars);
    return sidecars;
}

/// What one source came to: its artifact, or why there is none.
struct Done {
    std::string key;
    bool reused = false;
    /// Its artifact was never compared with another cook's.
    bool once = false;
    /// The cache had it from a cook asked for one, and otherwise.
    bool differed = false;
    std::optional<Artifact> artifact;
    std::vector<Reads::Read> reads;
    std::vector<result::Error> failures;
    std::string said;
};

/// Cooks one source, or takes it from the cache. It touches nothing another
/// source's cook does but the cache, whose files are each renamed into place
/// whole. `checked` holds the importers a cook asked for one has had a source
/// of cooked twice: each has its first.
Done cookOne(const CookRequest& request,
             const std::filesystem::path& sources,
             const Planned& planned,
             const Reads::Resources& resources,
             std::span<std::atomic<bool>> checked) {
    Done done{.key = hexOf(keyOf(request, planned))};
    std::optional<Cached> cached =
        request.cache ? fromCache(sources, resources, *request.cache, done.key) : std::nullopt;
    if (cached.has_value() && (request.once || !cached->once)) {
        done.reused = true;
        done.once = cached->once;
        done.artifact = std::move(cached->artifact);
        done.reads = std::move(cached->reads);
        return done;
    }
    // Twice, and the same both times, or it is not published. One
    // Reads for both, so both see one input.
    Reads reads{
        sources, std::filesystem::path{planned.source}.parent_path(), planned.subassets, request.target, &resources};
    auto first = planned.importer->cook(planned.bytes, planned.settings, reads);
    if (!first.has_value()) {
        done.failures.push_back(std::move(first).error().withContext("path", planned.source));
        done.said = reads.said();
        return done;
    }
    // What an earlier cook made of the same is the other of the two. Where it
    // is not the same, a tool outside the key may have changed since (Python,
    // the library dxc loads): then two cooks of now decide.
    const auto kImporter = static_cast<std::size_t>(planned.importer - request.importers.data());
    done.differed = cached.has_value() && cached->artifact != *first;
    if (done.differed || (!cached.has_value() && (!request.once || !checked[kImporter].exchange(true)))) {
        const auto kSecond = planned.importer->cook(planned.bytes, planned.settings, reads);
        if (!kSecond.has_value() || *kSecond != *first) {
            done.failures.push_back(
                failure(CookError::Nondeterministic, "two cooks of one source differ", planned.source));
            return done;
        }
    }
    // Each subasset once, in key order, under a resource its sidecar
    // maps it to.
    const auto kUnmapped = std::ranges::find_if(first->subassets, [&reads](const Subasset& subasset) {
        return !reads.subasset(subasset.key).has_value();
    });
    if (kUnmapped != first->subassets.end()) {
        done.failures.push_back(reads.subasset(kUnmapped->key).error().withContext("path", planned.source));
        return done;
    }
    if (std::ranges::adjacent_find(first->subassets, std::ranges::greater_equal{}, &Subasset::key) !=
        first->subassets.end()) {
        done.failures.push_back(
            failure(CookError::BadReference, "an importer's subassets out of key order", planned.source));
        return done;
    }
    done.artifact = std::move(*first);
    done.reads = reads.reads();
    // Also the one compared: what it ran was built once (`ShaderTools::once`).
    done.once = request.once;
    if (request.cache) {
        toCache(*request.cache, done.key, *done.artifact, done.reads, done.once);
    }
    return done;
}

/// Cooks the sources of `plan` that `which` names, in its order and
/// `request.atOnce` at a time, and hands each to `takeIn` on this thread as it
/// is done. `begun` counts those begun, over every call for one plan.
result::Status cookEach(const CookRequest& request,
                        const std::filesystem::path& sources,
                        std::span<const Planned> plan,
                        const Reads::Resources& resources,
                        std::span<const std::size_t> which,
                        std::size_t& begun,
                        bool& stopped,
                        const auto& takeIn) {
    const auto kGoesOn = [&](std::size_t index) {
        stopped =
            request.step && !request.step(CookStep{.index = begun, .count = plan.size(), .source = plan[index].source});
        begun += stopped ? 0 : 1;
        return !stopped;
    };
    std::vector<std::atomic<bool>> checked(request.importers.size());
    const std::size_t kWorkers = std::min({request.atOnce, which.size(), std::size_t{execution::kMaximumCpuWorkers}});
    if (kWorkers < 2) {
        for (const std::size_t kIndex : which) {
            if (!kGoesOn(kIndex)) {
                break;
            }
            Done done = cookOne(request, sources, plan[kIndex], resources, checked);
            takeIn(kIndex, done);
        }
        return {};
    }
    constexpr execution::OwnerId kOwner{1};
    base::Mutex mutex;
    base::Condition finished;
    // Done and not taken in yet: at most one a worker, as this thread takes
    // them in before it begins another.
    std::vector<std::pair<std::size_t, Done>> done;
    std::size_t running = 0;
    const auto kTakeIn = [&](std::unique_lock<base::Mutex>& lock) {
        std::vector<std::pair<std::size_t, Done>> taken;
        taken.swap(done);
        lock.unlock();
        for (auto& [kIndex, each] : taken) {
            takeIn(kIndex, each);
        }
        lock.lock();
    };
    const auto kCook = [&](std::size_t index) {
        Done made = cookOne(request, sources, plan[index], resources, checked);
        const std::lock_guard kLock{mutex};
        done.emplace_back(index, std::move(made));
        --running;
        finished.notify_one();
    };
    execution::Executor executor{execution::ExecutorSettings{.workers = kWorkers}};
    // Twice the workers: one that has just said it is done is still counted
    // by the executor while the next is submitted.
    RAWFRAME_TRY(executor.admitOwner(kOwner, execution::Quota{.maximumPendingTasks = kWorkers * 2}));
    std::unique_lock lock{mutex};
    for (auto next = which.begin(); next != which.end();) {
        // Begun only when a worker is free for it, so that a step tells what
        // is cooked now, and a stop waits for no more than a source a worker.
        finished.wait(lock, [&] {
            return !done.empty() || running < kWorkers;
        });
        if (!done.empty()) {
            kTakeIn(lock);
            continue;
        }
        const std::size_t kIndex = *next++;
        lock.unlock();
        if (!kGoesOn(kIndex)) {
            lock.lock();
            break;
        }
        if (plan[kIndex].importer->onCallingThread) {
            Done made = cookOne(request, sources, plan[kIndex], resources, checked);
            takeIn(kIndex, made);
            lock.lock();
            continue;
        }
        lock.lock();
        ++running;
        lock.unlock();
        RAWFRAME_TRY(executor.submit(kOwner, execution::Priority::Normal, [&kCook, kIndex] {
            kCook(kIndex);
        }));
        lock.lock();
    }
    while (running > 0 || !done.empty()) {
        finished.wait(lock, [&] {
            return !done.empty();
        });
        kTakeIn(lock);
    }
    return {};
}

} // namespace

result::Result<base::Sha256Digest> digestOfFile(const std::filesystem::path& path) {
    const auto kBytes = readFile(path);
    if (!kBytes.has_value()) {
        return std::unexpected<result::Error>{failure(CookError::BadRequest, "the file cannot be read", "")};
    }
    return base::sha256(*kBytes);
}

Reads::Reads(std::filesystem::path sources,
             std::filesystem::path directory,
             std::map<std::string, content::ResourceId, std::less<>> subassets,
             std::string target,
             const Resources* resources)
    : sources_(std::move(sources)), directory_(std::move(directory)), subassets_(std::move(subassets)),
      target_(std::move(target)), resources_(resources) {
}

result::Result<content::ResourceId> Reads::subasset(std::string_view key) {
    const auto kFound = subassets_.find(key);
    if (kFound == subassets_.end() && fresh_) {
        const auto kAssigned = assigned_.find(key);
        if (kAssigned != assigned_.end()) {
            return kAssigned->second;
        }
        return assigned_.emplace(std::string{key}, fresh_()).first->second;
    }
    if (kFound == subassets_.end()) {
        return std::unexpected<result::Error>{
            failure(CookError::UnmappedSubasset, "a subasset the sidecar maps to no resource", "")
                .withContext("subasset", std::string{key})};
    }
    return kFound->second;
}

result::Result<std::filesystem::path> Reads::resolve(std::string_view path) const {
    const std::optional<std::filesystem::path> kResolved =
        content::fileWithin(sources_, path, directory_.generic_string());
    if (!kResolved) {
        return std::unexpected<result::Error>{
            failure(CookError::BadRead, "a read outside the sources, or by a name not every system has", path)};
    }
    return kResolved->lexically_relative(sources_);
}

result::Result<std::span<const std::byte>> Reads::file(std::string_view path) {
    RAWFRAME_TRY_ASSIGN(const std::filesystem::path kRelative, resolve(path));
    return within(kRelative.generic_string());
}

result::Result<std::span<const std::byte>> Reads::within(const std::string& key) {
    auto found = files_.find(key);
    if (found == files_.end()) {
        auto bytes = readSource(sources_ / key);
        if (!bytes.has_value()) {
            return std::unexpected<result::Error>{failure(CookError::BadRead, "a read of what cannot be read", key)};
        }
        found = files_.emplace(key, std::move(*bytes)).first;
    }
    return std::span<const std::byte>{found->second};
}

result::Result<std::optional<std::span<const std::byte>>> Reads::source(content::ResourceId id) {
    const auto kFound = resources_ != nullptr ? resources_->find(id) : Resources::const_iterator{};
    if (resources_ == nullptr || kFound == resources_->end()) {
        lacking_.insert(id);
        return std::nullopt;
    }
    RAWFRAME_TRY(within(kFound->second + std::string{content::kSidecarSuffix}));
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBytes, within(kFound->second));
    return std::optional{kBytes};
}

result::Result<std::vector<std::string>> Reads::files(std::string_view path, std::string_view suffix) {
    RAWFRAME_TRY_ASSIGN(const std::filesystem::path kRelative, resolve(path));
    std::pair<std::string, std::string> key{kRelative.generic_string(), std::string{suffix}};
    auto found = listings_.find(key);
    if (found == listings_.end()) {
        const std::filesystem::path kDirectory = sources_ / kRelative;
        std::error_code error;
        std::vector<std::string> names;
        if (!std::filesystem::is_directory(kDirectory, error)) {
            return std::unexpected<result::Error>{
                failure(CookError::BadRead, "a listing of what is not a directory", key.first)};
        }
        for (auto entry = std::filesystem::recursive_directory_iterator{kDirectory, error};
             !error && entry != std::filesystem::recursive_directory_iterator{};
             entry.increment(error)) {
            std::error_code unknown;
            if (entry->is_regular_file(unknown) && entry->path().filename().string().ends_with(suffix)) {
                names.push_back(entry->path().lexically_relative(kDirectory).generic_string());
            }
        }
        if (error) {
            return std::unexpected<result::Error>{
                failure(CookError::BadRead, "a directory that cannot be listed", key.first)};
        }
        std::ranges::sort(names);
        found = listings_.emplace(std::move(key), std::move(names)).first;
    }
    return found->second;
}

std::vector<Reads::Read> Reads::reads() const {
    std::vector<Read> made;
    for (const auto& [kPath, kBytes] : files_) {
        made.push_back(Read{.path = kPath, .digest = base::sha256(kBytes)});
    }
    for (const auto& [kKey, kNames] : listings_) {
        made.push_back(
            Read{.path = kKey.first, .suffix = kKey.second, .listing = true, .digest = digestOfListing(kNames)});
    }
    for (const content::ResourceId kId : lacking_) {
        made.push_back(Read{.path = {}, .suffix = {}, .lacking = kId});
    }
    std::ranges::sort(made, [](const Read& left, const Read& right) {
        return std::tie(left.path, left.listing, left.suffix, left.lacking) <
               std::tie(right.path, right.listing, right.suffix, right.lacking);
    });
    return made;
}

void Reads::say(std::string_view text) {
    constexpr std::size_t kMostSaid = std::size_t{64} * 1024;
    said_.append(text.substr(0, kMostSaid - std::min(said_.size(), kMostSaid)));
}

void Reads::assignWith(std::function<content::ResourceId()> fresh) {
    fresh_ = std::move(fresh);
}

base::Sha256Digest Reads::digestOfListing(std::span<const std::string> names) {
    base::Sha256 digest;
    for (const std::string& name : names) {
        digest.update(name);
        digest.update("\n");
    }
    return digest.finish();
}

result::Result<CookReport> cookSources(const CookRequest& request) {
    if (std::ranges::find(kTargets, request.target) == kTargets.end()) {
        return std::unexpected<result::Error>{failure(CookError::BadRequest, "no such target profile", request.target)};
    }
    std::error_code error;
    const std::filesystem::path kSources = std::filesystem::canonical(request.sources, error);
    if (error || !std::filesystem::is_directory(kSources, error)) {
        return std::unexpected<result::Error>{
            failure(CookError::BadRequest, "the sources are not a directory", request.sources.string())};
    }
    const std::filesystem::path kOutput = std::filesystem::weakly_canonical(request.output, error);
    const auto kRelative = kOutput.lexically_relative(kSources);
    if (error || kOutput == kSources || (!kRelative.empty() && *kRelative.begin() != "..")) {
        return std::unexpected<result::Error>{
            failure(CookError::BadRequest, "the output is inside the sources", request.output.string())};
    }

    RAWFRAME_TRY_ASSIGN(const std::vector<std::string> kSidecars, sidecarsUnder(kSources));

    CookReport report;
    GameSounds sounds;
    std::vector<Planned> plan;
    for (const std::string& sidecar : kSidecars) {
        if (!ownPair(kSources, sidecar)) {
            report.failures.push_back(failure(CookError::BadRead, kNotOwn, sidecar));
            continue;
        }
        const auto kText = readSource(kSources / sidecar);
        if (!kText.has_value()) {
            report.failures.push_back(failure(CookError::BadSidecar, "the sidecar cannot be read", sidecar));
            continue;
        }
        auto read = content::readSidecar(std::string_view{reinterpret_cast<const char*>(kText->data()), kText->size()});
        if (!read.has_value()) {
            // Refused as the cook's own, with where in the sidecar it is.
            result::Error refused = result::fail(result::ErrorClass::InvalidArgument,
                                                 kCookDomain,
                                                 code(CookError::BadSidecar),
                                                 read.error().description())
                                        .error();
            report.failures.push_back(carrying(std::move(refused), read.error()).withContext("path", sidecar));
            continue;
        }
        Planned planned;
        planned.source = sidecar.substr(0, sidecar.size() - content::kSidecarSuffix.size());
        planned.id = read->id;
        const auto kFound = std::ranges::find(request.importers, read->importer, &Importer::identity);
        if (kFound == request.importers.end()) {
            report.failures.push_back(failure(CookError::UnknownImporter, "no importer of that identity", sidecar));
            continue;
        }
        planned.importer = &*kFound;
        planned.subassets = std::move(read->subassets);
        const Value* settingsValue = read->settings ? &*read->settings : nullptr;
        auto settings = planned.importer->normalize(settingsValue);
        if (!settings.has_value()) {
            report.failures.push_back(std::move(settings).error().withContext("path", sidecar));
            continue;
        }
        planned.settings = std::move(*settings);
        auto bytes = readSource(kSources / planned.source);
        if (!bytes.has_value()) {
            report.failures.push_back(failure(CookError::MissingSource, "the sidecar's source is missing", sidecar));
            continue;
        }
        planned.bytes = std::move(*bytes);
        planned.digest = base::sha256(planned.bytes);
        plan.push_back(std::move(planned));
    }
    std::ranges::sort(plan, {}, &Planned::id);
    for (std::size_t index = 1; index < plan.size(); ++index) {
        if (plan[index].id == plan[index - 1].id) {
            report.failures.push_back(
                failure(CookError::DuplicateResource, "two sidecars claim one resource", plan[index].source));
        }
    }

    const auto kTellFrom = [&](std::size_t first) {
        for (std::size_t at = first; request.refused && at < report.failures.size(); ++at) {
            request.refused(report.failures[at], {});
        }
    };
    kTellFrom(0);

    // What a cook that was ended left behind.
    clearParts(kOutput);
    clearParts(kOutput / "objects");
    if (request.cache) {
        for (const std::string_view kFolder : kCacheFolders) {
            clearParts(*request.cache / kFolder);
        }
    }

    Reads::Resources resources;
    for (const Planned& planned : plan) {
        resources.emplace(planned.id, planned.source);
    }

    std::vector<content::ManifestEntry> entries;
    // What each source came to, in the plan's order whatever order they were
    // done in.
    struct Came {
        std::optional<Value> input;
        std::vector<Value> artifacts;
        std::vector<result::Error> failures;
    };
    std::vector<Came> cameTo(plan.size());
    bool refused = !report.failures.empty();
    bool once = false;
    const auto kTakeIn = [&](std::size_t index, Done& done) {
        const Planned& planned = plan[index];
        Came& came = cameTo[index];
        const auto kRefuse = [&](result::Error failed) {
            if (request.refused) {
                request.refused(failed, done.said);
            }
            came.failures.push_back(std::move(failed));
            refused = true;
        };
        const std::string& kKey = done.key;
        const bool kReused = done.reused;
        std::optional<Artifact>& artifact = done.artifact;
        std::vector<Reads::Read>& readsMade = done.reads;
        for (result::Error& failed : done.failures) {
            kRefuse(std::move(failed));
        }
        if (!done.said.empty()) {
            report.said.emplace(planned.source, std::move(done.said));
        }
        if (!artifact.has_value()) {
            return;
        }
        // The source's resource, then each subasset's.
        const auto kPublished = [&](const content::ResourceId& id,
                                    content::ResourceTypeId type,
                                    const content::RepresentationId& representation,
                                    std::span<const std::byte> bytes,
                                    std::string_view subasset) {
            const content::ContentDigest kDigest = content::ContentDigest::of(bytes);
            const std::string kLocator = "objects/" + hexOf(kDigest.bytes);
            const auto kExisting = readFile(kOutput / kLocator);
            const bool kPresent =
                kExisting.has_value() && content::sameDigest(content::ContentDigest::of(*kExisting), kDigest);
            if (kPresent) {
                markUsed(kOutput / kLocator);
            } else if (!put(kOutput / kLocator, {bytes})) {
                kRefuse(failure(CookError::WriteFailed, "an artifact cannot be written", kLocator));
                return false;
            }
            entries.push_back(content::ManifestEntry{.id = id,
                                                     .type = type,
                                                     .representation = representation,
                                                     .byteLength = bytes.size(),
                                                     .digest = kDigest,
                                                     .locator = kLocator});
            Value made = Value::object();
            made.add("resourceId", Value::string(hexOf(id.value)));
            if (!subasset.empty()) {
                made.add("subasset", Value::string(std::string{subasset}));
            }
            made.add("representation", Value::string(std::string{representation.text()}));
            made.add("digest", Value::string(kDigest.text()));
            made.add("byteLength", Value::integer(static_cast<std::int64_t>(bytes.size())));
            came.artifacts.push_back(std::move(made));
            return true;
        };
        bool published = kPublished(planned.id, artifact->type, artifact->representation, artifact->bytes, "");
        for (const Subasset& subasset : artifact->subassets) {
            published = published && kPublished(planned.subassets.find(subasset.key)->second,
                                                subasset.type,
                                                subasset.representation,
                                                subasset.bytes,
                                                subasset.key);
        }
        if (!published) {
            return;
        }
        (kReused ? report.reused : report.cooked) += 1;
        report.differed += done.differed ? 1 : 0;
        once = once || done.once;
        Value input = Value::object();
        input.add("resourceId", Value::string(hexOf(planned.id.value)));
        input.add("source", Value::string(planned.source));
        input.add("importer", Value::string(std::string{planned.importer->identity}));
        input.add("sourceDigest", Value::string("sha256:" + hexOf(planned.digest)));
        input.add("reads", valueOf(readsMade));
        if (!artifact->report.empty()) {
            input.add("report", valueOf(artifact->report));
        }
        for (const auto& [kName, kCount] : artifact->report) {
            report.variants += kName == "variants" ? kCount : 0;
            sounds.take(planned.source, planned.id.value, kName, kCount);
            if (kName.starts_with(kDeadEnd)) {
                report.deadEnds[planned.source].push_back(kName.substr(kDeadEnd.size()));
            }
            if (kName.starts_with(kUnsaidState)) {
                report.unsaidStates[planned.source].push_back(kName.substr(kUnsaidState.size()));
            }
            for (const auto& [kSide, kInto] : {std::pair{kUncompressedWidth, &CookReport::Uncompressed::width},
                                               std::pair{kUncompressedHeight, &CookReport::Uncompressed::height}}) {
                if (kName.starts_with(kSide)) {
                    const std::string kPicture = kName.substr(kSide.size());
                    const std::string kWhose =
                        kPicture.empty() ? planned.source : planned.source + " (" + kPicture + ")";
                    report.uncompressed[kWhose].*kInto = kCount;
                }
            }
        }
        input.add("key", Value::string("sha256:" + kKey));
        input.add("reused", Value::boolean(kReused));
        came.input = std::move(input);
    };
    // What takes a source little time first, so a slip in a document is told
    // before the first texture is compressed or program compiled; and then
    // none is, as nothing would be published.
    std::vector<std::size_t> which(plan.size());
    std::iota(which.begin(), which.end(), std::size_t{0});
    const auto kSlow = std::ranges::stable_partition(which, [&plan](std::size_t index) {
        return !plan[index].importer->slow;
    });
    std::size_t begun = 0;
    RAWFRAME_TRY(cookEach(request,
                          kSources,
                          plan,
                          resources,
                          std::span{which}.first(which.size() - kSlow.size()),
                          begun,
                          report.stopped,
                          kTakeIn));
    if (refused && !request.goesOn) {
        report.left = kSlow.size();
    } else if (!report.stopped) {
        RAWFRAME_TRY(cookEach(request, kSources, plan, resources, kSlow, begun, report.stopped, kTakeIn));
    }
    Value inputs = Value::array();
    Value artifacts = Value::array();
    for (Came& came : cameTo) {
        std::ranges::move(came.failures, std::back_inserter(report.failures));
        for (Value& each : came.artifacts) {
            artifacts.push(std::move(each));
        }
        if (came.input.has_value()) {
            inputs.push(std::move(*came.input));
        }
    }
    const std::size_t kKnown = report.failures.size();
    if (request.cache) {
        boundCache(*request.cache, request.cacheBytes);
    }
    if (report.stopped) {
        return report;
    }
    sounds.tell(request.heldSoundBytes, report);
    // The variants_per_package, across every material cooked.
    if (report.variants > request.maximumVariants) {
        report.failures.push_back(failure(CookError::OverLimit, "more material variants than the package's ceiling", "")
                                      .withContext("variants", std::to_string(report.variants)));
    }
    // A subasset's resource is no other's.
    std::ranges::sort(entries, {}, &content::ManifestEntry::id);
    for (std::size_t index = 1; index < entries.size() && report.failures.empty(); ++index) {
        if (entries[index].id == entries[index - 1].id) {
            report.failures.push_back(failure(CookError::DuplicateResource,
                                              "two sources or subassets claim one resource",
                                              hexOf(entries[index].id.value)));
        }
    }
    if (!report.failures.empty()) {
        kTellFrom(kKnown);
        return report;
    }
    // The receipt names the exact manifest it proves, by digest.
    const std::string kManifest = content::writeManifest(entries);
    const auto kManifestBytes = std::as_bytes(std::span{kManifest.data(), kManifest.size()});
    Value receipt = Value::object();
    receipt.add("kind", Value::string("cook.receipt"));
    receipt.add("formatVersion", Value::integer(1));
    receipt.add("toolchain", Value::string("sha256:" + hexOf(request.toolchain)));
    receipt.add("target", Value::string(request.target));
    receipt.add("determinism", Value::string(std::string{once ? kOnce : kTwice}));
    receipt.add("manifest", Value::string(content::ContentDigest::of(kManifestBytes).text()));
    receipt.add("variants", Value::integer(report.variants));
    receipt.add("variantsHeadroom", Value::integer(request.maximumVariants - report.variants));
    receipt.add("inputs", std::move(inputs));
    receipt.add("artifacts", std::move(artifacts));
    receipt.add("failures", Value::integer(0));
    const auto kLast = readFile(kOutput / "content.manifest");
    // The old receipt out, the manifest in, the receipt last: a receipt is
    // only ever beside the manifest it proves, and one whose files were all
    // there. Looked at after the manifest: until it is there, another cook does
    // not know that they are needed.
    std::filesystem::remove(kOutput / "cook.receipt", error);
    const bool kNamed = writeText(kOutput / "content.manifest", kManifest);
    if (kNamed) {
        if (std::optional<result::Error> gone = goneFrom(kOutput, entries); gone.has_value()) {
            report.failures.push_back(std::move(*gone));
        }
    }
    if (!kNamed || (report.failures.empty() && !writeText(kOutput / "cook.receipt", document::write(receipt)))) {
        report.failures.push_back(failure(CookError::WriteFailed, "the manifest or receipt cannot be written", ""));
    }
    if (!report.failures.empty()) {
        kTellFrom(kKnown);
        return report;
    }
    // What the manifest before this one names stays: a running game may still
    // read it. One that says the same is no other manifest.
    if (kLast.has_value() && !std::ranges::equal(*kLast, kManifestBytes) &&
        !(request.cache && std::filesystem::equivalent(kOutput, *request.cache, error))) {
        const auto kBefore =
            content::readManifest(std::string_view{reinterpret_cast<const char*>(kLast->data()), kLast->size()});
        if (kBefore.has_value()) {
            boundOutput(kOutput, *kBefore, entries);
        }
    }
    return report;
}

result::Result<MapReport> mapSubassets(const std::filesystem::path& sources,
                                       std::span<const Importer> importers,
                                       const std::function<content::ResourceId()>& fresh,
                                       const std::optional<std::string>& only) {
    std::error_code error;
    const std::filesystem::path kSources = std::filesystem::canonical(sources, error);
    if (error || !std::filesystem::is_directory(kSources, error)) {
        return std::unexpected<result::Error>{
            failure(CookError::BadRequest, "the sources are not a directory", sources.string())};
    }
    RAWFRAME_TRY_ASSIGN(const std::vector<std::string> kSidecars, sidecarsUnder(kSources));
    MapReport report;
    for (const std::string& path : kSidecars) {
        if (only.has_value() && path != *only + std::string{content::kSidecarSuffix}) {
            continue;
        }
        if (!ownPair(kSources, path)) {
            report.failures.push_back(failure(CookError::BadRead, kNotOwn, path));
            continue;
        }
        const auto kText = readSource(kSources / path);
        auto read =
            kText.has_value()
                ? content::readSidecar(std::string_view{reinterpret_cast<const char*>(kText->data()), kText->size()})
                : result::Result<content::Sidecar>{std::unexpected<result::Error>{
                      failure(CookError::BadSidecar, "the sidecar cannot be read", path)}};
        if (!read.has_value()) {
            report.failures.push_back(std::move(read).error().withContext("path", path));
            continue;
        }
        const auto kImporter = std::ranges::find(importers, read->importer, &Importer::identity);
        if (kImporter == importers.end()) {
            report.failures.push_back(failure(CookError::UnknownImporter, "no importer of that identity", path));
            continue;
        }
        auto settings = kImporter->normalize(read->settings ? &*read->settings : nullptr);
        const std::string kSource = path.substr(0, path.size() - content::kSidecarSuffix.size());
        const auto kBytes = readSource(kSources / kSource);
        if (!settings.has_value() || !kBytes.has_value()) {
            report.failures.push_back(settings.has_value()
                                          ? failure(CookError::MissingSource, "the sidecar's source is missing", path)
                                          : std::move(settings).error().withContext("path", path));
            continue;
        }
        // One cook, giving what it asks of an identity and what it makes of
        // a subasset one; the artifacts are left.
        Reads reads{kSources, std::filesystem::path{kSource}.parent_path(), read->subassets};
        reads.assignWith(fresh);
        auto cooked = kImporter->cook(*kBytes, *settings, reads);
        if (!cooked.has_value()) {
            report.failures.push_back(std::move(cooked).error().withContext("path", kSource));
            continue;
        }
        for (const Subasset& subasset : cooked->subassets) {
            static_cast<void>(reads.subasset(subasset.key));
        }
        if (reads.assigned().empty()) {
            continue;
        }
        std::vector<std::string> added;
        for (const auto& [kKey, kId] : reads.assigned()) {
            read->subassets.emplace(kKey, kId);
            added.push_back(kKey);
        }
        if (!writeText(kSources / path, content::writeSidecar(*read))) {
            report.failures.push_back(failure(CookError::WriteFailed, "the sidecar cannot be written", path));
            continue;
        }
        report.written.emplace_back(path, std::move(added));
    }
    return report;
}

} // namespace rawframe::cook
