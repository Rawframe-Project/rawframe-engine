// The light volume importer: what a box's places see of the meshes its
// document names, seen again when one of them changes.

#include "fixture.h"
#include "rawframe/content/manifest.h"
#include "rawframe/cook/light_volume.h"
#include "rawframe/light_volume/packed.h"

#include <bit>

using namespace rawframe;
using namespace rawframe::cook;
using namespace rawframe::cook_fixture;

namespace {

/// A glTF of one square roof, `half` meters each way, its material `Pane`.
std::string roof(float half) {
    const std::array<float, 18> kCorners = {
        -half, 0, -half, half, 0, -half, half, 0, half, -half, 0, -half, half, 0, half, -half, 0, half};
    std::vector<std::uint8_t> bytes;
    for (const float kEach : kCorners) {
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            bytes.push_back(static_cast<std::uint8_t>(std::bit_cast<std::uint32_t>(kEach) >> shift));
        }
    }
    constexpr std::string_view kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (std::size_t at = 0; at < bytes.size(); at += 3) {
        const std::uint32_t kThree =
            (std::uint32_t{bytes[at]} << 16U) | (std::uint32_t{bytes[at + 1]} << 8U) | bytes[at + 2];
        for (std::uint32_t shift = 24; shift > 0; shift -= 6) {
            text += kDigits[(kThree >> (shift - 6)) & 63U];
        }
    }
    const std::string kHalf = std::to_string(half);
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
           R"("materials":[{"name":"Pane"}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],)"
           R"("buffers":[{"byteLength":72,"uri":"data:application/octet-stream;base64,)" +
           text + R"("}],"bufferViews":[{"buffer":0,"byteLength":72}],"accessors":[{"bufferView":0,)" +
           R"("componentType":5126,"count":6,"type":"VEC3","min":[-)" + kHalf + ",0,-" + kHalf + R"(],"max":[)" +
           kHalf + ",0," + kHalf + "]}]}";
}

} // namespace

RAWFRAME_TEST(ALightVolumeIsCookedByWhatStandsRoundIt) {
    const Project kProject;
    const fs::path kLevel = kProject.sources / "level";
    writeText(kLevel / "roof.gltf", roof(100));
    writeText(kLevel / "room.volume", "volume 1\nbox 1 1 1\napart 1\nmesh roof.gltf 0 2 0\n");
    writeText(kLevel / "room.volume.rfmeta", sidecar("000000000000000000000000000000f4", "", "rawframe.light_volume"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), lightVolumeImporter()};
    // What the first of its places sees straight up, of 255, and what of all
    // it sees is the back of something.
    int backs = 0;
    const auto kUp = [&kProject, &backs](std::size_t cooked) -> int {
        const auto kReport = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(kReport.has_value() && kReport->cooked == cooked);
        const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
        for (const content::ManifestEntry& each : kManifest.value_or(std::vector<content::ManifestEntry>{})) {
            if (each.id.value == base::Bits128{0, 0xf4}) {
                const std::string kBytes = readText(kProject.output / each.locator);
                const auto kVolume = light_volume::volumeFrom(std::as_bytes(std::span{kBytes}));
                RAWFRAME_EXPECT(kVolume.has_value());
                backs = kVolume.has_value() ? kVolume->seen.at(0).backs : 0;
                return kVolume.has_value() ? kVolume->seen.at(0).outside.at(light_volume::wayOf({0.1F, 1, 0.1F})) : -1;
            }
        }
        return -1;
    };
    RAWFRAME_EXPECT(kUp(3) == 0);
    // Nothing changed, nothing cooked; a smaller roof, and it alone is.
    RAWFRAME_EXPECT(kUp(0) == 0);
    writeText(kLevel / "roof.gltf", roof(0.01F));
    RAWFRAME_EXPECT(kUp(1) == 255);
    writeText(kLevel / "roof.gltf", roof(100));
    writeText(kLevel / "room.volume", "volume 1\nbox 1 1 1\napart 1\nmesh roof.gltf 0 2 0\nclear Pane 0.5\n");
    RAWFRAME_EXPECT(kUp(1) == 128);
    // Close below the places it turns its back to them, as the inside of something
    // does; not where its material is double sided, or it is a sheet.
    const auto kBelow = [&](std::string_view line) {
        writeText(kLevel / "room.volume",
                  "volume 1\nbox 1 1 1\napart 1\n" + std::string{line} + " roof.gltf 0 -1.2 0\n");
        return kUp(1) == 255 ? backs : -1;
    };
    RAWFRAME_EXPECT(kBelow("mesh") > 64);
    RAWFRAME_EXPECT(kBelow("sheet") == 0);
    std::string both = roof(100);
    both.replace(both.find(R"("name":"Pane")"), 13, R"("name":"Pane","doubleSided":true)");
    writeText(kLevel / "roof.gltf", both);
    RAWFRAME_EXPECT(kBelow("mesh") == 0);
    // A slip in a clear material's name.
    writeText(kLevel / "room.volume", "volume 1\nbox 1 1 1\napart 1\nmesh roof.gltf 0 2 0\nclear Pain 0.5\n");
    const auto kWrong = cookSources(CookRequest{
        .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
    RAWFRAME_EXPECT(kWrong.has_value() && kWrong->failures.size() == 1);
    if (kWrong.has_value() && kWrong->failures.size() == 1) {
        const std::string_view kSaid = kWrong->failures[0].description();
        RAWFRAME_EXPECT(kSaid.contains("`Pain`") && kSaid.contains("they have Pane"));
    }
}
