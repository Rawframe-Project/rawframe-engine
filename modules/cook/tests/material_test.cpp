// Materials cooked: a surface material into its
// compiled form, its qualities its variants, and a post process and a
// canvas material into their folded forms.

#include "fixture.h"
#include "rawframe/base/file_lock.h"
#include "rawframe/base/sha256.h"
#include "rawframe/content/manifest.h"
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
#include "rawframe/material/canvas.h"
#include "rawframe/material/instance.h"
#include "rawframe/material/material.h"
#include "rawframe/material/post_process.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::cook;

using namespace rawframe::cook_fixture;

RAWFRAME_TEST(AMaterialsQualitiesAreItsVariants) {
    // Plaza's paving, a plain grey at the low quality: two variants,
    // the second the quality axis's.
    const Project kProject;
    fs::copy_file(fs::path{RAWFRAME_SAMPLE_GAMES} / "plaza" / "paving.rfmaterial",
                  kProject.sources / "paving.rfmaterial");
    writeText(kProject.sources / "paving.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c2", "", "rawframe.material"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), materialImporter()};
    const auto kReport =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kImporters});
    RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.empty() && kReport->variants == 2);
    RAWFRAME_EXPECT(readText(kProject.output / "cook.receipt")
                        .find("\"variants\": 2,\n        \"axes\": 1,\n        \"qualityCardinality\": 3,\n        "
                              "\"qualityVariants\": 1,\n        \"variantsHeadroom\": 1") != std::string::npos);
}

RAWFRAME_TEST(AGameBringsEveryTextureItsMaterialsSample) {
    const Project kProject;
    const fs::path kGame = kProject.sources / "runners";
    fs::copy(fs::path{RAWFRAME_SAMPLE_GAMES} / "runners", kGame, fs::copy_options::recursive);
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
    // One from outside, in a canvas's material and in each of four surfaces':
    // every pair told, however many.
    constexpr std::string_view kForeign = "9f822820a44af4fc";
    const std::string kCanvas = readText(fs::path{RAWFRAME_MATERIAL_SEEDS} / "glowing.canvas");
    const std::string kTiled = readText(fs::path{RAWFRAME_SURFACE_SEEDS} / "tiled.material");
    const auto kSampling = [&](std::string text, std::string_view texture) {
        text.replace(text.find(kForeign), kForeign.size(), texture);
        return text;
    };
    std::string game = readText(kGame / "runners.game");
    writeText(kGame / "runner.rfmaterial", kCanvas);
    writeText(kGame / "runner.rfmaterial.rfmeta",
              sidecar("993372abad6940e78d690a660e31615a", "", "rawframe.canvasmaterial"));
    std::string told = "runner.rfmaterial samples 9f822820a44af4fc\n";
    for (const char kEach : std::string_view{"1234"}) {
        const std::string kPath = std::string{"river_water_"} + kEach + ".rfmaterial";
        writeText(kGame / kPath, kTiled);
        writeText(kGame / (kPath + ".rfmeta"),
                  sidecar(std::string{"000000000000000000000000000000d"} + kEach, "", "rawframe.material"));
        game += std::string{"material 00000000000000d"} + kEach + " " + kPath + "\n";
        told += kPath + " samples 9f822820a44af4fc\n";
    }
    writeText(kGame / "runners.game", game);
    const CookReport kMany = kCook();
    RAWFRAME_EXPECT(kMany.failures.size() == 1 && kMany.said.size() == 1 && kMany.said.begin()->second == told);
    // One a texture line names, and the picture inside a model, by the first
    // half of its resource.
    writeText(kGame / "runner.rfmaterial", kSampling(kCanvas, "c067c4be8ce86d12"));
    for (const char kEach : std::string_view{"1234"}) {
        writeText(kGame / (std::string{"river_water_"} + kEach + ".rfmaterial"), kSampling(kTiled, "71cc8dbcf82d6cfa"));
    }
    RAWFRAME_EXPECT(kCook().failures.size() == 1);
    for (const std::string_view kPart : {"crate.gltf", "crate.gltf.rfmeta", "crate.png"}) {
        fs::copy_file(fs::path{RAWFRAME_SAMPLE_GAMES} / "plaza" / kPart, kGame / kPart);
    }
    writeText(kGame / "runners.game", game + "mesh 00000000000000c1 crate.gltf\n");
    RAWFRAME_EXPECT(kCook().failures.empty());
}

RAWFRAME_TEST(APostProcessCooksIntoItsFoldedForm) {
    // Plaza's warmth: the picture tinted before the tonemapper.
    const Project kProject;
    fs::copy_file(fs::path{RAWFRAME_SAMPLE_GAMES} / "plaza" / "warmth.rfmaterial",
                  kProject.sources / "warmth.rfmaterial");
    writeText(kProject.sources / "warmth.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c3", "", "rawframe.postprocess"));
    static const std::array<Importer, 3> kImporters = {audioImporter(), materialImporter(), postProcessImporter()};
    const auto kReport =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kImporters});
    RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.empty() && kReport->variants == 1);
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    bool found = false;
    for (const content::ManifestEntry& each :
         kManifest.has_value() ? *kManifest : std::vector<content::ManifestEntry>{}) {
        if (each.type.value == material::kPostProcessType &&
            each.representation.text() == material::kPostProcessRepresentation) {
            const std::string kBytes = readText(kProject.output / each.locator);
            const auto kRead = material::decodePostProcess(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
            found = kRead.has_value() && kRead->insertion == material::Insertion::BeforeTonemap &&
                    (kRead->scene == std::array<float, 3>{1, 0.97F, 0.92F});
        }
    }
    RAWFRAME_EXPECT(found);
    // A surface material's sidecar cannot cook it.
    writeText(kProject.sources / "warmth.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c3", "", "rawframe.material"));
    const auto kWrong =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kImporters});
    RAWFRAME_EXPECT(kWrong.has_value() && kWrong->failures.size() == 1);
}

RAWFRAME_TEST(ACanvasMaterialCooksIntoItsFoldedForm) {
    // A sheet's texture tinted red and added, glowing faintly.
    const Project kProject;
    fs::copy_file(fs::path{RAWFRAME_MATERIAL_SEEDS} / "glowing.canvas", kProject.sources / "glow.rfmaterial");
    writeText(kProject.sources / "glow.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c4", "", "rawframe.canvasmaterial"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), canvasImporter()};
    const auto kReport =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kImporters});
    RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.empty() && kReport->variants == 1);
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    bool found = false;
    for (const content::ManifestEntry& each :
         kManifest.has_value() ? *kManifest : std::vector<content::ManifestEntry>{}) {
        if (each.type.value == material::kCanvasMaterialType &&
            each.representation.text() == material::kCanvasMaterialRepresentation) {
            const std::string kBytes = readText(kProject.output / each.locator);
            const auto kRead = material::decodeCanvas(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
            found = kRead.has_value() && kRead->blend == material::CanvasBlend::Additive &&
                    (kRead->colorTexture == std::array<float, 4>{1, 0.5F, 0.5F, 1});
        }
    }
    RAWFRAME_EXPECT(found);
}

RAWFRAME_TEST(ASurfaceMaterialCooksIntoItsCompiledForm) {
    const Project kProject;
    const fs::path kLooks = kProject.sources / "looks";
    material::Material brass{.doubleSided = true};
    brass.surface.baseColor = {0.9F, 0.7F, 0.3F};
    brass.surface.baseMetalness = 1;
    brass.surface.specularRoughness = 0.4F;
    const auto kText = material::writeMaterial(material::documentOf(brass, 0x2f00000000000002ULL));
    RAWFRAME_EXPECT(kText.has_value());
    if (!kText.has_value()) {
        return;
    }
    writeText(kLooks / "brass.rfmaterial", *kText);
    writeText(kLooks / "brass.rfmaterial.rfmeta", sidecar("000000000000000000000000000000c1", "", "rawframe.material"));
    static const std::array<Importer, 2> kImporters = {audioImporter(), materialImporter()};
    const auto kCook = [&kProject] {
        auto report = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .cache = kProject.cache, .importers = kImporters});
        RAWFRAME_EXPECT(report.has_value());
        return report.has_value() ? std::move(*report) : CookReport{};
    };
    const CookReport kFirst = kCook();
    RAWFRAME_EXPECT(kFirst.failures.empty());
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    RAWFRAME_EXPECT(kManifest.has_value());
    bool found = false;
    for (const content::ManifestEntry& each :
         kManifest.has_value() ? *kManifest : std::vector<content::ManifestEntry>{}) {
        if (each.type.value == material::kMaterialType &&
            each.representation.text() == material::kMaterialRepresentation) {
            const std::string kBytes = readText(kProject.output / each.locator);
            const auto kRead = material::decode(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
            found = kRead.has_value() && *kRead == (material::Qualities{brass, brass, brass});
        }
    }
    RAWFRAME_EXPECT(found);
    // The variant report: one variant, from no axis, in the
    // receipt beside its source and for the package; from the cache too.
    const auto kReported = [&kProject] {
        const std::string kReceipt = readText(kProject.output / "cook.receipt");
        return kReceipt.find("\"report\": {\n        \"variants\": 1,\n        \"axes\": 0,\n        "
                             "\"qualityCardinality\": 3,\n        \"qualityVariants\": 0,\n        "
                             "\"variantsHeadroom\": 2\n      }") != std::string::npos &&
               kReceipt.find("\"variants\": 1,\n  \"variantsHeadroom\": 4095,") != std::string::npos;
    };
    RAWFRAME_EXPECT(kFirst.variants == 1 && kReported());
    const CookReport kAgain = kCook();
    RAWFRAME_EXPECT(kAgain.reused == 3 && kAgain.variants == 1 && kReported());
    // A package past its ceiling fails visibly.
    const auto kCapped = cookSources(CookRequest{.sources = kProject.sources,
                                                 .output = kProject.output,
                                                 .cache = kProject.cache,
                                                 .importers = kImporters,
                                                 .maximumVariants = 0});
    RAWFRAME_EXPECT(kCapped.has_value() && failedWith(*kCapped, CookError::OverLimit));
    // A material that does not compile fails, visibly: here, an input
    // connected round to its own node.
    std::string connected = *kText;
    connected.replace(
        connected.find("\"base_metalness\": 1"),
        19,
        "\"base_metalness\": {\n          \"node\": \"2f00000000000002\",\n          \"output\": \"out\"\n        }");
    writeText(kLooks / "brass.rfmaterial", connected);
    const CookReport kRefused = kCook();
    RAWFRAME_EXPECT(kRefused.failures.size() == 1);
}

namespace {

/// The Python on the path; none where there is none.
std::optional<fs::path> pythonOnPath() {
    const char* kPath = std::getenv("PATH");
    if (kPath == nullptr) {
        return std::nullopt;
    }
#if defined(_WIN32)
    constexpr char kSeparator = ';';
    constexpr std::string_view kProgram = "python.exe";
#else
    constexpr char kSeparator = ':';
    constexpr std::string_view kProgram = "python3";
#endif
    std::string_view path{kPath};
    while (!path.empty()) {
        const std::size_t kEnd = std::min(path.find(kSeparator), path.size());
        const std::string_view kFolder = path.substr(0, kEnd);
        fs::path python = fs::path{std::string{kFolder}} / kProgram;
        // Windows' WindowsApps holds python.exe that opens the Store.
        if (!kFolder.ends_with("WindowsApps") && fs::is_regular_file(python)) {
            return python;
        }
        path.remove_prefix(std::min(kEnd + 1, path.size()));
    }
    return std::nullopt;
}

/// The shader toolchain as the check gives it: a Python on the path
/// and the pinned Slang compiler named; none where either is missing.
std::optional<ShaderTools> shaderTools() {
    const char* kSlangc = std::getenv("RAWFRAME_SLANGC");
    const std::optional<fs::path> kPython = pythonOnPath();
    if (kSlangc == nullptr || !kPython.has_value() || !fs::exists(kSlangc)) {
        return std::nullopt;
    }
    return ShaderTools{.python = *kPython,
                       .generator = RAWFRAME_SHADER_GENERATOR,
                       .identity = base::sha256(readText(RAWFRAME_SHADER_GENERATOR))};
}

#if defined(_WIN32)
/// The folder for temporary files as it lies for whoever's name has letters
/// that are not ASCII, for as long as this lives.
class NamedTemporary {
public:
    explicit NamedTemporary(const fs::path& base) {
        const fs::path kNamed = base / u8"Çığ Łódź 日本";
        fs::create_directories(kNamed);
        for (std::size_t at = 0; at < kNames.size(); ++at) {
            const wchar_t* held = ::_wgetenv(kNames[at]);
            before_[at] = held == nullptr ? L"" : held;
            ::_wputenv_s(kNames[at], kNamed.c_str());
        }
    }
    NamedTemporary(const NamedTemporary&) = delete;
    NamedTemporary& operator=(const NamedTemporary&) = delete;
    ~NamedTemporary() {
        for (std::size_t at = 0; at < kNames.size(); ++at) {
            ::_wputenv_s(kNames[at], before_[at].c_str());
        }
    }

private:
    static constexpr std::array<const wchar_t*, 2> kNames = {L"TMP", L"TEMP"};
    std::array<std::wstring, 2> before_;
};
#endif

} // namespace

RAWFRAME_TEST(AGraphTheBlobCannotFoldCooksWithItsOwnProgram) {
    // A texture's color faded by its own alpha, its roughness that alpha:
    // no blob says it, so it is a program material.
    const Project kProject;
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "faded.material", kProject.sources / "faded.rfmaterial");
    writeText(kProject.sources / "faded.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c3", "", "rawframe.material"));
    // And one lifting its vertices with time, which says it moves.
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "rising.material", kProject.sources / "rising.rfmaterial");
    writeText(kProject.sources / "rising.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c4", "", "rawframe.material"));
    // And one using every math node of the core, which the
    // toolchain builds for every backend.
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "arithmetic.material", kProject.sources / "arithmetic.rfmaterial");
    writeText(kProject.sources / "arithmetic.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c5", "", "rawframe.material"));
    // And one whose color is its tint parameter's, its default
    // carried by its program.
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "tinted.material", kProject.sources / "tinted.rfmaterial");
    writeText(kProject.sources / "tinted.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c6", "", "rawframe.material"));
    // And an instance of it, red: no program of its own, so it cooks
    // with or without the toolchain, to its base's identity and its tint.
    writeText(kProject.sources / "reddened.rfmaterial",
              "{\n  \"formatVersion\": 1,\n  \"kind\": \"surface\",\n  \"base\": \"tinted.rfmaterial\",\n"
              "  \"overrides\": {\n    \"tint\": [\n      1,\n      0,\n      0\n    ]\n  }\n}\n");
    writeText(kProject.sources / "reddened.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c7", "", "rawframe.material"));
    // And a clear glass, which transmits.
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "glass.material", kProject.sources / "glass.rfmaterial");
    writeText(kProject.sources / "glass.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c8", "", "rawframe.material"));
    // And one reading textures of its own table, in both stages.
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "heights.material", kProject.sources / "heights.rfmaterial");
    writeText(kProject.sources / "heights.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000c9", "", "rawframe.material"));
    // Without the shader toolchain they are refused, saying it is needed.
    const std::array<Importer, 2> kBare = {audioImporter(), materialImporter()};
    const auto kRefused =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kBare});
    RAWFRAME_EXPECT(kRefused.has_value() && kRefused->failures.size() == 6 &&
                    kRefused->failures[0].code() == code(CookError::ToolFailed));
    const std::optional<ShaderTools> kTools = shaderTools();
    if (!kTools.has_value()) {
        // The check requires it where it is installed.
        RAWFRAME_EXPECT(std::getenv("RAWFRAME_REQUIRE_SHADER_TOOLCHAIN") == nullptr);
        std::puts("skip: no shader toolchain");
        return;
    }
#if defined(_WIN32)
    const NamedTemporary kNamed{kProject.base};
#endif
    // Side by side: each of the five programs takes the toolchain ten seconds
    // or more, and is built twice. The check keeps them from run to run, in a
    // folder for one toolchain and one state of the engine's shaders, and
    // compares two builds in one of its trees (hosts/arena/tests/cooked.sh).
    ShaderTools keeping = *kTools;
    if (const char* const kKept = std::getenv("RAWFRAME_KEPT_PROGRAMS"); kKept != nullptr) {
        keeping.programs = kKept;
    }
    const char* const kAsked = std::getenv("RAWFRAME_PROGRAMS_ONCE");
    keeping.once = kAsked != nullptr && *kAsked != '\0';
    const std::array<Importer, 2> kTooled = {audioImporter(), materialImporter(keeping)};
    const auto kReport = cookSources(CookRequest{.sources = kProject.sources,
                                                 .output = kProject.output,
                                                 .importers = kTooled,
                                                 .atOnce = 4,
                                                 .once = keeping.once});
    RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.empty() && kReport->variants == 6);
    if (kReport.has_value() && !kReport->failures.empty()) {
        std::printf("%s\n", std::string{kReport->failures[0].description()}.c_str());
    }
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    bool found = false;
    bool rising = false;
    bool tinted = false;
    bool reddened = false;
    bool transmitting = false;
    bool heights = false;
    bool linked = true;
    for (const content::ManifestEntry& each :
         kManifest.has_value() ? *kManifest : std::vector<content::ManifestEntry>{}) {
        if (each.type.value == material::kMaterialType &&
            each.representation.text() == material::kInstanceRepresentation) {
            const std::string kBytes = readText(kProject.output / each.locator);
            const auto kRead = material::decodeInstance(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
            reddened = kRead.has_value() && kRead->base == base::Bits128{.high = 0, .low = 0xc6} &&
                       kRead->parameters[0] == 1 && kRead->parameters[1] == 0 && kRead->parameters[2] == 0;
        }
        if (each.type.value == material::kMaterialType &&
            each.representation.text() == material::kProgramRepresentation) {
            const std::string kBytes = readText(kProject.output / each.locator);
            const auto kRead = material::decodeProgram(std::as_bytes(std::span{kBytes.data(), kBytes.size()}));
            found = found || (kRead.has_value() && kRead->textures.size() == 1 &&
                              kRead->textures[0].texture.id == 0xa44ecb4a39ac5cc8ULL &&
                              kRead->shading == material::Shading::Lit && !kRead->moves);
            rising = rising || (kRead.has_value() && kRead->textures.empty() && kRead->moves);
            heights = heights || (kRead.has_value() && kRead->textures.size() == 8 && kRead->moves &&
                                  kRead->textures[7].stage == material::TextureStage::Vertex);
            linked = linked && kRead.has_value() && kRead->scene != base::Bits128{};
            transmitting = transmitting || (kRead.has_value() && kRead->transmits && !kRead->moves);
            tinted = tinted || (kRead.has_value() && kRead->parameters[0] == 0 && kRead->parameters[1] == 1 &&
                                kRead->parameters[2] == 0 && kRead->shading == material::Shading::Unlit);
            std::printf("program material: %zu bytes, containers %zu %zu %zu, shadows %zu %zu %zu\n",
                        kBytes.size(),
                        kRead.has_value() ? kRead->containers[0].size() : 0,
                        kRead.has_value() ? kRead->containers[1].size() : 0,
                        kRead.has_value() ? kRead->containers[2].size() : 0,
                        kRead.has_value() ? kRead->shadows[0].size() : 0,
                        kRead.has_value() ? kRead->shadows[1].size() : 0,
                        kRead.has_value() ? kRead->shadows[2].size() : 0);
        }
    }
    RAWFRAME_EXPECT(found && rising && tinted && reddened && transmitting && heights && linked);
}

RAWFRAME_TEST(AnInstanceCooksOnlyAgainstABaseItFits) {
    // An instance's base is read where it names it, so a base that is
    // not there, an override the base has no input for, and an instance of
    // an instance are each refused, and the rest cook.
    const Project kProject;
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "tinted.material", kProject.sources / "tinted.rfmaterial");
    writeText(kProject.sources / "tinted.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000d1", "", "rawframe.material"));
    const auto kInstance =
        [&kProject](std::string_view name, std::string_view base, std::string_view input, std::string_view id) {
            writeText(kProject.sources / name,
                      "{\n  \"formatVersion\": 1,\n  \"kind\": \"surface\",\n  \"base\": \"" + std::string{base} +
                          "\",\n  \"overrides\": {\n    \"" + std::string{input} +
                          "\": [\n      1,\n      0,\n      0\n    ]\n  }\n}\n");
            writeText(kProject.sources / (std::string{name} + ".rfmeta"), sidecar(id, "", "rawframe.material"));
        };
    kInstance("red.rfmaterial", "tinted.rfmaterial", "tint", "000000000000000000000000000000d2");
    kInstance("lost.rfmaterial", "gone.rfmaterial", "tint", "000000000000000000000000000000d3");
    kInstance("shaded.rfmaterial", "tinted.rfmaterial", "shade", "000000000000000000000000000000d4");
    kInstance("again.rfmaterial", "red.rfmaterial", "tint", "000000000000000000000000000000d5");
    // The base itself needs the toolchain; the instances never do.
    const std::array<Importer, 2> kBare = {audioImporter(), materialImporter()};
    const auto kReport =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kBare});
    RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.size() == 4);
    std::vector<std::string> failed;
    if (kReport.has_value()) {
        for (const result::Error& each : kReport->failures) {
            failed.emplace_back(each.description());
        }
    }
    const auto kSays = [&failed](std::string_view words) {
        return std::ranges::any_of(failed, [words](const std::string& each) {
            return each.contains(words);
        });
    };
    RAWFRAME_EXPECT(kSays("shader toolchain") && kSays("never another instance") &&
                    kSays("interface inputs and switches alone") && failed.size() == 4);
    for (const std::string& each : failed) {
        std::printf("refused: %s\n", each.c_str());
    }
}

RAWFRAME_TEST(AnInstanceSwitchingItsBaseCooksItsOwnProgram) {
    // soaked.material is sandy unless its wet switch is on, when its
    // tint shows. An instance turning it on draws a variant of its own, a
    // program with the instance's tint; one changing the tint alone shares
    // its base's program.
    const Project kProject;
    fs::copy_file(fs::path{RAWFRAME_SURFACE_SEEDS} / "soaked.material", kProject.sources / "soaked.rfmaterial");
    writeText(kProject.sources / "soaked.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000e1", "", "rawframe.material"));
    writeText(kProject.sources / "drenched.rfmaterial",
              "{\n  \"formatVersion\": 1,\n  \"kind\": \"surface\",\n  \"base\": \"soaked.rfmaterial\",\n"
              "  \"overrides\": {\n    \"tint\": [\n      1,\n      0,\n      0\n    ],\n    \"wet\": true\n  }\n}\n");
    writeText(kProject.sources / "drenched.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000e2", "", "rawframe.material"));
    writeText(kProject.sources / "reddish.rfmaterial",
              "{\n  \"formatVersion\": 1,\n  \"kind\": \"surface\",\n  \"base\": \"soaked.rfmaterial\",\n"
              "  \"overrides\": {\n    \"tint\": [\n      1,\n      0,\n      0\n    ]\n  }\n}\n");
    writeText(kProject.sources / "reddish.rfmaterial.rfmeta",
              sidecar("000000000000000000000000000000e3", "", "rawframe.material"));
    // Without the toolchain, the base and the switched instance wait for it.
    const std::array<Importer, 2> kBare = {audioImporter(), materialImporter()};
    const auto kRefused =
        cookSources(CookRequest{.sources = kProject.sources, .output = kProject.output, .importers = kBare});
    RAWFRAME_EXPECT(kRefused.has_value() && kRefused->failures.size() == 2);
    // How programs are built, compared and kept does not ask what is in them, so
    // a stand-in for the toolchain makes them, in no time: of each program's
    // source containers of its own.
    const std::optional<fs::path> kPython = pythonOnPath();
    if (!kPython.has_value()) {
        RAWFRAME_EXPECT(std::getenv("RAWFRAME_REQUIRE_SHADER_TOOLCHAIN") == nullptr);
        std::puts("skip: no Python");
        return;
    }
    const fs::path kStandIn = kProject.base / "stand_in.py";
    writeText(kStandIn,
              "import hashlib, os, sys\n"
              "source = open(sys.argv[2], 'rb').read()\n"
              "for name in ('scene', 'shadow'):\n"
              "    for suffix in ('', '.metal', '.d3d12'):\n"
              "        with open(os.path.join(sys.argv[3], name + suffix + '.mrsc'), 'wb') as file:\n"
              "            file.write(b'MRSC' + hashlib.sha256((name + suffix).encode() + source).digest())\n"
              "with open(os.path.join(sys.argv[3], 'program_scene.digest'), 'w') as file:\n"
              "    file.write('0' * 31 + '1')\n");
    ShaderTools keeping{.python = *kPython, .generator = kStandIn, .programs = kProject.cache / "programs"};
    // What a killed cook left goes with the next one, and what another is
    // building in stays.
    const fs::path kLeft = fs::temp_directory_path() / ("rawframe-material-left-" + kProject.base.filename().string());
    const fs::path kInUse = fs::temp_directory_path() / ("rawframe-material-used-" + kProject.base.filename().string());
    fs::create_directories(kLeft);
    fs::create_directories(kInUse);
    writeText(kLeft / "held", "");
    writeText(kLeft / "program.slang", "left");
    std::optional<base::FileLock> held;
    RAWFRAME_EXPECT(held.emplace(kInUse / "held", true).holder() == base::Holder::This);
    // Each program built once is kept as such, and once more by a cook that
    // asks for two, which keeps what it has compared.
    const auto kKeptAs = [&](bool once) {
        return std::ranges::count_if(fs::directory_iterator{keeping.programs}, [once](const fs::directory_entry& each) {
            return (each.path().extension() == ".once") == once;
        });
    };
    for (const bool kOnce : {true, false}) {
        keeping.once = kOnce;
        const std::array<Importer, 2> kTooled = {audioImporter(), materialImporter(keeping)};
        const auto kReport = cookSources(CookRequest{
            .sources = kProject.sources, .output = kProject.output, .importers = kTooled, .atOnce = 4, .once = kOnce});
        RAWFRAME_EXPECT(kReport.has_value() && kReport->failures.empty());
        RAWFRAME_EXPECT(kKeptAs(true) == 2 && kKeptAs(false) == (kOnce ? 0 : 2));
        // Kept once and otherwise than built now, each in the other's place:
        // the two built now are taken.
        std::vector<fs::path> kept;
        for (const fs::directory_entry& each : fs::directory_iterator{keeping.programs}) {
            kept.push_back(each.path());
        }
        if (kOnce && kept.size() == 2) {
            fs::rename(kept[0], kProject.base / "other");
            fs::rename(kept[1], kept[0]);
            fs::rename(kProject.base / "other", kept[1]);
        }
    }
    RAWFRAME_EXPECT(!fs::exists(kLeft) && fs::exists(kInUse / "held"));
    held.reset();
    fs::remove_all(kInUse);
    // Another build of the cook tool takes the programs kept, and starts no
    // compiler.
    const std::string kFirst = readText(kProject.output / "content.manifest");
    keeping.python = kProject.base / "no python here";
    const std::array<Importer, 2> kKept = {audioImporter(), materialImporter(keeping)};
    const auto kAgain = cookSources(CookRequest{
        .sources = kProject.sources, .output = kProject.output, .importers = kKept, .toolchain = {std::byte{9}}});
    RAWFRAME_EXPECT(kAgain.has_value() && kAgain->failures.empty() &&
                    readText(kProject.output / "content.manifest") == kFirst);
    // Two programs, the base's sandy default and the drenched variant with
    // its red tint, and one instance, sharing the base's.
    const auto kManifest = content::readManifest(readText(kProject.output / "content.manifest"));
    std::size_t programs = 0;
    std::size_t instances = 0;
    bool drenched = false;
    for (const content::ManifestEntry& each :
         kManifest.has_value() ? *kManifest : std::vector<content::ManifestEntry>{}) {
        const std::string kBytes = readText(kProject.output / each.locator);
        const auto kAsBytes = std::as_bytes(std::span{kBytes.data(), kBytes.size()});
        if (each.representation.text() == material::kInstanceRepresentation) {
            instances += material::decodeInstance(kAsBytes).has_value() ? 1 : 0;
        }
        if (each.representation.text() == material::kProgramRepresentation) {
            const auto kRead = material::decodeProgram(kAsBytes);
            programs += kRead.has_value() ? 1 : 0;
            drenched = drenched || (kRead.has_value() && kRead->parameters[0] == 1 && kRead->parameters[1] == 0);
        }
    }
    RAWFRAME_EXPECT(programs == 2 && instances == 1 && drenched);
}
