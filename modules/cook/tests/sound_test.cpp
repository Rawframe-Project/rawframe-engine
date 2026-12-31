// A cooked sound: read by its identity and played, and analyzed where its sidecar
// asks for it.

#include "fixture.h"
#include "rawframe/audio/decode.h"
#include "rawframe/content/manifest.h"
#include "rawframe/content/store.h"
#include "rawframe/cook/audio.h"
#include "rawframe/cook/cook.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/execution/time.h"
#include "rawframe/sound_analysis/analysis.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <span>
#include <string>
#include <vector>

using namespace rawframe;
using namespace rawframe::cook;
using namespace rawframe::cook_fixture;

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

RAWFRAME_TEST(ASoundAskedToBeAnalyzedCooksItsAnalysisToo) {
    const Project kProject;
    // Unmapped, the analysis is refused by its key.
    const std::string kAnalyzed = "{\n  \"schema\": 1,\n  \"resourceId\": \"" + kMp3Id +
                                  "\",\n  \"importer\": \"rawframe.audio\",\n  \"settings\": {\n    \"analyze\": "
                                  "true\n  }";
    writeText(kProject.sources / "sounds" / "tone.mp3.rfmeta", kAnalyzed + "\n}\n");
    RAWFRAME_EXPECT(failedWith(kProject.cook(), CookError::UnmappedSubasset));
    writeText(kProject.sources / "sounds" / "tone.mp3.rfmeta",
              kAnalyzed +
                  ",\n  \"subassets\": {\n    \"analysis/sound\": \"000000000000000000000000000000c7\"\n  }\n}\n");
    const CookReport kCooked = kProject.cook();
    RAWFRAME_EXPECT(kCooked.failures.empty());
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value() && kManifest->size() == 3);
    if (!kManifest.has_value()) {
        return;
    }
    const auto kEntry =
        std::ranges::find(*kManifest,
                          content::ResourceId{base::parseBits128Hex("000000000000000000000000000000c7").value},
                          &content::ManifestEntry::id);
    RAWFRAME_EXPECT(kEntry != kManifest->end());
    if (kEntry == kManifest->end()) {
        return;
    }
    RAWFRAME_EXPECT(kEntry->type == content::ResourceTypeId{sound_analysis::kSoundAnalysisType} &&
                    kEntry->representation.text() == sound_analysis::kSoundAnalysisRepresentation);
    // The tone's analysis reads: the whole tone at its own rate.
    const std::string kBytes = readText(kProject.output / kEntry->locator);
    const auto kRead = sound_analysis::read(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
    RAWFRAME_EXPECT(kRead.has_value() && kRead->frames > 0 && kRead->curve.size() <= kRead->frames / 800 + 1);
    // Its maker states the tempo: 30 to 300, and of a sound that is analyzed.
    const auto kStated = [&kProject](std::string_view settings) {
        std::string text = sidecar(kMp3Id, settings);
        text.insert(text.rfind("\n}\n"),
                    ",\n  \"subassets\": {\n    \"analysis/sound\": \"000000000000000000000000000000c7\"\n  }");
        writeText(kProject.sources / "sounds" / "tone.mp3.rfmeta", text);
        return kProject.cook().failures.empty();
    };
    RAWFRAME_EXPECT(kStated("\"analyze\": true,\n    \"tempo\": 172"));
    RAWFRAME_EXPECT(!kStated("\"analyze\": true,\n    \"tempo\": 301") && !kStated("\"tempo\": 172"));
    // Off is written by leaving it out.
    writeText(kProject.sources / "sounds" / "tone.mp3.rfmeta", sidecar(kMp3Id, "\"analyze\": false"));
    RAWFRAME_EXPECT(!kProject.cook().failures.empty());
}
