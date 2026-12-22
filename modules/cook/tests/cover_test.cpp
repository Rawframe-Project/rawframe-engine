// The cover importer: a cover document cooked into a resource
// of its own, its text as written; one that does not read, or whose
// sidecar gives it settings, refused.

#include "fixture.h"
#include "rawframe/content/manifest.h"
#include "rawframe/cook/cover.h"
#include "rawframe/world_kest/game_files.h"

using namespace rawframe;
using namespace rawframe::cook;
using namespace rawframe::cook_fixture;

RAWFRAME_TEST(ACoverIsCookedAsItWasWritten) {
    const Project kProject;
    const fs::path kLevel = kProject.sources / "level";
    const std::string kText = "cover 1\nring 0.5 20 30\nkind grass\non turf 1 0.2 0.4\n"
                              "draw 0 5a1e6c0d2b9f8374 5f3a0c2d9e81b746\n";
    writeText(kLevel / "field.cover", kText);
    writeText(kLevel / "field.cover.rfmeta", sidecar("000000000000000000000000000000f3", "", "rawframe.cover"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), coverImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    RAWFRAME_EXPECT(kCook().cooked == 3);
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    bool found = false;
    for (const content::ManifestEntry& each : kManifest.value_or(std::vector<content::ManifestEntry>{})) {
        if (each.id.value == base::Bits128{0, 0xf3}) {
            found = each.type.value == world_kest::kCoverType &&
                    each.representation.text() == world_kest::kCoverRepresentation &&
                    readText(kProject.output / each.locator) == kText;
        }
    }
    RAWFRAME_EXPECT(found);
    // A ring that ends before it thins out, and a cover given settings: refused.
    writeText(kLevel / "field.cover", "cover 1\nring 0.5 30 20\n");
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
    writeText(kLevel / "field.cover", kText);
    writeText(kLevel / "field.cover.rfmeta",
              sidecar("000000000000000000000000000000f3", "\"exact\": true", "rawframe.cover"));
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
}
