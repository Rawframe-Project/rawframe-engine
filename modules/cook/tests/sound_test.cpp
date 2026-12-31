// A cooked sound, read by its identity and played.

#include "fixture.h"
#include "rawframe/audio/decode.h"
#include "rawframe/content/manifest.h"
#include "rawframe/content/store.h"
#include "rawframe/cook/audio.h"
#include "rawframe/cook/cook.h"
#include "rawframe/execution/cancellation.h"
#include "rawframe/execution/executor.h"
#include "rawframe/execution/time.h"
#include "rawframe/test/test.h"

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
