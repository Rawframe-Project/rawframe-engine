// The importer of an HRTF set: the file's own bytes in a resource, once they read
// as a set; what is no set, and settings for one, refused.

#include "fixture.h"
#include "rawframe/audio/hrtf.h"
#include "rawframe/content/manifest.h"
#include "rawframe/cook/hrtf.h"

#include <algorithm>

using namespace rawframe;
using namespace rawframe::cook;
using namespace rawframe::cook_fixture;

RAWFRAME_TEST(AnHrtfSetIsCookedAsItIs) {
    const Project kProject;
    const fs::path kEars = kProject.sources / "ears.maudhrtf";
    const auto kSidecar = [&kEars](std::string_view settings) {
        writeText(kEars.string() + ".rfmeta", sidecar("000000000000000000000000000000f4", settings, "rawframe.hrtf"));
    };
    fs::copy_file(RAWFRAME_HRTF_SET, kEars);
    kSidecar("");
    static const std::array<Importer, 2> kImporters = {audioImporter(), hrtfImporter()};
    const auto kFailures = [&kProject] {
        const auto kReport = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        return kReport.has_value() ? kReport->failures.size() : 99;
    };
    RAWFRAME_EXPECT(kFailures() == 0);
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    const std::vector<content::ManifestEntry> kEntries = kManifest.value_or(std::vector<content::ManifestEntry>{});
    const auto kFound =
        std::ranges::find(kEntries, content::ResourceTypeId{audio::kHrtfType}, [](const content::ManifestEntry& each) {
            return each.type;
        });
    RAWFRAME_EXPECT(kFound != kEntries.end());
    if (kFound != kEntries.end()) {
        RAWFRAME_EXPECT(kFound->representation.text() == audio::kHrtfRepresentation &&
                        readText(kProject.output / kFound->locator) == readText(RAWFRAME_HRTF_SET));
    }
    kSidecar("\"exact\": true");
    RAWFRAME_EXPECT(kFailures() == 1);
    kSidecar("");
    writeText(kEars, "no ears at all");
    RAWFRAME_EXPECT(kFailures() == 1);
}
