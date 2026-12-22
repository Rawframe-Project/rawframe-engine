// The visual effect importer: a document cooked into a resource of its own,
// its text as written; one that does not read, or whose sidecar gives it
// settings, refused.

#include "fixture.h"
#include "rawframe/content/manifest.h"
#include "rawframe/cook/vfx.h"
#include "rawframe/vfx/vfx.h"

using namespace rawframe;
using namespace rawframe::cook;
using namespace rawframe::cook_fixture;

RAWFRAME_TEST(AVfxIsCookedAsItWasWritten) {
    const Project kProject;
    const fs::path kLevel = kProject.sources / "level";
    const std::string kText = "{\n  \"kind\": \"particles.vfx\",\n  \"formatVersion\": 1,\n  \"emitters\": [\n    {\n"
                              "      \"name\": \"sparks\",\n      \"capacity\": 64,\n      \"rate\": 20,\n"
                              "      \"lifetime\": 0.5,\n      \"speed\": 2\n    }\n  ]\n}\n";
    writeText(kLevel / "sparks.rfvfx", kText);
    writeText(kLevel / "sparks.rfvfx.rfmeta", sidecar("000000000000000000000000000000f3", "", "rawframe.vfx"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), vfxImporter()};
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
            found = each.type.value == vfx::kVfxType && each.representation.text() == vfx::kVfxRepresentation &&
                    readText(kProject.output / each.locator) == kText;
        }
    }
    RAWFRAME_EXPECT(found);
    // An emitter with no room for a particle, and settings: refused.
    std::string roomless = kText;
    roomless.replace(roomless.find("64"), 2, "0");
    writeText(kLevel / "sparks.rfvfx", roomless);
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
    writeText(kLevel / "sparks.rfvfx", kText);
    writeText(kLevel / "sparks.rfvfx.rfmeta",
              sidecar("000000000000000000000000000000f3", "\"exact\": true", "rawframe.vfx"));
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
}
