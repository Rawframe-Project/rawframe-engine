// The build tool: packs a cook's
// receipt-proven output into a Build named by its root hash, signed with the
// publisher's key, and makes such keys. Packaging tooling, run by an author
// or by CI; never part of a client or a server. The engine version is this
// tool's own.
//
//   rawframe-build <cooked> <output> <subject> <version> <platform>
//                  <architecture> <side> <configuration> <profile> [<key>]
//   rawframe-build key <publisher> <directory>
//   rawframe-build install <build> <library>
//   rawframe-build compose <library> <game root> <profile> <record> [<package root> | --mod <mod root>]...
//   rawframe-build release <mirror> <record> <version> <channel> <key>
//   rawframe-build point <mirror> <subject> <channel> <release> <key> [--everyone]
//
// `key` writes `<kid>.key`, the secret, readable by its owner only, and
// `<publisher>.keys`, the publisher key set that readers pin. `install`
// adds a Build to a library (`install::Installation`), verified against
// the key set the library pins for its publisher; `compose` writes the
// CompositionRecord of the library's Build of that root as the Game, with
// the library's Builds of any package roots as its Packages and of any mod
// roots as its Mods, and prints its CompositionId. Whether the game takes
// those mods is decided when the Composition is opened.
//
// `release` publishes a CompositionRecord to a mirror as a Release of its
// game's subject: the record kept by its CompositionId,
// a ReleaseRecord naming it (after the channel's last Release, if any), and the
// channel pointed at it with the next sequence for the folders of the engine
// that built the game, each signed with the key. `point` does that for a
// Release the mirror holds: an older one is a rollback; with `--everyone` it
// moves the channel's own pointer too, where another engine built the game that
// is there. Each prints the Release and the sequence.

#include "rawframe/base/files.h"
#include "rawframe/build/build.h"
#include "rawframe/content/composition_record.h"
#include "rawframe/content/identity.h"
#include "rawframe/content/library.h"
#include "rawframe/content/product.h"
#include "rawframe/document/json.h"
#include "rawframe/install/installation.h"
#include "rawframe/release/release.h"
#include "rawframe/signature/signature.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

namespace {

void print(const rawframe::result::Error& error) {
    std::string_view where;
    for (const auto& field : error.context()) {
        if (field.key == "at") {
            where = field.value;
        }
    }
    std::fprintf(stderr,
                 "rawframe-build: %.*s: %.*s\n",
                 static_cast<int>(where.size()),
                 where.data(),
                 static_cast<int>(error.description().size()),
                 error.description().data());
}

std::int64_t unixNow() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int makeKey(std::string_view publisher, const std::filesystem::path& directory) {
    const auto kKey = rawframe::build::generatePublisherKey(publisher);
    const std::int64_t kNow = unixNow();
    const auto kKeys = kKey.has_value() ? rawframe::build::keySetOf(*kKey, kNow)
                                        : rawframe::result::Result<rawframe::signature::PublisherKeySet>{
                                              std::unexpected<rawframe::result::Error>{kKey.error().clone()}};
    const auto kKeysText =
        kKeys.has_value()
            ? rawframe::signature::writePublisherKeySet(*kKeys)
            : rawframe::result::Result<std::string>{std::unexpected<rawframe::result::Error>{kKeys.error().clone()}};
    if (!kKeysText.has_value()) {
        print(kKeysText.error());
        return 1;
    }
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const std::filesystem::path kSecret = directory / (kKey->kid + ".key");
    {
        std::ofstream file{kSecret, std::ios::binary | std::ios::trunc};
        std::filesystem::permissions(kSecret,
                                     std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace,
                                     error);
        file << rawframe::build::writePublisherKey(*kKey);
    }
    std::ofstream{directory / (std::string{publisher} + ".keys"), std::ios::binary} << *kKeysText;
    std::printf("key %s of %.*s\n", kKey->kid.c_str(), static_cast<int>(publisher.size()), publisher.data());
    return 0;
}

std::string readText(const std::filesystem::path& path) {
    return rawframe::base::readWholeFile(path, std::size_t{64} << 20U).value_or(std::string{});
}

/// A Build's manifest's identity section, or none: what `install` and
/// `compose` read of a Build.
std::optional<rawframe::document::Value> identityOf(const std::filesystem::path& build) {
    auto manifest =
        rawframe::document::parseCanonicalRecord(readText(build / rawframe::content::kBuildManifestName),
                                                 rawframe::document::ReadLimits{.maximumBytes = 64U << 20U});
    if (!manifest.has_value() || manifest->find("identity") == nullptr) {
        return std::nullopt;
    }
    return *manifest->find("identity");
}

int install(const std::filesystem::path& build, const std::filesystem::path& library) {
    const auto kIdentity = identityOf(build);
    const auto kBytes = kIdentity.has_value() ? rawframe::document::writeCanonicalRecord(*kIdentity)
                                              : rawframe::result::Result<std::string>{std::string{}};
    if (!kIdentity.has_value() || !kBytes.has_value()) {
        std::fputs("rawframe-build: install: not a Build\n", stderr);
        return 1;
    }
    const rawframe::content::ContentDigest kRoot{.bytes = rawframe::base::sha256(*kBytes)};
    // What the Build says it is, to be verified against the key set the
    // library pins for its publisher before a blob of it is taken.
    const rawframe::document::Value* subject = kIdentity->find("subject");
    const rawframe::document::Value* version = kIdentity->find("version");
    if (subject == nullptr || version == nullptr || subject->text() == nullptr || version->text() == nullptr) {
        std::fputs("rawframe-build: install: not a Build\n", stderr);
        return 1;
    }
    auto installation = rawframe::install::Installation::open(library);
    if (!installation.has_value()) {
        print(installation.error());
        return 1;
    }
    auto origin = rawframe::install::packedBuildAt(build);
    if (!origin.has_value()) {
        print(origin.error());
        return 1;
    }
    const auto kAdded =
        installation->add({.subject = *subject->text(), .version = *version->text(), .build = kRoot.bytes}, **origin);
    if (!kAdded.has_value()) {
        print(kAdded.error());
        return 1;
    }
    std::printf("installed %s\n", kRoot.text().c_str());
    return 0;
}

/// The library's Build of `root`, as a Composition names it, or none.
std::optional<rawframe::content::BuildReference> referenceTo(const std::filesystem::path& library,
                                                             std::string_view root) {
    const auto kRoot = rawframe::content::ContentDigest::parse(root);
    const auto kIdentity =
        kRoot.has_value() ? identityOf(library / rawframe::content::buildDirectoryOf(kRoot->bytes)) : std::nullopt;
    const rawframe::document::Value* subject = kIdentity.has_value() ? kIdentity->find("subject") : nullptr;
    const rawframe::document::Value* version = kIdentity.has_value() ? kIdentity->find("version") : nullptr;
    if (subject == nullptr || version == nullptr || subject->text() == nullptr || version->text() == nullptr) {
        return std::nullopt;
    }
    return rawframe::content::BuildReference{
        .subject = *subject->text(), .version = *version->text(), .build = kRoot->bytes};
}

int compose(const std::filesystem::path& library,
            std::string_view root,
            std::string_view profile,
            const std::filesystem::path& record,
            std::span<char* const> roots) {
    const auto kGame = referenceTo(library, root);
    std::vector<rawframe::content::BuildReference> packages;
    std::vector<rawframe::content::BuildReference> mods;
    for (std::size_t at = 0; at < roots.size(); ++at) {
        const bool kMod = std::string_view{roots[at]} == "--mod" && at + 1 < roots.size();
        auto reference = referenceTo(library, roots[kMod ? ++at : at]);
        if (!reference.has_value()) {
            std::fputs("rawframe-build: compose: the library has no such Build\n", stderr);
            return 1;
        }
        (kMod ? mods : packages).push_back(std::move(*reference));
    }
    if (!kGame.has_value()) {
        std::fputs("rawframe-build: compose: the library has no such Build\n", stderr);
        return 1;
    }
    // A record lists its Packages and Mods in subject order.
    std::ranges::sort(packages, {}, &rawframe::content::BuildReference::subject);
    std::ranges::sort(mods, {}, &rawframe::content::BuildReference::subject);
    const auto kText =
        rawframe::content::writeComposition(rawframe::content::CompositionRecord{.game = *kGame,
                                                                                 .mods = std::move(mods),
                                                                                 .packages = std::move(packages),
                                                                                 .profile = std::string{profile},
                                                                                 .createdAt = unixNow()});
    if (!kText.has_value()) {
        print(kText.error());
        return 1;
    }
    std::ofstream{record, std::ios::binary} << *kText;
    const rawframe::content::ContentDigest kId{.bytes = rawframe::content::compositionIdOf(*kText)};
    std::printf("composition %s\n", kId.text().c_str());
    return 0;
}

/// Writes `text` to `path` under `mirror`, its directories made, and its
/// signature beside it.
bool publish(const std::filesystem::path& mirror,
             const std::string& path,
             std::string_view text,
             const rawframe::build::PublisherKey& key) {
    const auto kSigned = rawframe::build::sign(key, std::as_bytes(std::span{text.data(), text.size()}));
    if (!kSigned.has_value()) {
        print(kSigned.error());
        return false;
    }
    std::error_code error;
    std::filesystem::create_directories((mirror / path).parent_path(), error);
    std::ofstream{mirror / path, std::ios::binary} << text;
    std::ofstream{mirror / (path + std::string{rawframe::content::kSignatureSuffix}), std::ios::binary}
        << rawframe::signature::writeEnvelope(*kSigned);
    return std::filesystem::is_regular_file(mirror / path, error);
}

/// The pointer at `path` of the mirror, if any; the caller has written it, so
/// it is read, not verified.
std::optional<rawframe::release::ChannelPointer> pointerAt(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return std::nullopt;
    }
    auto pointer = rawframe::release::readPointer(readText(path));
    return pointer.has_value() ? std::optional{std::move(*pointer)} : std::nullopt;
}

/// The pointer that was written last for a channel: its own, an engine's, or
/// the one to the newest engine's game, of which the last has the highest
/// sequence; left empty where none was. False, with why, where one is there and
/// cannot be read: the next would take a number that players have seen.
bool lastPointer(const std::filesystem::path& mirror,
                 std::string_view subject,
                 std::string_view channel,
                 std::optional<rawframe::release::ChannelPointer>& last) {
    std::vector<std::filesystem::path> paths = {mirror / rawframe::content::channelPathOf(subject, channel),
                                                mirror / rawframe::content::newestPointerPathOf(subject, channel)};
    std::error_code error;
    const std::filesystem::path kEngines =
        (mirror / rawframe::content::enginePointerPathOf(subject, channel, "0")).parent_path();
    for (std::filesystem::directory_iterator each{kEngines, error}, end; !error && each != end; each.increment(error)) {
        // An engine's version alone names a pointer, and a signature's name may
        // read as one. What a system or a web server leaves there is neither.
        const std::string kName = each->path().filename().string();
        if (rawframe::content::validVersion(kName) && !kName.ends_with(rawframe::content::kSignatureSuffix)) {
            paths.push_back(each->path());
        }
    }
    if (error && error != std::errc::no_such_file_or_directory) {
        std::fprintf(stderr,
                     "rawframe-build: the channel's pointers in %s cannot be listed: %s\n",
                     kEngines.string().c_str(),
                     error.message().c_str());
        return false;
    }
    for (const std::filesystem::path& path : paths) {
        if (std::filesystem::status(path, error).type() == std::filesystem::file_type::not_found) {
            continue;
        }
        auto pointer = pointerAt(path);
        if (!pointer.has_value()) {
            std::fprintf(stderr,
                         "rawframe-build: the channel's pointer %s cannot be read, and the next needs its number\n",
                         path.string().c_str());
            return false;
        }
        if (!last.has_value() || pointer->sequence > last->sequence) {
            last = std::move(pointer);
        }
    }
    return true;
}

/// The version of the engine that built the game of `release` in `mirror`;
/// empty where the mirror does not say.
std::string engineOf(const std::filesystem::path& mirror, const rawframe::base::Sha256Digest& release) {
    const auto kRelease = rawframe::release::readRelease(readText(mirror / rawframe::content::releasePathOf(release)));
    if (!kRelease.has_value()) {
        return {};
    }
    const auto kArtifact = std::ranges::find(
        kRelease->artifacts, rawframe::release::kCompositionMediaType, &rawframe::release::Artifact::mediaType);
    const auto kLibrary = rawframe::content::Library::directory(mirror);
    if (kArtifact == kRelease->artifacts.end() || !kLibrary.has_value()) {
        return {};
    }
    const auto kRecord =
        rawframe::content::readComposition(readText(mirror / rawframe::content::compositionPathOf(kArtifact->digest)));
    const auto kKeys = kLibrary->keys(rawframe::content::publisherOf(kRelease->subject));
    if (!kRecord.has_value() || !kKeys.has_value()) {
        return {};
    }
    const auto kManifest = kLibrary->manifest(kRecord->game.build, *kKeys);
    return kManifest.has_value() ? kManifest->engine : std::string{};
}

/// Points `subject`'s `channel` in `mirror` at `release`, for the folders of the
/// engine that built its game: their pointer, and the newest engine's unless that
/// is a later one. The channel's own, which is all that folders of 0.14.0 and
/// before know, goes along where it is at a game of the same engine, at none, or
/// where `everyone` says so. What moves gets one sequence, past every other of
/// the channel.
int point(const std::filesystem::path& mirror,
          std::string_view subject,
          rawframe::release::Channel channel,
          const rawframe::base::Sha256Digest& release,
          const rawframe::build::PublisherKey& key,
          bool everyone) {
    const std::string_view kName = rawframe::release::nameOf(channel);
    std::optional<rawframe::release::ChannelPointer> last;
    if (!lastPointer(mirror, subject, kName, last)) {
        return 1;
    }
    rawframe::release::ChannelPointer pointer{.subject = std::string{subject},
                                              .channel = channel,
                                              .release = release,
                                              .sequence = last.has_value() ? last->sequence + 1 : 1,
                                              .updatedAt = unixNow()};
    const std::string kChannelPath = rawframe::content::channelPathOf(subject, kName);
    const std::string kNewestPath = rawframe::content::newestPointerPathOf(subject, kName);
    const std::string kNow = engineOf(mirror, release);
    const auto kThere = pointerAt(mirror / kChannelPath);
    const std::string kThen = kThere.has_value() ? engineOf(mirror, kThere->release) : std::string{};
    const bool kOther = !kNow.empty() && !kThen.empty() && kNow != kThen;
    const auto kMove = [&](const std::string& path) {
        const auto kText = rawframe::release::writePointer(pointer);
        if (!kText.has_value()) {
            print(kText.error());
            return false;
        }
        return publish(mirror, path, *kText, key);
    };
    if ((!kOther || everyone) && !kMove(kChannelPath)) {
        return 1;
    }
    if (!kNow.empty()) {
        // These say whose they are, so none is taken for the channel's own.
        pointer.engine = kNow;
        const auto kNewest = pointerAt(mirror / kNewestPath);
        if (!kMove(rawframe::content::enginePointerPathOf(subject, kName, kNow)) ||
            ((!kNewest.has_value() || !rawframe::content::laterVersion(kNewest->engine, kNow)) &&
             !kMove(kNewestPath))) {
            return 1;
        }
    }
    std::printf("release %s on %.*s, sequence %lld\n",
                rawframe::content::ContentDigest{.bytes = release}.text().c_str(),
                static_cast<int>(kName.size()),
                kName.data(),
                static_cast<long long>(pointer.sequence));
    if (kOther && !everyone) {
        std::fprintf(stderr,
                     "rawframe-build: this game is for folders exported with engine %s, so export it again for its "
                     "players. %.*s itself stays at a game of engine %s, for the folders of 0.14.0 and before.\n",
                     kNow.c_str(),
                     static_cast<int>(kName.size()),
                     kName.data(),
                     kThen.c_str());
    } else if (kOther) {
        std::fprintf(stderr,
                     "rawframe-build: warning: folders of 0.14.0 and before take this game of engine %s too, and may "
                     "not start it; the one before it was built by %s\n",
                     kNow.c_str(),
                     kThen.c_str());
    }
    return 0;
}

/// The key in the file at `path`, or none, said why.
std::optional<rawframe::build::PublisherKey> keyAt(const std::filesystem::path& path) {
    auto key = rawframe::build::readPublisherKey(readText(path));
    if (!key.has_value()) {
        print(key.error());
        return std::nullopt;
    }
    return std::move(*key);
}

int release(const std::filesystem::path& mirror,
            const std::filesystem::path& recordPath,
            std::string_view version,
            std::string_view channelName,
            const std::filesystem::path& keyPath) {
    const auto kChannel = rawframe::release::channelNamed(channelName);
    const std::string kRecordText = readText(recordPath);
    const auto kRecord = rawframe::content::readComposition(kRecordText);
    const auto kKey = keyAt(keyPath);
    if (!kChannel.has_value() || !kRecord.has_value() || !kKey.has_value()) {
        std::fputs("rawframe-build: release: a channel (stable, beta, nightly), a CompositionRecord, and a key\n",
                   stderr);
        return 1;
    }
    const rawframe::base::Sha256Digest kId = rawframe::content::compositionIdOf(kRecordText);
    std::error_code error;
    std::filesystem::create_directories((mirror / rawframe::content::compositionPathOf(kId)).parent_path(), error);
    std::ofstream{mirror / rawframe::content::compositionPathOf(kId), std::ios::binary} << kRecordText;
    const std::string& kSubject = kRecord->game.subject;
    std::optional<rawframe::release::ChannelPointer> before;
    if (!lastPointer(mirror, kSubject, rawframe::release::nameOf(*kChannel), before)) {
        return 1;
    }
    const rawframe::release::ReleaseRecord kRelease{
        .subject = kSubject,
        .version = std::string{version},
        .createdAt = unixNow(),
        .artifacts = {rawframe::release::Artifact{.platform = "any",
                                                  .mediaType = std::string{rawframe::release::kCompositionMediaType},
                                                  .size = kRecordText.size(),
                                                  .digest = kId}},
        .receipts = {},
        .predecessor = before.has_value() ? std::optional{before->release} : std::nullopt};
    const auto kText = rawframe::release::writeRelease(kRelease);
    if (!kText.has_value()) {
        print(kText.error());
        return 1;
    }
    const rawframe::base::Sha256Digest kReleaseId = rawframe::release::releaseIdOf(*kText);
    if (!publish(mirror, rawframe::content::releasePathOf(kReleaseId), *kText, *kKey)) {
        return 1;
    }
    return point(mirror, kSubject, *kChannel, kReleaseId, *kKey, false);
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 7 && std::string_view{argv[1]} == "release") {
        return release(argv[2], argv[3], argv[4], argv[5], argv[6]);
    }
    const bool kEveryone = argc == 8 && std::string_view{argv[7]} == "--everyone";
    if ((argc == 7 || kEveryone) && std::string_view{argv[1]} == "point") {
        const auto kChannel = rawframe::release::channelNamed(argv[4]);
        const auto kRelease = rawframe::content::ContentDigest::parse(argv[5]);
        const auto kKey = keyAt(argv[6]);
        if (!kChannel.has_value() || !kRelease.has_value() || !kKey.has_value()) {
            std::fputs("rawframe-build: point: a channel (stable, beta, nightly), a Release digest, and a key\n",
                       stderr);
            return 1;
        }
        return point(argv[2], argv[3], *kChannel, kRelease->bytes, *kKey, kEveryone);
    }
    if (argc == 4 && std::string_view{argv[1]} == "key") {
        return makeKey(argv[2], argv[3]);
    }
    if (argc == 4 && std::string_view{argv[1]} == "install") {
        return install(argv[2], argv[3]);
    }
    if (argc >= 6 && std::string_view{argv[1]} == "compose") {
        return compose(argv[2], argv[3], argv[4], argv[5], std::span{argv + 6, argv + argc});
    }
    if (argc != 10 && argc != 11) {
        std::fputs("usage: rawframe-build <cooked> <output> <subject> <version> <platform> <architecture> <side> "
                   "<configuration> <profile> [<key>]\n"
                   "       rawframe-build key <publisher> <directory>\n"
                   "       rawframe-build install <build> <library>\n"
                   "       rawframe-build compose <library> <game root> <profile> <record> "
                   "[<package root> | --mod <mod root>]...\n"
                   "       rawframe-build release <mirror> <record> <version> <channel> <key>\n"
                   "       rawframe-build point <mirror> <subject> <channel> <release> <key> [--everyone]\n",
                   stderr);
        return 2;
    }
    std::optional<rawframe::build::PublisherKey> signer;
    if (argc == 11) {
        auto key = rawframe::build::readPublisherKey(readText(argv[10]));
        if (!key.has_value()) {
            print(key.error());
            return 1;
        }
        signer = std::move(*key);
    }
    const rawframe::build::BuildRequest kRequest{.cooked = argv[1],
                                                 .output = argv[2],
                                                 .identity = {.subject = argv[3],
                                                              .version = argv[4],
                                                              .engine = RAWFRAME_ENGINE_VERSION,
                                                              .platform = argv[5],
                                                              .architecture = argv[6],
                                                              .side = argv[7],
                                                              .configuration = argv[8],
                                                              .profile = argv[9]},
                                                 .signer = signer.has_value() ? &*signer : nullptr};
    const auto kReport = rawframe::build::packBuild(kRequest);
    if (!kReport.has_value()) {
        print(kReport.error());
        return 1;
    }
    const rawframe::content::ContentDigest kRoot{.bytes = kReport->root};
    std::printf("build %s, manifest %s, %zu resources, %zu blobs written, %zu reused\n",
                kRoot.text().c_str(),
                kReport->manifest.text().c_str(),
                kReport->resources,
                kReport->blobsWritten,
                kReport->blobsReused);
    return 0;
}
