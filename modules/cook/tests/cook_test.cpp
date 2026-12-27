// Cooking: sidecar identity, content-addressed artifacts a
// content store reads back verified, a cache keyed on every input (the tool
// included) that is verified before it is trusted, double cooks that catch
// a nondeterministic importer, and nothing published unless nothing failed.

#include "fixture.h"
#include "rawframe/animation/clip.h"
#include "rawframe/animation/graph.h"
#include "rawframe/animation/mask.h"
#include "rawframe/animation/resources.h"
#include "rawframe/animation/skeleton.h"
#include "rawframe/audio/decode.h"
#include "rawframe/content/manifest.h"
#include "rawframe/content/store.h"
#include "rawframe/cook/animation.h"
#include "rawframe/cook/audio.h"
#include "rawframe/cook/cook.h"
#include "rawframe/cook/errors.h"
#include "rawframe/cook/font.h"
#include "rawframe/cook/game.h"
#include "rawframe/cook/importers.h"
#include "rawframe/cook/kest.h"
#include "rawframe/cook/material.h"
#include "rawframe/cook/mesh.h"
#include "rawframe/cook/mod.h"
#include "rawframe/cook/scene.h"
#include "rawframe/cook/text.h"
#include "rawframe/cook/texture.h"
#include "rawframe/kest_library/library.h"
#include "rawframe/localization/table.h"
#include "rawframe/material/canvas.h"
#include "rawframe/material/material.h"
#include "rawframe/material/post_process.h"
#include "rawframe/mesh/errors.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/test/test.h"
#include "rawframe/texture/texture.h"
#include "rawframe/world_kest/cooked_game.h"
#include "rawframe/world_kest/cooked_mod.h"
#include "rawframe/world_kest/loading_picture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace rawframe;
using namespace rawframe::cook;

using namespace rawframe::cook_fixture;

RAWFRAME_TEST(SourcesCookIntoVerifiedArtifacts) {
    const Project kProject;
    const CookReport kFirst = kProject.cook();
    RAWFRAME_EXPECT(kFirst.cooked == 2 && kFirst.reused == 0 && kFirst.failures.empty());
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value() && kManifest->size() == 2);
    if (!kManifest.has_value() || kManifest->size() != 2) {
        return;
    }
    // In resource order: the Opus tone, then the WAVE tone; each object's
    // bytes are exactly what the manifest says.
    const content::ManifestEntry& opus = (*kManifest)[0];
    const content::ManifestEntry& wave = (*kManifest)[1];
    RAWFRAME_EXPECT(opus.representation.text() == "rawframe.audio.opus" && opus.type == kSoundClipType);
    RAWFRAME_EXPECT(wave.representation.text() == "rawframe.audio.wave" && wave.type == kSoundClipType);
    for (const content::ManifestEntry& each : *kManifest) {
        const std::string kBytes = readText(kProject.output / each.locator);
        RAWFRAME_EXPECT(kBytes.size() == each.byteLength &&
                        content::ContentDigest::of(std::as_bytes(std::span{kBytes.data(), kBytes.size()})) ==
                            each.digest &&
                        each.locator == "objects/" + each.digest.text().substr(7));
    }
    const std::string kReceipt = readText(kProject.output / "cook.receipt");
    RAWFRAME_EXPECT(kReceipt.find("\"failures\": 0") != std::string::npos &&
                    kReceipt.find("\"determinism\": \"double_cook\"") != std::string::npos);
    // The receipt names the manifest beside it by digest.
    const std::string kManifestRead = readText(kProject.output / "content.manifest");
    const std::string kNamed =
        "\"manifest\": \"" +
        content::ContentDigest::of(std::as_bytes(std::span{kManifestRead.data(), kManifestRead.size()})).text() + "\"";
    RAWFRAME_EXPECT(kReceipt.find(kNamed) != std::string::npos);

    // Again: everything from the cache, and the same manifest byte for byte.
    const std::string kManifestText = readText(kProject.output / "content.manifest");
    const CookReport kAgain = kProject.cook();
    RAWFRAME_EXPECT(kAgain.cooked == 0 && kAgain.reused == 2 && kAgain.failures.empty());
    RAWFRAME_EXPECT(readText(kProject.output / "content.manifest") == kManifestText);
    // Another tool reuses nothing another made, unless the importer says what
    // it is made of: then that alone counts. Each of the engine's does.
    RAWFRAME_EXPECT(kProject.cook(2).cooked == 2);
    std::vector<Importer> importers = engineImporters();
    RAWFRAME_EXPECT(std::ranges::none_of(importers, [](const Importer& each) {
        return each.madeOf.size() != 64;
    }));
    const auto kCookedBy = [&](std::uint8_t tool) {
        base::Sha256Digest toolchain{};
        toolchain[0] = std::byte{tool};
        const auto kReport = cookSources({.sources = kProject.sources,
                                          .output = kProject.output,
                                          .cache = kProject.cache,
                                          .importers = importers,
                                          .toolchain = toolchain});
        return kReport.has_value() ? kReport->cooked : 99;
    };
    RAWFRAME_EXPECT(kCookedBy(1) == 2 && kCookedBy(2) == 0);
    for (Importer& each : importers) {
        each.madeOf = "another";
    }
    RAWFRAME_EXPECT(kCookedBy(2) == 2);
}

RAWFRAME_TEST(ACookToldEachSourceStopsWhereItIsToldToPublishingNothing) {
    const Project kProject;
    std::vector<std::string> told;
    std::size_t counted = 0;
    const auto kTell = [&](const CookStep& step) {
        told.emplace_back(step.source);
        counted = step.count;
        return true;
    };
    const CookReport kWhole = kProject.cook(1, std::nullopt, kTell);
    RAWFRAME_EXPECT(!kWhole.stopped && kWhole.cooked == 2 && told.size() == 2 && counted == 2);
    const std::string kManifest = readText(kProject.output / "content.manifest");
    const std::string kReceipt = readText(kProject.output / "cook.receipt");
    // Stopped before its second source by another tool, whose artifacts
    // would differ: the manifest and receipt are the last cook's.
    const CookReport kStopped = kProject.cook(2, std::nullopt, [](const CookStep& step) {
        return step.index == 0;
    });
    RAWFRAME_EXPECT(kStopped.stopped && kStopped.cooked == 1 && kStopped.failures.empty());
    RAWFRAME_EXPECT(readText(kProject.output / "content.manifest") == kManifest &&
                    readText(kProject.output / "cook.receipt") == kReceipt);
    // Stopped before any: nothing cooked.
    RAWFRAME_EXPECT(kProject
                        .cook(3,
                              std::nullopt,
                              [](const CookStep&) {
                                  return false;
                              })
                        .cooked == 0);
}

RAWFRAME_TEST(TheCacheIsKeyedOnEveryInputAndVerified) {
    const Project kProject;
    static_cast<void>(kProject.cook());
    const fs::path kObjects = kProject.output / "objects";
    writeText(kObjects / "notes", "x");
    // A setting changed: that source again, the other reused.
    writeText(kProject.sources / "sounds" / "tone.ogg.rfmeta",
              sidecar(kToneId, "\"tier\": \"opus\",\n    \"bitrate\": 32000"));
    const CookReport kChanged = kProject.cook();
    RAWFRAME_EXPECT(kChanged.cooked == 1 && kChanged.reused == 1);
    // A source changed: that one again.
    fs::copy_file(fs::path{RAWFRAME_COOK_DATA} / "tone.ogg",
                  kProject.sources / "sounds" / "tone.mp3",
                  fs::copy_options::overwrite_existing);
    const CookReport kEdited = kProject.cook();
    RAWFRAME_EXPECT(kEdited.cooked == 1 && kEdited.reused == 1);
    // Every object of the output an hour old, the first cook's again asked for:
    // another cook ends while that one is at work, and deletes none of what it
    // found there, but all that no one names. Another's file stays.
    const auto kAge = [&] {
        for (const auto& each : fs::directory_iterator{kObjects}) {
            fs::last_write_time(each.path(), fs::file_time_type::clock::now() - std::chrono::hours{2});
        }
    };
    const auto kMany = [&] {
        return std::ranges::distance(fs::directory_iterator{kObjects});
    };
    RAWFRAME_EXPECT(kMany() == 5);
    kAge();
    const std::string kSettings = readText(kProject.sources / "sounds" / "tone.ogg.rfmeta");
    writeText(kProject.sources / "sounds" / "tone.ogg.rfmeta", sidecar(kToneId, "\"tier\": \"opus\""));
    std::vector<Importer> importers = {audioImporter()};
    const auto kOuter = cookSources({.sources = kProject.sources,
                                     .output = kProject.output,
                                     .cache = kProject.cache,
                                     .importers = importers,
                                     .step = [&](const CookStep& step) {
                                         if (step.index == 1) {
                                             writeText(kProject.sources / "sounds" / "tone.ogg.rfmeta", kSettings);
                                             fs::copy_file(fs::path{RAWFRAME_COOK_DATA} / "tone.mp3",
                                                           kProject.sources / "sounds" / "tone.mp3",
                                                           fs::copy_options::overwrite_existing);
                                             static_cast<void>(kProject.cook());
                                         }
                                         return true;
                                     }});
    const auto kNamed = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kOuter.has_value() && kNamed.has_value() && std::ranges::all_of(*kNamed, [&](const auto& each) {
                        return fs::exists(kProject.output / each.locator);
                    }));
    // Two changed cooks later, what no cook has found there for an hour is gone.
    static_cast<void>(kProject.cook());
    kAge();
    fs::copy_file(fs::path{RAWFRAME_COOK_DATA} / "tone.ogg",
                  kProject.sources / "sounds" / "tone.mp3",
                  fs::copy_options::overwrite_existing);
    static_cast<void>(kProject.cook());
    RAWFRAME_EXPECT(kMany() == 4 && fs::exists(kObjects / "notes"));
    // Every cached object corrupted: none is trusted, all are cooked anew.
    for (const auto& object : fs::directory_iterator{kProject.cache / "objects"}) {
        writeText(object.path(), "corrupt");
    }
    const CookReport kCorrupt = kProject.cook();
    RAWFRAME_EXPECT(kCorrupt.cooked == 2 && kCorrupt.reused == 0 && kCorrupt.failures.empty());
}

RAWFRAME_TEST(ACacheIsHeldToItsBoundOldestUseFirst) {
    const Project kProject;
    static_cast<void>(kProject.cook());
    const auto kCook = [&kProject](std::uintmax_t most) {
        static const std::array<Importer, 1> kImporters = {audioImporter()};
        base::Sha256Digest toolchain{};
        toolchain[0] = std::byte{1};
        return *cookSources(CookRequest{.sources = kProject.sources,
                                        .output = kProject.output,
                                        .cache = kProject.cache,
                                        .cacheBytes = most,
                                        .importers = kImporters,
                                        .toolchain = toolchain});
    };
    std::uintmax_t held = 0;
    for (const auto& each : fs::recursive_directory_iterator{kProject.cache}) {
        held += each.is_regular_file() ? each.file_size() : 0;
    }
    // Something nobody used for a day goes before what this cook reads.
    writeText(kProject.cache / "objects" / "old", std::string(100, 'x'));
    fs::last_write_time(kProject.cache / "objects" / "old", fs::file_time_type::clock::now() - std::chrono::hours{24});
    RAWFRAME_EXPECT(kCook(held).reused == 2 && !fs::exists(kProject.cache / "objects" / "old"));
    RAWFRAME_EXPECT(kCook(0).reused == 2 && kCook(held).cooked == 2);
}

RAWFRAME_TEST(NoPartOfAFileOutlivesItsCook) {
    const Project kProject;
    static_cast<void>(kProject.cook());
    // One left by a cook that was ended goes; one of a cook at work stays.
    const fs::path kObjects = kProject.output / "objects";
    writeText(kObjects / "ended.1.part", "x");
    fs::last_write_time(kObjects / "ended.1.part", fs::file_time_type::clock::now() - std::chrono::hours{2});
    writeText(kObjects / "working.2.part", "x");
    static_cast<void>(kProject.cook());
    RAWFRAME_EXPECT(!fs::exists(kObjects / "ended.1.part") && fs::exists(kObjects / "working.2.part"));
    fs::remove(kObjects / "working.2.part");
    // Where a file cannot be put in its place, its part goes too.
    for (const auto& each : fs::directory_iterator{kObjects}) {
        const fs::path kArtifact = each.path();
        fs::remove(kArtifact);
        fs::create_directories(kArtifact / "in the way");
    }
    RAWFRAME_EXPECT(failedWith(kProject.cook(), CookError::WriteFailed));
    RAWFRAME_EXPECT(std::ranges::none_of(fs::directory_iterator{kObjects}, [](const fs::directory_entry& each) {
        return each.path().extension() == ".part";
    }));
}

namespace {

/// An importer whose source names a directory: it gathers every `.part`
/// file under it, each read through the cook, into one artifact.
result::Result<Artifact> gather(std::span<const std::byte> source, std::string_view, Reads& reads) {
    const std::string kDirectory{reinterpret_cast<const char*>(source.data()), source.size()};
    RAWFRAME_TRY_ASSIGN(const std::vector<std::string> kNames, reads.files(kDirectory, ".part"));
    std::vector<std::byte> bytes;
    for (const std::string& name : kNames) {
        RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kPart, reads.file(kDirectory + "/" + name));
        bytes.insert(bytes.end(), kPart.begin(), kPart.end());
    }
    return Artifact{.type = kSoundClipType,
                    .representation = *content::RepresentationId::parse("rawframe.audio.wave"),
                    .bytes = std::move(bytes)};
}

/// The tools `test.gather` says it runs besides the cook.
CookReport cookGathered(const Project& project, base::Sha256Digest tools = {}) {
    const std::array<Importer, 2> kImporters = {
        audioImporter(),
        Importer{.identity = "test.gather",
                 .normalize = [](const document::Value*) -> result::Result<std::string> {
                     return std::string{};
                 },
                 .cook = &gather,
                 .tools = tools}};
    auto report = cookSources(CookRequest{
        .sources = project.sources, .output = project.output, .cache = project.cache, .importers = kImporters});
    RAWFRAME_EXPECT(report.has_value());
    return report.has_value() ? std::move(*report) : CookReport{};
}

} // namespace

RAWFRAME_TEST(WhatAnImporterReadsIsAnInputToo) {
    const Project kProject;
    writeText(kProject.sources / "bundle" / "bundle.txt", "parts");
    writeText(kProject.sources / "bundle" / "bundle.txt.rfmeta",
              sidecar("000000000000000000000000000000a3", "", "test.gather"));
    writeText(kProject.sources / "bundle" / "parts" / "a.part", "one");
    writeText(kProject.sources / "bundle" / "parts" / "b.part", "two");
    const CookReport kFirst = cookGathered(kProject);
    RAWFRAME_EXPECT(kFirst.cooked == 3 && kFirst.failures.empty());
    // The receipt names each read: the listing and both files.
    const std::string kReceipt = readText(kProject.output / "cook.receipt");
    RAWFRAME_EXPECT(kReceipt.find("\"path\": \"bundle/parts/a.part\"") != std::string::npos &&
                    kReceipt.find("\"path\": \"bundle/parts/b.part\"") != std::string::npos &&
                    kReceipt.find("\"suffix\": \".part\"") != std::string::npos);
    RAWFRAME_EXPECT(cookGathered(kProject).reused == 3);
    // The tools the importer runs changed: the bundle again; the same
    // tools again, nothing.
    base::Sha256Digest tools{};
    tools[0] = std::byte{1};
    const CookReport kTooled = cookGathered(kProject, tools);
    RAWFRAME_EXPECT(kTooled.cooked == 1 && kTooled.reused == 2);
    RAWFRAME_EXPECT(cookGathered(kProject, tools).reused == 3);
    RAWFRAME_EXPECT(cookGathered(kProject).reused == 3);

    // A part read changed: the bundle again, the sounds reused.
    writeText(kProject.sources / "bundle" / "parts" / "a.part", "uno");
    const CookReport kEdited = cookGathered(kProject);
    RAWFRAME_EXPECT(kEdited.cooked == 1 && kEdited.reused == 2);
    // A part added deeper changes the listing: again.
    writeText(kProject.sources / "bundle" / "parts" / "more" / "c.part", "three");
    RAWFRAME_EXPECT(cookGathered(kProject).cooked == 1);
    // A file the listing does not take changes nothing.
    writeText(kProject.sources / "bundle" / "parts" / "notes.txt", "unread");
    RAWFRAME_EXPECT(cookGathered(kProject).reused == 3);
    // A part removed: again, from what is there.
    fs::remove(kProject.sources / "bundle" / "parts" / "b.part");
    RAWFRAME_EXPECT(cookGathered(kProject).cooked == 1);

    // Nothing outside the sources is read, by `..` or from the root.
    for (const std::string_view kOutside : {"../..", "/tmp", ""}) {
        writeText(kProject.sources / "bundle" / "bundle.txt", kOutside);
        const CookReport kRefused = cookGathered(kProject);
        RAWFRAME_EXPECT(failedWith(kRefused, CookError::BadRead));
    }
}

namespace {

/// An importer whose source is lines of `name=text`: each line a subasset
/// `part/<name>` of the text, the source's own resource the last byte of
/// each part's identity, in order.
result::Result<Artifact> split(std::span<const std::byte> source, std::string_view, Reads& reads) {
    std::string_view text{reinterpret_cast<const char*>(source.data()), source.size()};
    Artifact made{.type = kSoundClipType, .representation = *content::RepresentationId::parse("test.split")};
    while (!text.empty()) {
        const std::string_view kLine = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), kLine.size() + 1));
        const std::size_t kEquals = kLine.find('=');
        const std::string kKey = "part/" + std::string{kLine.substr(0, kEquals)};
        RAWFRAME_TRY_ASSIGN(const content::ResourceId kPart, reads.subasset(kKey));
        made.bytes.push_back(static_cast<std::byte>(kPart.value.low));
        const auto kText = std::as_bytes(std::span{kLine.substr(kEquals + 1)});
        made.subassets.push_back(Subasset{.key = kKey,
                                          .type = kSoundClipType,
                                          .representation = *content::RepresentationId::parse("test.part"),
                                          .bytes = {kText.begin(), kText.end()}});
    }
    std::ranges::sort(made.subassets, {}, &Subasset::key);
    return made;
}

CookReport cookSplit(const Project& project) {
    static const std::array<Importer, 2> kImporters = {
        audioImporter(),
        Importer{.identity = "test.split",
                 .normalize = [](const document::Value*) -> result::Result<std::string> {
                     return std::string{};
                 },
                 .cook = &split}};
    auto report = cookSources(CookRequest{
        .sources = project.sources, .output = project.output, .cache = project.cache, .importers = kImporters});
    RAWFRAME_EXPECT(report.has_value());
    return report.has_value() ? std::move(*report) : CookReport{};
}

std::string splitSidecar(std::string_view subassets) {
    return "{\n  \"schema\": 1,\n  \"resourceId\": \"000000000000000000000000000000b0\",\n  \"importer\": "
           "\"test.split\",\n  \"subassets\": {\n" +
           std::string{subassets} + "\n  }\n}\n";
}

} // namespace

RAWFRAME_TEST(ASourcesSubassetsAreResourcesItsSidecarNames) {
    const Project kProject;
    writeText(kProject.sources / "parts.txt", "left=one\nright=two");
    // A subasset the sidecar does not map is refused by its key: a cook
    // never gives an identity.
    writeText(kProject.sources / "parts.txt.rfmeta",
              splitSidecar("    \"part/left\": \"000000000000000000000000000000b1\""));
    const CookReport kUnmapped = cookSplit(kProject);
    RAWFRAME_EXPECT(failedWith(kUnmapped, CookError::UnmappedSubasset));
    RAWFRAME_EXPECT(std::ranges::any_of(kUnmapped.failures, [](const result::Error& each) {
        return std::ranges::any_of(each.context(), [](const result::ContextField& field) {
            return field.value == "part/right";
        });
    }));
    RAWFRAME_EXPECT(!fs::exists(kProject.output / "content.manifest"));

    // Mapped, each is a resource of its own, and a key the source no longer
    // has keeps its identity unused. The project's sounds were left before.
    writeText(kProject.sources / "parts.txt.rfmeta",
              splitSidecar("    \"part/gone\": \"000000000000000000000000000000b9\",\n"
                           "    \"part/left\": \"000000000000000000000000000000b1\",\n"
                           "    \"part/right\": \"000000000000000000000000000000b2\""));
    const CookReport kCooked = cookSplit(kProject);
    RAWFRAME_EXPECT(kCooked.failures.empty() && kCooked.cooked == 3 && kCooked.reused == 0);
    const auto kRead = [&kProject](std::string_view id) {
        const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
        RAWFRAME_EXPECT(kManifest.has_value());
        const auto kFound = std::ranges::find(
            *kManifest, content::ResourceId{base::parseBits128Hex(id).value}, &content::ManifestEntry::id);
        return kFound == kManifest->end() ? std::string{} : readText(kProject.output / kFound->locator);
    };
    RAWFRAME_EXPECT(kRead("000000000000000000000000000000b1") == "one" &&
                    kRead("000000000000000000000000000000b2") == "two" &&
                    kRead("000000000000000000000000000000b9").empty());
    const std::string kOwn = kRead("000000000000000000000000000000b0");
    RAWFRAME_EXPECT(kOwn == "\xb1\xb2");
    RAWFRAME_EXPECT(readText(kProject.output / "cook.receipt").find("\"subasset\": \"part/right\"") !=
                    std::string::npos);

    // Reused whole from the cache, subassets too.
    RAWFRAME_EXPECT(cookSplit(kProject).reused == 3);
    fs::remove_all(kProject.output);
    RAWFRAME_EXPECT(cookSplit(kProject).reused == 3 && kRead("000000000000000000000000000000b2") == "two");

    // Reordered in the source, each part keeps its identity.
    writeText(kProject.sources / "parts.txt", "right=two\nleft=one");
    RAWFRAME_EXPECT(cookSplit(kProject).failures.empty() && kRead("000000000000000000000000000000b1") == "one");

    // The map changed: cooked again, what names the parts following it.
    writeText(kProject.sources / "parts.txt.rfmeta",
              splitSidecar("    \"part/left\": \"000000000000000000000000000000b1\",\n"
                           "    \"part/right\": \"000000000000000000000000000000b3\""));
    const CookReport kRemapped = cookSplit(kProject);
    RAWFRAME_EXPECT(kRemapped.cooked == 1 && kRead("000000000000000000000000000000b3") == "two");

    // A subasset claiming another source's resource is refused.
    writeText(kProject.sources / "parts.txt.rfmeta",
              splitSidecar("    \"part/left\": \"000000000000000000000000000000b1\",\n"
                           "    \"part/right\": \"" +
                           kToneId + "\""));
    RAWFRAME_EXPECT(failedWith(cookSplit(kProject), CookError::DuplicateResource));

    // A map that is not one refuses the sidecar: a key without a family,
    // keys out of order, an identity twice or the source's own.
    for (const std::string_view kBad : {"    \"left\": \"000000000000000000000000000000b1\"",
                                        "    \"part/right\": \"000000000000000000000000000000b2\",\n"
                                        "    \"part/left\": \"000000000000000000000000000000b1\"",
                                        "    \"part/left\": \"000000000000000000000000000000b1\",\n"
                                        "    \"part/right\": \"000000000000000000000000000000b1\"",
                                        "    \"part/left\": \"000000000000000000000000000000b0\"",
                                        "    \"part/left\": \"00000000000000000000000000000000\""}) {
        writeText(kProject.sources / "parts.txt.rfmeta", splitSidecar(kBad));
        RAWFRAME_EXPECT(failedWith(cookSplit(kProject), CookError::BadSidecar));
    }
}

RAWFRAME_TEST(AuthoringToolingGivesUnmappedSubassetsTheirIdentities) {
    const Project kProject;
    writeText(kProject.sources / "parts.txt", "left=one\nright=two\nup=three");
    writeText(kProject.sources / "parts.txt.rfmeta",
              splitSidecar("    \"part/gone\": \"000000000000000000000000000000b9\",\n"
                           "    \"part/left\": \"000000000000000000000000000000b1\""));
    writeText(kProject.sources / "broken.txt", "x=y");
    writeText(kProject.sources / "broken.txt.rfmeta", "{\n  \"schema\": 2\n}\n");
    static const std::array<Importer, 2> kImporters = {
        audioImporter(),
        Importer{.identity = "test.split",
                 .normalize = [](const document::Value*) -> result::Result<std::string> {
                     return std::string{};
                 },
                 .cook = &split}};
    std::uint64_t next = 0xc0;
    const auto kFresh = [&next] {
        return content::ResourceId{base::Bits128{.high = 0, .low = next++}};
    };
    const auto kMapped = mapSubassets(kProject.sources, kImporters, kFresh);
    RAWFRAME_EXPECT(kMapped.has_value());
    if (!kMapped.has_value()) {
        return;
    }
    // The parts sidecar gained its two unmapped keys, in key order; the
    // broken one is a failure, left as it was; the sounds needed nothing.
    RAWFRAME_EXPECT(kMapped->written.size() == 1 && kMapped->written[0].first == "parts.txt.rfmeta" &&
                    kMapped->written[0].second == (std::vector<std::string>{"part/right", "part/up"}));
    RAWFRAME_EXPECT(kMapped->failures.size() == 1);
    RAWFRAME_EXPECT(readText(kProject.sources / "broken.txt.rfmeta") == "{\n  \"schema\": 2\n}\n");
    const auto kSidecar = content::readSidecar(readText(kProject.sources / "parts.txt.rfmeta"));
    RAWFRAME_EXPECT(kSidecar.has_value() && kSidecar->subassets.size() == 4);
    if (kSidecar.has_value()) {
        // What was mapped keeps its identity, and what the source no longer
        // has stays.
        RAWFRAME_EXPECT(kSidecar->subassets.at("part/left").value.low == 0xb1 &&
                        kSidecar->subassets.at("part/gone").value.low == 0xb9);
        RAWFRAME_EXPECT(kSidecar->subassets.at("part/right").value.low == 0xc0 &&
                        kSidecar->subassets.at("part/up").value.low == 0xc1);
        RAWFRAME_EXPECT(content::writeSidecar(*kSidecar) == readText(kProject.sources / "parts.txt.rfmeta"));
    }
    // Nothing more to give.
    const auto kAgain = mapSubassets(kProject.sources, kImporters, kFresh);
    RAWFRAME_EXPECT(kAgain.has_value() && kAgain->written.empty());
    // And the source cooks.
    fs::remove(kProject.sources / "broken.txt.rfmeta");
    RAWFRAME_EXPECT(cookSplit(kProject).failures.empty());
}

RAWFRAME_TEST(OneSourceIsMappedAloneWhereNamed) {
    // An import maps what it brought: the source named is mapped,
    // and another, broken here, is not even read.
    const Project kProject;
    writeText(kProject.sources / "props/parts.txt", "left=one\nright=two");
    writeText(kProject.sources / "props/parts.txt.rfmeta",
              splitSidecar("    \"part/left\": \"000000000000000000000000000000b1\""));
    writeText(kProject.sources / "broken.txt", "x=y");
    writeText(kProject.sources / "broken.txt.rfmeta", "{\n  \"schema\": 2\n}\n");
    static const std::array<Importer, 1> kImporters = {
        Importer{.identity = "test.split",
                 .normalize = [](const document::Value*) -> result::Result<std::string> {
                     return std::string{};
                 },
                 .cook = &split}};
    std::uint64_t next = 0xd0;
    const auto kFresh = [&next] {
        return content::ResourceId{base::Bits128{.high = 0, .low = next++}};
    };
    const auto kMapped = mapSubassets(kProject.sources, kImporters, kFresh, std::string{"props/parts.txt"});
    RAWFRAME_EXPECT(kMapped.has_value() && kMapped->failures.empty() && kMapped->written.size() == 1 &&
                    kMapped->written[0].first == "props/parts.txt.rfmeta" &&
                    kMapped->written[0].second == (std::vector<std::string>{"part/right"}));
    // A source that is not there maps nothing.
    const auto kNone = mapSubassets(kProject.sources, kImporters, kFresh, std::string{"props/gone.txt"});
    RAWFRAME_EXPECT(kNone.has_value() && kNone->failures.empty() && kNone->written.empty());
}

RAWFRAME_TEST(AKestProjectCooksIntoItsFiles) {
    const Project kProject;
    const fs::path kGame = kProject.sources / "game";
    writeText(kGame / "kest.project", "project shots\nsource .\nsource ../../modules/kest_library/kest\n");
    writeText(kGame / "kest.project.rfmeta", sidecar("000000000000000000000000000000a4", "", "rawframe.kest"));
    writeText(kGame / "shots.kest", "module shots\n\nimport rawframe.world\nimport rules.score\n\nfn fire() {\n}\n");
    writeText(kGame / "rules" / "score.kest", "module rules.score\n\nfn add() {\n}\n");
    writeText(kGame / "notes.txt", "not Kest");
    static const std::array<Importer, 2> kImporters = {audioImporter(), kestImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    RAWFRAME_EXPECT(kCook().cooked == 3);
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    if (!kManifest.has_value()) {
        return;
    }
    const auto kEntry = std::ranges::find(
        *kManifest, content::ResourceTypeId{kest_library::kGameSourcesType}, &content::ManifestEntry::type);
    RAWFRAME_EXPECT(kEntry != kManifest->end());
    if (kEntry == kManifest->end()) {
        return;
    }
    // Its own two files, the notes and the library left out, and they
    // compile with the engine's library alone.
    const auto kFiles = kest_library::readGameSources(readText(kProject.output / kEntry->locator));
    RAWFRAME_EXPECT(kFiles.has_value() && kFiles->size() == 2 && (*kFiles)[0].path == "rules/score.kest" &&
                    (*kFiles)[1].path == "shots.kest");
    RAWFRAME_EXPECT(kFiles.has_value() && kest_library::compile("shots.kest", *kFiles, {}).has_value());

    // A file changed or added: the project again.
    writeText(kGame / "rules" / "score.kest", "module rules.score\n\nfn add() {\n}\n\nfn take() {\n}\n");
    RAWFRAME_EXPECT(kCook().cooked == 1);
    writeText(kGame / "more.kest", "module more\n");
    RAWFRAME_EXPECT(kCook().cooked == 1);
    RAWFRAME_EXPECT(kCook().reused == 3);
    // Settings are refused.
    writeText(kGame / "kest.project.rfmeta",
              sidecar("000000000000000000000000000000a4", "\"entry\": \"shots.kest\"", "rawframe.kest"));
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadSidecar));
}

/// A bitmap a pixel high.
static std::string wideImage(std::uint32_t width) {
    const std::uint32_t kRow = ((width * 3) + 3) / 4 * 4;
    std::string made = "BM";
    const auto kPut = [&made](std::uint32_t value, std::size_t bytes) {
        for (std::size_t at = 0; at < bytes; ++at) {
            made.push_back(static_cast<char>((value >> (8 * at)) & 0xFFU));
        }
    };
    for (const std::uint32_t kField : {54 + kRow, 0U, 54U, 40U, width, 1U}) {
        kPut(kField, 4);
    }
    kPut(1, 2);
    kPut(24, 2);
    for (const std::uint32_t kField : {0U, kRow, 2835U, 2835U, 0U, 0U}) {
        kPut(kField, 4);
    }
    return made + std::string(kRow, '\x7F');
}

RAWFRAME_TEST(AGameCooksWithEverythingItNames) {
    const Project kProject;
    const fs::path kGame = kProject.sources / "runners";
    fs::copy(fs::path{RAWFRAME_SAMPLE_GAMES} / "runners", kGame, fs::copy_options::recursive);
    const std::string kSourcesId = "f9f0181057571ecd398d86d2c34a641f";
    writeText(kGame / "runners.game.rfmeta", sidecar("000000000000000000000000000000a5", "", "rawframe.game"));
    static const std::array<Importer, 11> kImporters = {animationImporter(),
                                                        audioImporter(),
                                                        canvasImporter(),
                                                        fontImporter(),
                                                        gameImporter(),
                                                        kestImporter(),
                                                        materialImporter(),
                                                        meshImporter(),
                                                        sceneImporter(),
                                                        textImporter(),
                                                        textureImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    const CookReport kFirst = kCook();
    RAWFRAME_EXPECT(kFirst.cooked == 22 && kFirst.failures.empty());
    const auto kCooked = [&kProject]() -> std::optional<world_kest::CookedGame> {
        const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
        if (!kManifest.has_value()) {
            return std::nullopt;
        }
        const auto kEntry = std::ranges::find(
            *kManifest, content::ResourceTypeId{world_kest::kCookedGameType}, &content::ManifestEntry::type);
        if (kEntry == kManifest->end()) {
            return std::nullopt;
        }
        auto read = world_kest::readCookedGame(readText(kProject.output / kEntry->locator));
        return read.has_value() ? std::optional{std::move(*read)} : std::nullopt;
    };
    const auto kGameRead = kCooked();
    RAWFRAME_EXPECT(kGameRead.has_value());
    if (!kGameRead.has_value()) {
        return;
    }
    // The text as written; the documents it names; its two scenes by
    // resource; both programs as
    // entries of the project's sources.
    RAWFRAME_EXPECT(kGameRead->text == readText(kGame / "runners.game"));
    RAWFRAME_EXPECT(kGameRead->files.size() == 7 && kGameRead->file("runners.actions") != nullptr &&
                    kGameRead->file("runners.ui") != nullptr && kGameRead->scenes.size() == 2 &&
                    kGameRead->scene("level.scene") != nullptr && kGameRead->scene("hall.scene") != nullptr &&
                    kGameRead->scene("level.scene")->scene ==
                        base::parseBits128Hex("52771075251e7361deaecf4939c72e56").value &&
                    kGameRead->file("runners.mixer") != nullptr && kGameRead->file("shot.sound") != nullptr &&
                    kGameRead->file("shot.sound")->text == readText(kGame / "shot.sound"));
    RAWFRAME_EXPECT(kGameRead->texts.size() == 2 && kGameRead->textDocument("hud.strings") != nullptr &&
                    kGameRead->textDocument("hud.strings")->document ==
                        base::parseBits128Hex("aefdab1e47c086ddf189f56bbb92c4f0").value);
    RAWFRAME_EXPECT(kGameRead->textures.size() == 3 && kGameRead->texture("runner.png") != nullptr &&
                    kGameRead->texture("runner.png")->texture ==
                        base::parseBits128Hex("2cf4e6afa86830492ee14a9e8067986a").value);
    RAWFRAME_EXPECT(kGameRead->fonts.size() == 1 && kGameRead->font("Inter-Regular.ttf") != nullptr &&
                    kGameRead->font("Inter-Regular.ttf")->font ==
                        base::parseBits128Hex("2aa68df488db49b30610fed07ae6c28f").value);
    const base::Bits128 kSources = base::parseBits128Hex(kSourcesId).value;
    RAWFRAME_EXPECT(kGameRead->programs.size() == 2 && kGameRead->program("runners.kest") != nullptr &&
                    kGameRead->program("runners.kest")->sources == kSources &&
                    kGameRead->program("sample.kest") != nullptr &&
                    kGameRead->program("sample.kest")->entry == "sample.kest");

    // What its clients hold of its sounds is told where it is too much: the
    // clips of those that do not stream, the longest first.
    auto tight = cookSources(CookRequest{.sources = kProject.sources,
                                         .output = kProject.output,
                                         .cache = kProject.cache,
                                         .importers = kImporters,
                                         .heldSoundBytes = 1000});
    RAWFRAME_EXPECT(kFirst.heldSounds.empty() && tight.has_value() && tight->failures.empty());
    const auto kHeld = tight.has_value() ? tight->heldSounds["runners/runners.game"] : CookReport::HeldSounds{};
    std::int64_t clips = 0;
    for (const auto& [kClip, kBytes] : kHeld.clips) {
        clips += kBytes;
        RAWFRAME_EXPECT(kClip != "runners/music.wav");
    }
    RAWFRAME_EXPECT(kHeld.clips.size() == 3 && clips == kHeld.bytes && clips > 1000 &&
                    std::ranges::is_sorted(kHeld.clips, std::greater{}, &std::pair<std::string, std::int64_t>::second));

    // A document it names changed: the description again, and the change
    // is in it.
    std::string sound = readText(kGame / "shot.sound");
    sound.replace(sound.find("\"maximumDistance\": 30"), 21, "\"maximumDistance\": 40");
    writeText(kGame / "shot.sound", sound);
    RAWFRAME_EXPECT(kCook().cooked == 1);
    RAWFRAME_EXPECT(kCooked().has_value() && kCooked()->file("shot.sound")->text == sound);

    // What it names must do: a program that compiles, a mixer that reads.
    const std::string kProgram = readText(kGame / "runners.kest");
    writeText(kGame / "runners.kest", kProgram + "\nfn broken( {\n");
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "runners.kest", kProgram);
    const std::string kMixer = readText(kGame / "runners.mixer");
    writeText(kGame / "runners.mixer", "{}\n");
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "runners.mixer", kMixer);
    // A sound on a bus the mixer does not have.
    std::string elsewhere = sound;
    elsewhere.replace(elsewhere.find("691c5abeb88d55ee"), 16, "0000000000000bad");
    writeText(kGame / "shot.sound", elsewhere);
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "shot.sound", sound);
    // A sound that streams a clip which is no Opus.
    const std::string kMusic = readText(kGame / "music.wav.rfmeta");
    writeText(kGame / "music.wav.rfmeta", kMusic.substr(0, kMusic.find(",\n  \"settings\"")) + "\n}\n");
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "music.wav.rfmeta", kMusic);
    // One that plays what no source here cooks to is told of: another Package may
    // bring it.
    std::string elsewhereClip = sound;
    elsewhereClip.replace(elsewhereClip.find("0ef1a81f70a113a6"), 16, "0000000000000bad");
    writeText(kGame / "shot.sound", elsewhereClip);
    const auto kForeign = kCook().soundsElsewhere;
    RAWFRAME_EXPECT(kForeign.size() == 1 && kForeign.begin()->first == "runners/runners.game" &&
                    kForeign.begin()->second == std::vector<std::string>{"0000000000000bad96a0f55dabdfc157"});
    writeText(kGame / "shot.sound", sound);
    // Two sounds of one clip: the receipt still reads, and the next cook takes the
    // game as it is.
    fs::copy_file(kGame / "shot.sound", kGame / "again.sound");
    const std::string kOnce = readText(kGame / "runners.game");
    writeText(kGame / "runners.game", kOnce + "sound 00000000000000a1 again.sound\n");
    const CookReport kTwice = kCook();
    RAWFRAME_EXPECT(kTwice.failures.empty() && kTwice.cooked == 1 && kCook().cooked == 0);
    RAWFRAME_EXPECT(document::parse(readText(kProject.output / "cook.receipt")).has_value());
    writeText(kGame / "runners.game", kOnce);
    fs::remove(kGame / "again.sound");
    // A texture whose sidecar names another importer.
    const std::string kTiles = readText(kGame / "tiles.png.rfmeta");
    std::string retyped = kTiles;
    retyped.replace(retyped.find("rawframe.texture"), 16, "rawframe.mesh");
    writeText(kGame / "tiles.png.rfmeta", retyped);
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "tiles.png.rfmeta", kTiles);
    // A project without its sidecar names no sources.
    fs::rename(kGame / "kest.project.rfmeta", kProject.base / "aside");
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    fs::rename(kProject.base / "aside", kGame / "kest.project.rfmeta");
    RAWFRAME_EXPECT(kCook().failures.empty());

    // Its text documents must make a catalog: a translated key the table
    // lacks fails the game, and its own document still cooks.
    const std::string kTurkish = readText(kGame / "hud.tr.translations");
    std::string orphan = kTurkish;
    orphan.replace(orphan.find("\"menu.play\""), 11, "\"menu.quit\"");
    writeText(kGame / "hud.tr.translations", orphan);
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "hud.tr.translations", kTurkish);
    RAWFRAME_EXPECT(kCook().failures.empty());

    // A UI document that does not read is refused, its reader's
    // reason told after the cook's.
    const std::string kUi = readText(kGame / "runners.ui");
    writeText(kGame / "runners.ui", kUi.substr(0, kUi.find("\"nodes\"")) + "\"nodes\": 3\n}\n");
    const auto kUnread = kCook();
    RAWFRAME_EXPECT(std::ranges::any_of(kUnread.failures, [](const result::Error& each) {
        return each.description().starts_with("a UI document does not read: ") &&
               each.description().size() > std::string_view{"a UI document does not read: "}.size();
    }));
    writeText(kGame / "runners.ui", kUi);
    RAWFRAME_EXPECT(kCook().failures.empty());

    // An acoustics document it names is kept as written; one that does not
    // read is refused, its reader's reason told after the cook's.
    const std::string kDescription = readText(kGame / "runners.game");
    const std::string kWalls = "{\n  \"kind\": \"audio.acoustics\",\n  \"formatVersion\": 1,\n  \"materials\": [\n"
                               "    {\n      \"id\": \"6f2a91c4d3b0e857\",\n      \"transmission\": [\n        0.5,\n"
                               "        0.25,\n        0.125\n      ]\n    }\n  ]\n}\n";
    writeText(kGame / "runners.acoustics", kWalls);
    writeText(kGame / "runners.game", kDescription + "acoustics runners.acoustics\n");
    RAWFRAME_EXPECT(kCook().failures.empty() && kCooked().has_value() &&
                    kCooked()->file("runners.acoustics") != nullptr &&
                    kCooked()->file("runners.acoustics")->text == kWalls);
    writeText(kGame / "runners.acoustics", "{}\n");
    const auto kDeaf = kCook();
    RAWFRAME_EXPECT(std::ranges::any_of(kDeaf.failures, [](const result::Error& each) {
        return each.description().starts_with("an acoustics document does not read: ") &&
               each.description().size() > std::string_view{"an acoustics document does not read: "}.size();
    }));
    writeText(kGame / "runners.game", kDescription);
    fs::remove(kGame / "runners.acoustics");
    RAWFRAME_EXPECT(kCook().failures.empty());

    // What it shows while it loads: an image of a texture line, and no other;
    // and none larger than a loading may have.
    const auto kLoadingOf = [](std::string_view image) {
        return "{\n  \"kind\": \"ui.loading\",\n  \"formatVersion\": 1,\n  \"ground\": \"#1b1420ff\",\n"
               "  \"layers\": [\n    {\n      \"name\": \"evening\",\n      \"image\": \"" +
               std::string{image} + "\"\n    }\n  ]\n}\n";
    };
    writeText(kGame / "runners.game", kDescription + "loading first.loading\n");
    writeText(kGame / "first.loading", kLoadingOf("c067c4be8ce86d12"));
    RAWFRAME_EXPECT(kCook().failures.empty() && kCooked().has_value() && kCooked()->file("first.loading") != nullptr);
    const auto kRefusedFor = [&kCook](std::string_view why) {
        return std::ranges::any_of(kCook().failures, [why](const result::Error& each) {
            return each.description().starts_with(why);
        });
    };
    writeText(kGame / "first.loading", kLoadingOf("c067c4be8ce86d13"));
    RAWFRAME_EXPECT(kRefusedFor("a loading's image is one a texture line names"));
    writeText(kGame / "first.loading", kLoadingOf("c067c4be8ce86d12"));
    // What the cook counts for an image is no less than any file of it takes.
    for (const auto& [kWide, kHigh] : {std::pair{2048U, 1024U}, std::pair{5U, 3U}, std::pair{1U, 1U}}) {
        texture::Texture exact;
        for (std::uint32_t wide = kWide, high = kHigh;; wide = std::max(wide / 2, 1U), high = std::max(high / 2, 1U)) {
            exact.levels.push_back({.width = wide,
                                    .height = high,
                                    .bytes = std::vector<std::byte>(texture::levelBytes(exact.format, wide, high))});
            if (wide == 1 && high == 1) {
                break;
            }
        }
        const auto kFile = texture::encode(exact);
        RAWFRAME_EXPECT(kFile.has_value() && kFile->size() <= world_kest::loadingImageBytes(kWide, kHigh));
    }
    const std::string kHud = readText(kGame / "hud.png");
    writeText(kGame / "hud.png", wideImage(4097));
    RAWFRAME_EXPECT(kRefusedFor("a loading's image is a picture of 4096 pixels a side at the most"));
    writeText(kGame / "hud.png", kHud);
    writeText(kGame / "runners.game", kDescription);
    fs::remove(kGame / "first.loading");
    RAWFRAME_EXPECT(kCook().failures.empty());

    // A material that samples a texture no line of the game names, a canvas's
    // or a surface's: told by its path and the texture.
    const std::string kPainted = readText(kGame / "runner.rfmaterial");
    const std::string kPaintedBy = readText(kGame / "runner.rfmaterial.rfmeta");
    for (const auto& [kFrom, kSampled, kImporter] : {std::tuple{fs::path{RAWFRAME_MATERIAL_SEEDS} / "glowing.canvas",
                                                                std::string_view{"9f822820a44af4fc"},
                                                                std::string_view{"rawframe.canvasmaterial"}},
                                                     std::tuple{fs::path{RAWFRAME_SURFACE_SEEDS} / "tiled.material",
                                                                std::string_view{"9f822820a44af4fc"},
                                                                std::string_view{"rawframe.material"}}}) {
        std::string text = readText(kFrom);
        writeText(kGame / "runner.rfmaterial", text);
        writeText(kGame / "runner.rfmaterial.rfmeta", sidecar("993372abad6940e78d690a660e31615a", "", kImporter));
        const std::string kTold = "runner.rfmaterial samples " + std::string{kSampled};
        const auto kSays = [&kTold](const result::Error& each) {
            return std::ranges::any_of(each.context(), [&kTold](const result::ContextField& field) {
                return field.value == kTold;
            });
        };
        RAWFRAME_EXPECT(std::ranges::any_of(kCook().failures, kSays));
        text.replace(text.find(kSampled), kSampled.size(), "c067c4be8ce86d12");
        writeText(kGame / "runner.rfmaterial", text);
        RAWFRAME_EXPECT(std::ranges::none_of(kCook().failures, [](const result::Error& each) {
            return each.description().starts_with("a material samples");
        }));
    }
    // The picture inside a model is the game's too, by the first half of its
    // resource. More materials than one error could name are told each.
    for (const std::string_view kPart : {"crate.gltf", "crate.gltf.rfmeta", "crate.png"}) {
        fs::copy_file(fs::path{RAWFRAME_SAMPLE_GAMES} / "plaza" / kPart, kGame / kPart);
    }
    std::string many = kDescription + "mesh 00000000000000c1 crate.gltf\n";
    const std::string kTiled = readText(fs::path{RAWFRAME_SURFACE_SEEDS} / "tiled.material");
    std::string planks = kTiled;
    planks.replace(planks.find("9f822820a44af4fc"), 16, "71cc8dbcf82d6cfa");
    writeText(kGame / "runner.rfmaterial", planks);
    writeText(kGame / "runners.game", many);
    RAWFRAME_EXPECT(kCook().failures.empty());
    std::string told;
    for (const char kEach : std::string_view{"1234"}) {
        const std::string kPath = std::string{"river_water_"} + kEach + ".rfmaterial";
        writeText(kGame / kPath, kTiled);
        writeText(kGame / (kPath + ".rfmeta"),
                  sidecar(std::string{"000000000000000000000000000000d"} + kEach, "", "rawframe.material"));
        many += std::string{"material 00000000000000d"} + kEach + " " + kPath + "\n";
        told += kPath + " samples 9f822820a44af4fc\n";
    }
    writeText(kGame / "runners.game", many);
    const CookReport kMany = kCook();
    RAWFRAME_EXPECT(kMany.failures.size() == 1 && kMany.said.size() == 1 && kMany.said.begin()->second == told);
    writeText(kGame / "runners.game", kDescription);
    for (const fs::directory_entry& kEach : fs::directory_iterator{kGame}) {
        const std::string kName = kEach.path().filename().string();
        if (kName.starts_with("river_water_") || kName.starts_with("crate.")) {
            fs::remove(kEach.path());
        }
    }
    writeText(kGame / "runner.rfmaterial", kPainted);
    writeText(kGame / "runner.rfmaterial.rfmeta", kPaintedBy);
    RAWFRAME_EXPECT(kCook().failures.empty());

    // Two sounds of one file, in a description that names its documents out
    // of their order: the file is kept once.
    fs::copy_file(kGame / "runners.mixer", kGame / "z.mixer");
    std::string twice = kDescription + "sound 00000000000000a1 shot.sound\n";
    twice.replace(twice.find("mixer runners.mixer"), 19, "mixer z.mixer");
    writeText(kGame / "runners.game", twice);
    RAWFRAME_EXPECT(kCook().failures.empty());
    const auto kShared = kCooked();
    RAWFRAME_EXPECT(kShared.has_value() && kShared->text == twice &&
                    std::ranges::count(kShared->files, "shot.sound", &world_kest::CookedGameFile::path) == 1);
    writeText(kGame / "runners.game", kDescription);
    fs::remove(kGame / "z.mixer");
    RAWFRAME_EXPECT(kCook().failures.empty());

    // A scene it names is named by its resource; one without a sidecar is
    // refused, and one that does not read is its importer's failure.
    writeText(kGame / "runners.game", readText(kGame / "runners.game") + "scene extra.scene\n");
    writeText(
        kGame / "extra.scene",
        "{\n  \"kind\": \"rawframe.scene\",\n  \"formatVersion\": 1,\n  \"schema\": {},\n  \"entities\": []\n}\n");
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kGame / "extra.scene.rfmeta", sidecar("000000000000000000000000000000a6", "", "rawframe.scene"));
    RAWFRAME_EXPECT(kCook().failures.empty() && kCooked().has_value() && kCooked()->scene("extra.scene") != nullptr);
    writeText(kGame / "extra.scene", "{}\n");
    RAWFRAME_EXPECT(!kCook().failures.empty());
}

RAWFRAME_TEST(AGameCheckedOutWithCrlfCooksToTheSame) {
    // Git may end a checkout's lines with CRLF on Windows. The game is the
    // same game: every key is met again, so nothing is cooked, and what is
    // published is the same byte for byte.
    const Project kProject;
    const fs::path kGame = kProject.sources / "runners";
    fs::copy(fs::path{RAWFRAME_SAMPLE_GAMES} / "runners", kGame, fs::copy_options::recursive);
    writeText(kGame / "runners.game.rfmeta", sidecar("000000000000000000000000000000a5", "", "rawframe.game"));
    static const std::array<Importer, 9> kImporters = {animationImporter(),
                                                       audioImporter(),
                                                       canvasImporter(),
                                                       fontImporter(),
                                                       gameImporter(),
                                                       kestImporter(),
                                                       sceneImporter(),
                                                       textImporter(),
                                                       textureImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value() && report->failures.empty());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    const CookReport kFirst = kCook();
    const std::string kManifest = readText(kProject.output / "content.manifest");
    RAWFRAME_EXPECT(kFirst.cooked > 0 && !kManifest.empty());
    std::size_t changed = 0;
    for (const auto& each : fs::recursive_directory_iterator{kGame}) {
        const std::string kText = each.is_regular_file() ? readText(each.path()) : std::string{};
        if (kText.empty() || kText.contains('\0')) {
            continue;
        }
        std::string ended;
        for (const char kEach : kText) {
            ended += kEach == '\n' ? std::string{"\r\n"} : std::string{kEach};
        }
        writeText(each.path(), ended);
        ++changed;
    }
    // Every source that is text, and every sidecar.
    RAWFRAME_EXPECT(changed > kFirst.cooked);
    const CookReport kAgain = kCook();
    RAWFRAME_EXPECT(kAgain.cooked == 0 && kAgain.reused == kFirst.cooked + kFirst.reused);
    RAWFRAME_EXPECT(readText(kProject.output / "content.manifest") == kManifest);
}

RAWFRAME_TEST(AModCooksWithTheScenesItContributes) {
    const Project kProject;
    const fs::path kMod = kProject.sources / "horde";
    const std::string kScene =
        "{\n  \"kind\": \"rawframe.scene\",\n  \"formatVersion\": 1,\n  \"schema\": {},\n  \"entities\": []\n}\n";
    const std::string kText = "target acme/raid\nmodapi >=2 <4\ncontribute enemies wave.scene\n"
                              "contribute bosses wave.scene\ncontribute enemies more.scene\n";
    writeText(kMod / "horde.mod", kText);
    writeText(kMod / "horde.mod.rfmeta", sidecar("000000000000000000000000000000b1", "", "rawframe.mod"));
    writeText(kMod / "wave.scene", kScene);
    writeText(kMod / "wave.scene.rfmeta", sidecar("000000000000000000000000000000b2", "", "rawframe.scene"));
    writeText(kMod / "more.scene", kScene);
    static const std::array<Importer, 3> kImporters = {audioImporter(), modImporter(), sceneImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    // A contributed scene without a sidecar is refused.
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kMod / "more.scene.rfmeta", sidecar("000000000000000000000000000000b3", "", "rawframe.scene"));
    const CookReport kFirst = kCook();
    RAWFRAME_EXPECT(kFirst.failures.empty());
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    if (!kManifest.has_value()) {
        return;
    }
    const auto kEntry = std::ranges::find(
        *kManifest, content::ResourceTypeId{world_kest::kCookedModType}, &content::ManifestEntry::type);
    RAWFRAME_EXPECT(kEntry != kManifest->end());
    if (kEntry == kManifest->end()) {
        return;
    }
    // Its text as written, and each scene once, by resource, whatever
    // points it is given to.
    const auto kRead = world_kest::readCookedMod(readText(kProject.output / kEntry->locator));
    RAWFRAME_EXPECT(kRead.has_value() && kRead->text == kText && kRead->scenes.size() == 2 &&
                    kRead->scene("wave.scene") != nullptr &&
                    kRead->scene("wave.scene")->scene ==
                        base::parseBits128Hex("000000000000000000000000000000b2").value &&
                    kRead->scene("more.scene") != nullptr);
    // A scene cooked by something else, and a description that does not
    // parse, are refused.
    writeText(kMod / "more.scene.rfmeta", sidecar("000000000000000000000000000000b3", "", "rawframe.text"));
    RAWFRAME_EXPECT(!kCook().failures.empty());
    writeText(kMod / "more.scene.rfmeta", sidecar("000000000000000000000000000000b3", "", "rawframe.scene"));
    writeText(kMod / "horde.mod", "target acme/raid\n");
    RAWFRAME_EXPECT(!kCook().failures.empty());
    writeText(kMod / "horde.mod", kText);
    RAWFRAME_EXPECT(kCook().failures.empty());

    // A mod with handlers names their program, which must compile from the
    // project beside it; the record names it as an entry of those sources.
    const std::string kHandled = kText + "program horde.kest\nhandle hits bounty\n";
    writeText(kMod / "horde.mod", kHandled);
    writeText(kMod / "horde.kest", "module horde\n\nfn bounty(count: i32) {\n}\n");
    RAWFRAME_EXPECT(failedWith(kCook(), CookError::BadReference));
    writeText(kMod / "kest.project", "project horde\nsource .\n");
    writeText(kMod / "kest.project.rfmeta", sidecar("000000000000000000000000000000b4", "", "rawframe.kest"));
    static const std::array<Importer, 4> kWithKest = {audioImporter(), kestImporter(), modImporter(), sceneImporter()};
    const auto kCookKest = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kWithKest});
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    RAWFRAME_EXPECT(kCookKest().failures.empty());
    const auto kWithProgram = content::readManifest(readText(kProject.output / "content.manifest"));
    const auto kModEntry = kWithProgram.has_value()
                               ? std::ranges::find(*kWithProgram,
                                                   content::ResourceTypeId{world_kest::kCookedModType},
                                                   &content::ManifestEntry::type)
                               : std::vector<content::ManifestEntry>::const_iterator{};
    const auto kProgrammed = kWithProgram.has_value() && kModEntry != kWithProgram->end()
                                 ? world_kest::readCookedMod(readText(kProject.output / kModEntry->locator))
                                 : result::Result<world_kest::CookedMod>{};
    RAWFRAME_EXPECT(kProgrammed.has_value() && kProgrammed->programs.size() == 1 &&
                    kProgrammed->programs[0].entry == "horde.kest" &&
                    kProgrammed->programs[0].sources ==
                        base::parseBits128Hex("000000000000000000000000000000b4").value);
    // A program that does not compile fails the mod.
    writeText(kMod / "horde.kest", "module horde\n\nfn bounty(count: i32 {\n}\n");
    const CookReport kBroken = kCookKest();
    RAWFRAME_EXPECT(failedWith(kBroken, CookError::BadReference));
    // Its failure names where the program is wrong, and the report holds
    // all the compiler said of that source.
    RAWFRAME_EXPECT(kBroken.failures.size() == 1 &&
                    kBroken.failures[0].description().starts_with("a program does not compile: game/horde.kest:3:"));
    RAWFRAME_EXPECT(kBroken.said.size() == 1 && kBroken.said.begin()->first.ends_with("horde.mod") &&
                    kBroken.said.begin()->second.find("error[K") != std::string::npos);
}

RAWFRAME_TEST(ASidecarsFailureNamesTheFieldAndThenTheFile) {
    const Project kProject;
    fs::create_directories(kProject.sources);
    fs::copy_file(fs::path{RAWFRAME_COOK_DATA} / "tone.ogg", kProject.sources / "a.ogg");
    const auto kPaths = [&kProject](const std::string& text) {
        writeText(kProject.sources / "a.ogg.rfmeta", text);
        const CookReport kReport = kProject.cook();
        std::vector<std::string> paths;
        for (const result::Error& failure : kReport.failures) {
            for (const result::ContextField& field : failure.context()) {
                if (field.key == "path") {
                    paths.emplace_back(field.value);
                }
            }
        }
        return paths;
    };
    using Paths = std::vector<std::string>;
    // Its importer after its settings, its schema another's, its identity
    // none.
    RAWFRAME_EXPECT(
        kPaths("{\n  \"schema\": 1,\n  \"resourceId\": \"000000000000000000000000000000b1\",\n  \"settings\": {},\n"
               "  \"importer\": \"rawframe.audio\"\n}\n") == (Paths{"$.importer", "a.ogg.rfmeta"}));
    RAWFRAME_EXPECT(kPaths("{\n  \"schema\": 2\n}\n") == (Paths{"$.schema", "a.ogg.rfmeta"}));
    RAWFRAME_EXPECT(
        kPaths("{\n  \"schema\": 1,\n  \"resourceId\": \"none\",\n  \"importer\": \"rawframe.audio\"\n}\n") ==
        (Paths{"$.resourceId", "a.ogg.rfmeta"}));
}

RAWFRAME_TEST(NothingIsPublishedUnlessNothingFailed) {
    const Project kProject;
    writeText(kProject.sources / "a.wav.rfmeta", sidecar("000000000000000000000000000000b1"));
    writeText(kProject.sources / "b.png.rfmeta", sidecar("000000000000000000000000000000b2", "", "rawframe.texture"));
    writeText(kProject.sources / "c.ogg.rfmeta", sidecar(kToneId));
    fs::copy_file(fs::path{RAWFRAME_COOK_DATA} / "tone.ogg", kProject.sources / "c.ogg");
    writeText(kProject.sources / "d.ogg.rfmeta", sidecar("000000000000000000000000000000b4", "\"tier\": \"flac\""));
    writeText(kProject.sources / "e.ogg.rfmeta", "{\n  \"schema\": 2\n}\n");
    const CookReport kReport = kProject.cook();
    RAWFRAME_EXPECT(failedWith(kReport, CookError::MissingSource) && failedWith(kReport, CookError::UnknownImporter) &&
                    failedWith(kReport, CookError::DuplicateResource) && failedWith(kReport, CookError::BadSidecar));
    RAWFRAME_EXPECT(!fs::exists(kProject.output / "content.manifest") && !fs::exists(kProject.output / "cook.receipt"));

    // An output inside the sources is refused outright.
    static const std::array<Importer, 1> kImporters = {audioImporter()};
    const auto kInside = cookSources(
        CookRequest{.sources = kProject.sources, .output = kProject.sources / "out", .importers = kImporters});
    RAWFRAME_EXPECT(!kInside.has_value() && kInside.error().code() == code(CookError::BadRequest));
}

RAWFRAME_TEST(AGltfCooksIntoAMeshWithItsBuffers) {
    const Project kProject;
    const fs::path kProps = kProject.sources / "props";
    std::string buffer;
    for (const float kValue : {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F}) {
        buffer.append(reinterpret_cast<const char*>(&kValue), sizeof(kValue));
    }
    writeText(kProps / "shard.bin", buffer);
    writeText(kProps / "shard.gltf",
              R"({"asset": {"version": "2.0"}, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}], )"
              R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], )"
              R"("buffers": [{"uri": "shard.bin", "byteLength": 36}], )"
              R"("bufferViews": [{"buffer": 0, "byteLength": 36}], )"
              R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", )"
              R"("min": [0, 0, 0], "max": [1, 1, 0]}]})");
    writeText(kProps / "shard.gltf.rfmeta", sidecar("000000000000000000000000000000a7", "", "rawframe.mesh"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), meshImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    const auto kMeshOf = [&kProject]() -> std::optional<mesh::Mesh> {
        const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
        if (!kManifest.has_value()) {
            return std::nullopt;
        }
        for (const content::ManifestEntry& each : *kManifest) {
            if (each.type.value == mesh::kMeshType && each.representation.text() == mesh::kMeshRepresentation) {
                const std::string kBytes = readText(kProject.output / each.locator);
                auto read = mesh::decode(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
                return read.has_value() ? std::optional{std::move(*read)} : std::nullopt;
            }
        }
        return std::nullopt;
    };
    RAWFRAME_EXPECT(kCook().cooked == 3);
    const auto kFirst = kMeshOf();
    RAWFRAME_EXPECT(kFirst.has_value() && kFirst->indices == (std::vector<std::uint32_t>{0, 1, 2}) &&
                    kFirst->positions[1] == (mesh::Vector3{1.0F, 0.0F, 0.0F}));
    // The buffer is an input: changed, the mesh cooks again from it.
    const float kTwo = 2.0F;
    buffer.replace(12, sizeof(kTwo), reinterpret_cast<const char*>(&kTwo), sizeof(kTwo));
    writeText(kProps / "shard.bin", buffer);
    const CookReport kEdited = kCook();
    RAWFRAME_EXPECT(kEdited.cooked == 1 && kEdited.reused == 2);
    const auto kSecond = kMeshOf();
    RAWFRAME_EXPECT(kSecond.has_value() && kSecond->positions[1] == (mesh::Vector3{2.0F, 0.0F, 0.0F}));
    // A buffer gone, or named outside the sources, fails the mesh.
    fs::rename(kProps / "shard.bin", kProject.sources / "shard.bin");
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
    std::string gltf = readText(kProps / "shard.gltf");
    gltf.replace(gltf.find("shard.bin"), 9, "../../shard.bin");
    writeText(kProps / "shard.gltf", gltf);
    const CookReport kOutside = kCook();
    RAWFRAME_EXPECT(kOutside.failures.size() == 1 && kOutside.failures[0].domain() == mesh::kMeshDomain);
}

RAWFRAME_TEST(AGltfsMaterialsAndImagesCookIntoItsSubassets) {
    const Project kProject;
    const fs::path kProps = kProject.sources / "props";
    std::string buffer;
    for (const float kValue :
         {0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F, 0.0F, 0.0F}) {
        buffer.append(reinterpret_cast<const char*>(&kValue), sizeof(kValue));
    }
    // Four numbers a vertex of the glTF's own.
    for (int number = 0; number < 12; ++number) {
        const auto kValue = static_cast<float>(number);
        buffer.append(reinterpret_cast<const char*>(&kValue), sizeof(kValue));
    }
    writeText(kProps / "tile.bin", buffer);
    fs::copy_file(fs::path{RAWFRAME_TEXTURE_DATA} / "pattern.png", kProps / "pattern.png");
    writeText(
        kProps / "tile.gltf",
        R"({"asset": {"version": "2.0"}, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}], )"
        R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1, "_LIGHT": 2}, "material": 0}]}], )"
        R"("materials": [{"name": "Tile", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, )"
        R"("roughnessFactor": 0.5}}], )"
        R"("textures": [{"source": 0}], "images": [{"name": "Pattern", "uri": "pattern.png"}], )"
        R"("buffers": [{"uri": "tile.bin", "byteLength": 108}], )"
        R"("bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 24}, )"
        R"({"buffer": 0, "byteOffset": 60, "byteLength": 48}], )"
        R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", )"
        R"("min": [0, 0, 0], "max": [1, 1, 0]}, )"
        R"({"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"}, )"
        R"({"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"}]})");
    const std::string kMaterialId = "8c41d7e2a95b4f03b6e1c9a4d7f20e58";
    const std::string kTextureId = "e2b9054fa3c84d17a6f0b8c3e1d95a42";
    const auto kSidecar = [&](const std::string& attribute, bool exact = true) {
        writeText(kProps / "tile.gltf.rfmeta",
                  "{\n  \"schema\": 1,\n  \"resourceId\": \"000000000000000000000000000000a8\",\n  \"importer\": "
                  "\"rawframe.mesh\",\n  \"settings\": {\n" +
                      std::string{exact ? "    \"exact\": true,\n" : ""} + "    \"values\": [\n      \"" + attribute +
                      "\"\n    ]\n  },\n  \"subassets\": {\n"
                      "    \"material/Tile\": \"" +
                      kMaterialId + "\",\n    \"texture/Pattern\": \"" + kTextureId + "\"\n  }\n}\n");
    };
    kSidecar("_LIGHT");
    static const std::array<Importer, 2> kImporters = {audioImporter(), meshImporter()};
    const CookRequest kRequest{
        .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters};
    const auto kReport = cookSources(kRequest);
    RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.empty());
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value() && kManifest->size() == 5);
    const auto kBytesOf = [&](std::string_view id) {
        const auto kFound = std::ranges::find(
            *kManifest, content::ResourceId{base::parseBits128Hex(id).value}, &content::ManifestEntry::id);
        RAWFRAME_EXPECT(kFound != kManifest->end());
        const std::string kText =
            kFound == kManifest->end() ? std::string{} : readText(kProject.output / kFound->locator);
        return std::vector<std::byte>{std::as_bytes(std::span{kText}).begin(), std::as_bytes(std::span{kText}).end()};
    };
    // The game knows each subasset by its resource's first half: the part
    // names its material by it, and the material its texture.
    const auto kMesh = mesh::decode(kBytesOf("000000000000000000000000000000a8"));
    RAWFRAME_EXPECT(kMesh.has_value() && kMesh->parts[0].material == 0x8c41d7e2a95b4f03ULL &&
                    kMesh->values[0].size() == 3 && kMesh->values[0][2][0] == 0x4800);
    const auto kMaterials = material::decode(kBytesOf(kMaterialId));
    const material::Material* kMaterial =
        kMaterials.has_value() ? &kMaterials->at(static_cast<std::size_t>(material::Quality::High)) : nullptr;
    RAWFRAME_EXPECT(kMaterial != nullptr && kMaterial->textures.base.id == 0xe2b9054fa3c84d17ULL &&
                    kMaterial->textures.baseColor && kMaterial->surface.specularRoughness == 0.5F);
    // Kept exact, as the sidecar says, and sRGB, since it is a color.
    const auto kTexture = texture::decode(kBytesOf(kTextureId));
    RAWFRAME_EXPECT(kTexture.has_value() && kTexture->format == texture::Format::Rgba8Srgb);
    // A picture of its own a megabyte larger for its sides alone is told, by
    // its key.
    std::string wide{"\x00\x00\x02\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x03\x02\x02\x20\x08", 18};
    wide.resize(wide.size() + (std::size_t{770} * 514 * 4));
    writeText(kProps / "pattern.png", wide);
    kSidecar("_LIGHT", false);
    const auto kTold = cookSources(kRequest);
    RAWFRAME_EXPECT(kTold.has_value() && kTold->failures.empty() && kTold->uncompressed.size() == 1 &&
                    kTold->uncompressed.begin()->first == "props/tile.gltf (texture/Pattern)" &&
                    kTold->uncompressed.begin()->second.width == 770 &&
                    kTold->uncompressed.begin()->second.height == 514);
    // Only the glTF's own attributes, as it names them.
    kSidecar("NORMAL");
    const auto kOther = cookSources(kRequest);
    RAWFRAME_EXPECT(!kOther.has_value() || !kOther->failures.empty());
}

RAWFRAME_TEST(AnimationDocumentsCookIntoResourcesOfTheirKind) {
    const Project kProject;
    const fs::path kRig = kProject.sources / "rig";
    const base::Bits128 kSkeletonId{0, 0xb1};
    const animation::Skeleton kSkeleton{
        .bones = {animation::Bone{.target = {1, 1}, .name = "root", .parent = std::nullopt, .bind = {}}}};
    const animation::Clip kClip{.skeleton = kSkeletonId,
                                .duration = 1.0,
                                .loop = animation::Loop::Loop,
                                .tracks = {animation::Track{.bone = {1, 1}, .keys = {animation::Key{}}}}};
    const animation::Graph kGraph{
        .parameters = {},
        .nodes = {animation::GraphNode{.id = 1, .node = animation::ClipNode{.clip = {0, 0xb2}}},
                  animation::GraphNode{.id = 2, .node = animation::OutputNode{.pose = {.node = 1}}}},
        .presentation = {}};
    const std::string kSkeletonText = *animation::writeSkeleton(kSkeleton);
    writeText(kRig / "body.rfanim", kSkeletonText);
    writeText(kRig / "walk.rfanim", *animation::writeClip(kClip));
    writeText(kRig / "moves.rfanim", *animation::writeGraph(kGraph));
    writeText(kRig / "body.rfanim.rfmeta", sidecar("000000000000000000000000000000b1", "", "rawframe.animation"));
    writeText(kRig / "walk.rfanim.rfmeta", sidecar("000000000000000000000000000000b2", "", "rawframe.animation"));
    writeText(kRig / "moves.rfanim.rfmeta", sidecar("000000000000000000000000000000b3", "", "rawframe.animation"));
    writeText(kRig / "whole.rfanim",
              *animation::writeMask(animation::Mask{.skeleton = kSkeletonId, .chains = {{.root = {1, 1}}}}));
    writeText(kRig / "whole.rfanim.rfmeta", sidecar("000000000000000000000000000000b4", "", "rawframe.animation"));
    static const std::array<Importer, 2> kImporters = {animationImporter(), audioImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    RAWFRAME_EXPECT(kCook().cooked == 6);
    // Each of its kind, its text as it was.
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    std::size_t kinds = 0;
    for (const content::ManifestEntry& each : kManifest.value_or(std::vector<content::ManifestEntry>{})) {
        if (each.id.value == kSkeletonId) {
            ++kinds;
            RAWFRAME_EXPECT(each.type.value == animation::kSkeletonType &&
                            each.representation.text() == animation::kSkeletonRepresentation &&
                            readText(kProject.output / each.locator) == kSkeletonText);
        }
        kinds += each.type.value == animation::kClipType || each.type.value == animation::kGraphType ||
                         each.type.value == animation::kMaskType
                     ? 1
                     : 0;
    }
    RAWFRAME_EXPECT(kinds == 4);
    // Not in its one form, or of no kind the importer knows: refused.
    writeText(kRig / "walk.rfanim", *animation::writeClip(kClip) + " ");
    writeText(kRig / "moves.rfanim", "{\"kind\": \"animation.pose\"}\n");
    RAWFRAME_EXPECT(kCook().failures.size() == 2);
}

RAWFRAME_TEST(TextDocumentsCookIntoResourcesOfTheirKind) {
    const Project kProject;
    const fs::path kText = kProject.sources / "text";
    localization::StringTable table{.sourceLocale = *localization::parseLocale("en"), .entries = {}};
    table.entries["menu.play"] = localization::SourceEntry{.message = "Play", .description = {}};
    localization::Translations turkish{
        .table = base::Bits128{0, 0xc1}, .locale = *localization::parseLocale("tr"), .entries = {}};
    turkish.entries["menu.play"] =
        localization::TranslatedEntry{.message = "Oyna", .sourceHash = localization::sourceHashOf("Play")};
    const std::string kTableText = *localization::writeStrings(table);
    const std::string kTurkishText = *localization::writeTranslations(turkish);
    writeText(kText / "menu.strings", kTableText);
    writeText(kText / "menu.tr.translations", kTurkishText);
    writeText(kText / "menu.strings.rfmeta", sidecar("000000000000000000000000000000c1", "", "rawframe.text"));
    writeText(kText / "menu.tr.translations.rfmeta", sidecar("000000000000000000000000000000c2", "", "rawframe.text"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), textImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    RAWFRAME_EXPECT(kCook().cooked == 4);
    // Each of its kind, its text as it was.
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    std::size_t kinds = 0;
    for (const content::ManifestEntry& each : kManifest.value_or(std::vector<content::ManifestEntry>{})) {
        if (each.id.value == base::Bits128{0, 0xc1}) {
            ++kinds;
            RAWFRAME_EXPECT(each.type.value == localization::kStringsType &&
                            each.representation.text() == localization::kStringsRepresentation &&
                            readText(kProject.output / each.locator) == kTableText);
        }
        if (each.id.value == base::Bits128{0, 0xc2}) {
            ++kinds;
            RAWFRAME_EXPECT(each.type.value == localization::kTranslationsType &&
                            each.representation.text() == localization::kTranslationsRepresentation &&
                            readText(kProject.output / each.locator) == kTurkishText);
        }
    }
    RAWFRAME_EXPECT(kinds == 2);
    // A message out of the subset, and a document of no kind the importer
    // knows: refused.
    std::string badMessage = kTurkishText;
    badMessage.replace(badMessage.find("Oyna"), 4, "{$x");
    writeText(kText / "menu.tr.translations", badMessage);
    writeText(kText / "menu.strings", "{\"kind\": \"text.glossary\"}\n");
    RAWFRAME_EXPECT(kCook().failures.size() == 2);
}

RAWFRAME_TEST(ARefusedDocumentIsToldBeforeAnythingSlowIsCooked) {
    const Project kProject;
    fs::remove_all(kProject.sources / "sounds");
    const auto kNormal = [](const document::Value*) -> result::Result<std::string> {
        return std::string{};
    };
    const auto kCooked = [](std::span<const std::byte> source, std::string_view, Reads&) -> result::Result<Artifact> {
        if (source.size() == 3) {
            return result::fail(
                result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadReference), "three bytes");
        }
        return Artifact{.type = kSoundClipType,
                        .representation = *content::RepresentationId::parse("rawframe.audio.wave"),
                        .bytes = {source.begin(), source.end()}};
    };
    const std::array<Importer, 2> kImporters = {
        Importer{.identity = "rawframe.text", .normalize = kNormal, .cook = kCooked},
        Importer{.identity = "rawframe.texture", .normalize = kNormal, .cook = kCooked, .slow = true}};
    // The slow one first by its identity and its name, and a sidecar without
    // its source beside a document that is refused.
    writeText(kProject.sources / "a.png", "a picture");
    writeText(kProject.sources / "a.png.rfmeta", sidecar("000000000000000000000000000000b1", "", "rawframe.texture"));
    writeText(kProject.sources / "b.txt", "bad");
    writeText(kProject.sources / "b.txt.rfmeta", sidecar("000000000000000000000000000000b2", "", "rawframe.text"));
    writeText(kProject.sources / "c.txt", "a text");
    writeText(kProject.sources / "c.txt.rfmeta", sidecar("000000000000000000000000000000b3", "", "rawframe.text"));
    writeText(kProject.sources / "d.txt.rfmeta", sidecar("000000000000000000000000000000b4", "", "rawframe.text"));
    std::vector<std::string> told;
    CookRequest request{.sources = kProject.sources, .output = kProject.output, .importers = kImporters};
    request.step = [&told](const CookStep& step) {
        told.emplace_back(step.source);
        return true;
    };
    request.refused = [&told](const result::Error& failure, std::string_view) {
        told.push_back("refused: " + std::string{failure.description()});
    };
    using Told = std::vector<std::string>;
    const auto kEnded = cookSources(request);
    RAWFRAME_EXPECT(kEnded.has_value() && kEnded->failures.size() == 2 && kEnded->left == 1);
    RAWFRAME_EXPECT(told ==
                    (Told{"refused: the sidecar's source is missing", "b.txt", "refused: three bytes", "c.txt"}));
    // Asked to go on, it cooks the slow one too, and publishes nothing.
    told.clear();
    request.goesOn = true;
    const auto kWhole = cookSources(request);
    RAWFRAME_EXPECT(kWhole.has_value() && kWhole->cooked == 2 && kWhole->left == 0 && told.back() == "a.png" &&
                    !fs::exists(kProject.output / "cook.receipt"));
    // Mended, what is published is in the order of the identities, whatever
    // was cooked first.
    writeText(kProject.sources / "b.txt", "good");
    writeText(kProject.sources / "d.txt", "a source");
    RAWFRAME_EXPECT(cookSources(request)->failures.empty());
    const std::string kReceipt = readText(kProject.output / "cook.receipt");
    RAWFRAME_EXPECT(kReceipt.find("\"a.png\"") < kReceipt.find("\"b.txt\""));
}

RAWFRAME_TEST(ANondeterministicImporterIsCaught) {
    const Project kProject;
    static std::atomic<int> calls{0};
    static const std::array<Importer, 1> kWobbly = {
        Importer{.identity = "rawframe.audio",
                 .normalize = [](const document::Value*) -> result::Result<std::string> {
                     return std::string{"x"};
                 },
                 .cook = [](std::span<const std::byte>, std::string_view, Reads&) -> result::Result<Artifact> {
                     return Artifact{.type = kSoundClipType,
                                     .representation = *content::RepresentationId::parse("rawframe.audio.wave"),
                                     .bytes = {static_cast<std::byte>(calls.fetch_add(1))}};
                 }}};
    const auto kReport = cookSources(
        CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kWobbly, .toolchain = {}});
    RAWFRAME_EXPECT(kReport.has_value() && failedWith(*kReport, CookError::Nondeterministic) &&
                    !fs::exists(kProject.output / "cook.receipt"));
    // Asked for one, it still cooks the first source of an importer twice.
    const auto kOnce = cookSources(CookRequest{
        .sources = kProject.sources, .output = kProject.output, .importers = kWobbly, .toolchain = {}, .once = true});
    RAWFRAME_EXPECT(kOnce.has_value() && kOnce->failures.size() == 1 && kOnce->cooked == 1);
}

RAWFRAME_TEST(ACookAskedForOneIsComparedByTheNextThatAsksForTwo) {
    const Project kProject;
    static std::atomic<int> calls{0};
    static std::atomic<std::uint8_t> writes{1};
    static const std::array<Importer, 1> kCounted = {
        Importer{.identity = "rawframe.audio",
                 .normalize = [](const document::Value*) -> result::Result<std::string> {
                     return std::string{"x"};
                 },
                 .cook = [](std::span<const std::byte>, std::string_view, Reads&) -> result::Result<Artifact> {
                     ++calls;
                     return Artifact{.type = kSoundClipType,
                                     .representation = *content::RepresentationId::parse("rawframe.audio.wave"),
                                     .bytes = {static_cast<std::byte>(writes.load())}};
                 }}};
    const auto kCook = [&](bool once) {
        calls = 0;
        auto report = cookSources(CookRequest{.sources = kProject.sources,
                                              .output = kProject.output,
                                              .cache = kProject.cache,
                                              .importers = kCounted,
                                              .toolchain = {},
                                              .once = once});
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    const auto kSays = [&](std::string_view determinism) {
        return readText(kProject.output / "cook.receipt").find(determinism) != std::string::npos;
    };
    // Two sources, the importer's first twice; then all from the cache.
    RAWFRAME_EXPECT(kCook(true).cooked == 2 && calls == 3 && kSays("single_cook"));
    RAWFRAME_EXPECT(kCook(true).reused == 2 && calls == 0 && kSays("single_cook"));
    // What the cache has is otherwise, by a tool since changed: the strict
    // cook's own two take its place.
    writes = 2;
    const CookReport kOtherwise = kCook(false);
    RAWFRAME_EXPECT(kOtherwise.failures.empty() && kOtherwise.differed == 2 && calls == 4 && kSays("double_cook"));
    fs::remove_all(kProject.cache);
    static_cast<void>(kCook(true));
    // Each once more, and compared: from then on it serves both.
    RAWFRAME_EXPECT(kCook(false).cooked == 2 && calls == 2 && kSays("double_cook"));
    RAWFRAME_EXPECT(kCook(true).reused == 2 && calls == 0 && kSays("double_cook"));
}

RAWFRAME_TEST(ACookedSoundIsReadByIdentityAndPlays) {
    // End to end: the cook's output is a content source, its manifest the
    // catalog, and a sound read by its identity decodes to its frames.
    const Project kProject;
    static_cast<void>(kProject.cook());
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    execution::Executor io{execution::ExecutorSettings{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    RAWFRAME_EXPECT(io.admitOwner(execution::OwnerId{3}, {.maximumPendingTasks = 8}).has_value());
    {
        std::vector<content::ContentSource> sources;
        sources.push_back(std::move(*content::ContentSource::directory(kProject.output)));
        auto store =
            std::move(*content::ContentStore::create(io, execution::OwnerId{3}, root, clock, std::move(sources)));
        const std::vector<content::AdmittedRepresentation> kAdmitted = {
            {.type = kSoundClipType, .representation = *content::RepresentationId::parse("rawframe.audio.opus")},
            {.type = kSoundClipType, .representation = *content::RepresentationId::parse("rawframe.audio.wave")}};
        const std::vector<content::BoundManifest> kManifests = {content::BoundManifest{
            .entries = *content::readManifest(readText(kProject.output / "content.manifest")), .source = 0}};
        auto catalog = content::ContentCatalog::build(kManifests, kAdmitted, 1, 1);
        RAWFRAME_EXPECT(catalog.has_value());
        store->publish(std::move(*catalog));
        auto read = store->read(content::ResourceRef{.id = content::ResourceId{base::parseBits128Hex(kToneId).value},
                                                     .type = kSoundClipType});
        RAWFRAME_EXPECT(read.has_value());
        if (read.has_value()) {
            auto outcome = read->wait();
            RAWFRAME_EXPECT(outcome.hasValue());
            if (outcome.hasValue()) {
                const auto kClip = audio::decodeCooked((*outcome).bytes());
                RAWFRAME_EXPECT(kClip.has_value() && kClip->frames() == 12'000 && kClip->channels == 2);
            }
        }
    }
    io.stop();
}
