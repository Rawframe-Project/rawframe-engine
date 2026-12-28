#include "rawframe/cook/material.h"

#include "carried.h"
#include "put.h"
#include "rawframe/base/bits128.h"
#include "rawframe/base/file_lock.h"
#include "rawframe/base/secure_random.h"
#include "rawframe/content/sidecar.h"
#include "rawframe/cook/errors.h"
#include "rawframe/material/canvas.h"
#include "rawframe/material/errors.h"
#include "rawframe/material/instance.h"
#include "rawframe/material/material.h"
#include "rawframe/material/post_process.h"
#include "rawframe/process/child.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace rawframe::cook {

namespace {

/// Takes no settings.
result::Result<std::string> normalize(const document::Value* settings) {
    if (settings != nullptr) {
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::InvalidArgument,
                                                           kCookDomain,
                                                           code(CookError::BadSidecar),
                                                           "a material takes no settings")
                                                  .error()};
    }
    return std::string{};
}

/// The `variants_per_material`: the quality axis's three, the one
/// axis generation 1 has.
constexpr std::int64_t kVariantsPerMaterial = 3;

/// The variant report: the variants, the axes that make
/// them and the quality axis's cardinality, the variants the quality axis
/// adds, and the headroom under the ceiling. A variant is a distinct
/// material: generation 1 draws every one with the one program.
std::vector<std::pair<std::string, std::int64_t>> reportOf(const material::Qualities& made) {
    std::int64_t variants = 1;
    for (std::size_t at = 1; at < made.size(); ++at) {
        const bool kSeen =
            std::ranges::find(made.begin(), made.begin() + static_cast<std::ptrdiff_t>(at), made.at(at)) !=
            made.begin() + static_cast<std::ptrdiff_t>(at);
        variants += kSeen ? 0 : 1;
    }
    return {{"variants", variants},
            {"axes", variants > 1 ? 1 : 0},
            {"qualityCardinality", static_cast<std::int64_t>(made.size())},
            {"qualityVariants", variants - 1},
            {"variantsHeadroom", kVariantsPerMaterial - variants}};
}

std::unexpected<result::Error> toolFailed(std::string why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::FailedPrecondition, kCookDomain, code(CookError::ToolFailed), why).error()};
}

/// The directories programs are built in, beside one another in the system's
/// temporary one, and the file in each that its cook holds while it builds.
constexpr std::string_view kBuiltIn = "rawframe-material-";
constexpr std::string_view kHeld = "held";

/// Whether `directory` is one this user's cooks made, itself and not a link,
/// and `held` in it a file: another user's of that name, on a machine whose
/// temporary directory they share, is never opened.
bool ours(const std::filesystem::path& directory) {
    std::error_code failed;
#if !defined(_WIN32)
    struct stat found{};
    if (::lstat(directory.c_str(), &found) != 0 || found.st_uid != ::geteuid()) {
        return false;
    }
#endif
    return std::filesystem::is_directory(std::filesystem::symlink_status(directory, failed)) &&
           std::filesystem::is_regular_file(std::filesystem::symlink_status(directory / kHeld, failed));
}

/// `directory` and all in it, `held` last: one that cannot be cleared whole, a
/// tool still ending in it, is cleared by a later cook.
void clearAll(const std::filesystem::path& directory) {
    std::error_code failed;
    std::vector<std::filesystem::path> inside;
    for (std::filesystem::directory_iterator each{directory, failed}, end; !failed && each != end;
         each.increment(failed)) {
        if (each->path().filename() != kHeld) {
            inside.push_back(each->path());
        }
    }
    for (const std::filesystem::path& each : inside) {
        if (!failed) {
            std::filesystem::remove_all(each, failed);
        }
    }
    if (!failed) {
        std::filesystem::remove(directory / kHeld, failed);
        std::filesystem::remove(directory, failed);
    }
}

/// Takes away what cooks that were killed left there: each directory whose file
/// nobody holds. One without the file is just being made.
void clearLeft(const std::filesystem::path& temporary) {
    std::error_code failed;
    std::vector<std::filesystem::path> left;
    for (std::filesystem::directory_iterator each{temporary, failed}, end; !failed && each != end;
         each.increment(failed)) {
        if (each->path().filename().string().starts_with(kBuiltIn)) {
            left.push_back(each->path());
        }
    }
    for (const std::filesystem::path& directory : left) {
        if (!ours(directory)) {
            continue;
        }
        // Kept until all is gone, so no two cooks clear one directory.
        base::FileLock lock{directory / kHeld};
        if (lock.holder() == base::Holder::This) {
            clearAll(directory);
        }
    }
}

/// A directory of its own under the system's temporary one, made afresh
/// and open to its owner alone: a random name no one else can guess or
/// hold first, so nothing another user put there is read or written. What
/// the toolchain builds does not depend on where (the two cooks of one
/// source build in two places and are compared). `held` keeps other cooks from
/// clearing it.
result::Result<std::filesystem::path> freshDirectory(std::optional<base::FileLock>& held) {
    std::error_code failed;
    const std::filesystem::path kTemporary = std::filesystem::temp_directory_path(failed);
    if (!failed) {
        clearLeft(kTemporary);
    }
    for (std::size_t each = 0; !failed && each < 100; ++each) {
        const std::uint64_t kName = base::secureRandomWord();
        std::string named{kBuiltIn};
        for (std::size_t at = 0; at < 16; ++at) {
            named += "0123456789abcdef"[(kName >> (60 - (4 * at))) & 0xFU];
        }
        const std::filesystem::path kMade = kTemporary / named;
        if (std::filesystem::create_directory(kMade, failed)) {
            std::filesystem::permissions(kMade, std::filesystem::perms::owner_all, failed);
            if (failed) {
                std::error_code ignored;
                std::filesystem::remove(kMade, ignored);
                break;
            }
            // Held before it has its name, so another cook that clears never
            // finds it there and not held.
            static_cast<void>(held.emplace(kMade / "holding", true).holder());
            std::filesystem::rename(kMade / "holding", kMade / kHeld, failed);
            return kMade;
        }
    }
    return toolFailed("no directory of its own could be made to build a program material in");
}

std::vector<std::byte> bytesOf(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    const std::vector<char> kRead{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    std::vector<std::byte> made(kRead.size());
    std::ranges::transform(kRead, made.begin(), [](char each) {
        return static_cast<std::byte>(each);
    });
    return made;
}

/// What a program was built into: the scene's container and the shadow's, a
/// backend each.
struct Built {
    std::array<std::vector<std::byte>, material::kProgramContainers> scene;
    std::array<std::vector<std::byte>, material::kProgramContainers> shadow;
    /// The digest of the scene's shaders both are linked with.
    base::Bits128 digest;

    friend bool operator==(const Built&, const Built&) = default;
};

/// One run of the toolchain on one program, in a directory of its own, which
/// goes with it.
class Building {
public:
    Building() = default;
    Building(const Building&) = delete;
    Building& operator=(const Building&) = delete;
    ~Building() {
        child_.reset();
        if (building_ != nullptr) {
            building_->fetch_sub(1);
        }
        if (!work_.empty()) {
            clearAll(work_);
        }
    }

    result::Status start(const material::GeneratedSlang& generated, const ShaderTools& tools) {
        RAWFRAME_TRY_ASSIGN(work_, freshDirectory(held_));
        {
            std::ofstream written{work_ / "program.slang", std::ios::binary};
            written << generated.source;
        }
        if (!generated.bindings.empty()) {
            std::ofstream written{work_ / "program.json", std::ios::binary};
            written << generated.bindings;
        }
        building_ = tools.building;
        const std::size_t kBefore = building_->fetch_add(1);
        auto child = process::Child::start(process::ChildSettings{
            .program = tools.python,
            .arguments = {tools.generator.string(), "--material", (work_ / "program.slang").string(), work_.string()},
            .output = work_ / "toolchain.log",
            .stopsWithThis = true,
            .given = {{"JOBS", std::to_string(std::max<std::size_t>(1, tools.atOnce / (kBefore + 1)))}}});
        if (!child.has_value()) {
            return toolFailed("the shader toolchain did not start: " + std::string{child.error().description()});
        }
        child_.emplace(std::move(*child));
        return {};
    }

    result::Result<Built> finish() {
        std::optional<int> exited;
        while (!(exited = child_->exited()).has_value()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }
        if (*exited != 0) {
            const std::vector<std::byte> kLog = bytesOf(work_ / "toolchain.log");
            // Its end, where a tool's error and Python's exception are said.
            const std::size_t kKept = std::min<std::size_t>(kLog.size(), 2000);
            return toolFailed("the shader toolchain failed building a program material: " +
                              std::string{reinterpret_cast<const char*>(kLog.data() + (kLog.size() - kKept)), kKept});
        }
        constexpr std::array<std::string_view, material::kProgramContainers> kSuffixes = {
            ".mrsc", ".metal.mrsc", ".d3d12.mrsc"};
        Built made;
        const std::vector<std::byte> kTold = bytesOf(work_ / "program_scene.digest");
        const base::Bits128Parse kDigest =
            base::parseBits128Hex(std::string_view{reinterpret_cast<const char*>(kTold.data()), kTold.size()}.substr(
                0, base::kBits128HexDigits));
        if (!kDigest.parsed) {
            return toolFailed("the shader toolchain did not say which scene it linked a program material with");
        }
        made.digest = kDigest.value;
        for (std::size_t at = 0; at < kSuffixes.size(); ++at) {
            made.scene.at(at) = bytesOf(work_ / ("scene" + std::string{kSuffixes.at(at)}));
            made.shadow.at(at) = bytesOf(work_ / ("shadow" + std::string{kSuffixes.at(at)}));
        }
        return made;
    }

private:
    std::shared_ptr<std::atomic<std::size_t>> building_;
    std::filesystem::path work_;
    std::optional<base::FileLock> held_;
    std::optional<process::Child> child_;
};

/// Where a program is kept: a digest of all it is built from.
std::filesystem::path keptAt(const material::GeneratedSlang& generated, const ShaderTools& tools) {
    base::Sha256 key;
    key.update("rawframe.program.v1");
    key.update(tools.identity);
    key.update(std::to_string(generated.source.size()) + " ");
    key.update(generated.source);
    key.update(generated.bindings);
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string named;
    for (const std::byte kByte : key.finish()) {
        named += kHex[std::to_integer<unsigned>(kByte) >> 4U];
        named += kHex[std::to_integer<unsigned>(kByte) & 0xFU];
    }
    return tools.programs / named;
}

/// A kept program: its digest, then what encodeProgram writes of its
/// containers alone. None where it is not there whole.
std::optional<Built> kept(const std::filesystem::path& path) {
    const std::vector<std::byte> kFile = bytesOf(path);
    constexpr std::size_t kDigest = std::tuple_size_v<base::Sha256Digest>;
    if (kFile.size() <= kDigest ||
        !std::ranges::equal(std::span{kFile}.first(kDigest), base::sha256(std::span{kFile}.subspan(kDigest)))) {
        return std::nullopt;
    }
    auto read = material::decodeProgram(std::span{kFile}.subspan(kDigest));
    if (!read.has_value()) {
        return std::nullopt;
    }
    markUsed(path);
    return Built{.scene = std::move(read->containers), .shadow = std::move(read->shadows), .digest = read->scene};
}

/// A cache is only ever a saving: failing to fill it fails nothing.
void keep(const std::filesystem::path& path, const Built& built) {
    material::ProgramMaterial made;
    made.containers = built.scene;
    made.shadows = built.shadow;
    made.scene = built.digest;
    const std::vector<std::byte> kBytes = material::encodeProgram(made);
    const base::Sha256Digest kDigest = base::sha256(kBytes);
    static_cast<void>(put(path, {kDigest, kBytes}));
}

/// The program's containers. One to be kept is built twice at once and kept
/// only where both are the same, so what the cook's second time finds here
/// was compared as everything else it cooks is. Asked for one, it is kept
/// under another name, and is one of the two for a cook that asks for both,
/// unless they differ: that cook builds a second of its own.
result::Result<Built> buildProgram(const material::GeneratedSlang& generated, const ShaderTools& tools) {
    Building first;
    if (tools.programs.empty()) {
        RAWFRAME_TRY(first.start(generated, tools));
        return first.finish();
    }
    const std::filesystem::path kPlace = keptAt(generated, tools);
    if (std::optional<Built> found = kept(kPlace); found.has_value()) {
        return std::move(*found);
    }
    std::filesystem::path onceBuilt = kPlace;
    onceBuilt += ".once";
    std::optional<Built> before = kept(onceBuilt);
    if (tools.once && before.has_value()) {
        return std::move(*before);
    }
    Building second;
    RAWFRAME_TRY(first.start(generated, tools));
    const bool kTwo = !tools.once && !before.has_value();
    if (kTwo) {
        RAWFRAME_TRY(second.start(generated, tools));
    }
    RAWFRAME_TRY_ASSIGN(Built made, first.finish());
    const bool kDiffers = before.has_value() && made != *before;
    if (kDiffers) {
        RAWFRAME_TRY(second.start(generated, tools));
    }
    if (kTwo || kDiffers) {
        RAWFRAME_TRY_ASSIGN(before, second.finish());
    }
    if (tools.unchanged && !tools.unchanged()) {
        return toolFailed("a file of the shader toolchain changed while a program material was built; cook again");
    }
    if (before.has_value() && made != *before) {
        return std::unexpected<result::Error>{
            result::fail(result::ErrorClass::FailedPrecondition,
                         kCookDomain,
                         code(CookError::Nondeterministic),
                         "the shader toolchain built one program material in two ways")
                .error()};
    }
    keep(tools.once ? onceBuilt : kPlace, made);
    return made;
}

/// A graph the blob cannot fold, written as Slang and linked into the
/// scene's containers by the shader toolchain: a program material,
/// one variant at the high quality; for an instance's switched variant,
/// with the instance's `values` in place of the defaults, an axis
/// of its own.
result::Result<Artifact> cookProgram(const graph::Document& document,
                                     const ShaderTools& tools,
                                     const material::InstanceValues* values = nullptr) {
    RAWFRAME_TRY_ASSIGN(const material::GeneratedSlang kGenerated, material::generateSlang(document));
    RAWFRAME_TRY_ASSIGN(Built built, buildProgram(kGenerated, tools));
    material::ProgramMaterial made{.shading = kGenerated.shading,
                                   .blend = kGenerated.blend,
                                   .alphaCutoff = kGenerated.alphaCutoff,
                                   .doubleSided = kGenerated.doubleSided,
                                   .moves = kGenerated.moves,
                                   .transmits = kGenerated.transmits,
                                   .reachesBehind = kGenerated.reachesBehind,
                                   .scene = built.digest,
                                   .parameters = kGenerated.parameters,
                                   .textures = kGenerated.textures,
                                   .containers = std::move(built.scene),
                                   .shadows = std::move(built.shadow)};
    if (values != nullptr) {
        made.parameters = values->parameters;
        for (std::size_t slot = 0; slot < made.textures.size(); ++slot) {
            if (values->textures.at(slot) != 0) {
                made.textures[slot].texture.id = values->textures.at(slot);
            }
        }
    }
    std::vector<std::byte> bytes = material::encodeProgram(made);
    // What the toolchain wrote, checked as a runtime reads it.
    RAWFRAME_TRY(material::decodeProgram(bytes));
    return Artifact{.type = content::ResourceTypeId{material::kMaterialType},
                    .representation = *content::RepresentationId::parse(material::kProgramRepresentation),
                    .bytes = std::move(bytes),
                    .subassets = {},
                    .report = {{"variants", 1},
                               {"axes", values != nullptr ? 1 : 0},
                               {"variantsHeadroom", kVariantsPerMaterial - 1}}};
}

/// An instance of another surface material: its base read from its
/// source, its overrides made into the base's parameters, its base's
/// identity from the base's sidecar. Its base may be no instance itself.
/// One that overrides a static switch draws a variant of its own:
/// a program material, the toolchain's to build.
result::Result<Artifact> cookInstance(std::string_view text, const std::optional<ShaderTools>& tools, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const material::InstanceDocument kInstance, material::readInstance(text));
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kBaseBytes, reads.file(kInstance.base));
    const std::string_view kBaseText{reinterpret_cast<const char*>(kBaseBytes.data()), kBaseBytes.size()};
    if (material::namesBase(kBaseText)) {
        return std::unexpected<result::Error>{
            result::fail(result::ErrorClass::InvalidArgument,
                         kCookDomain,
                         code(CookError::BadReference),
                         "a material instance's base is a surface material's graph, never another instance")
                .error()
                .withContext("name", kInstance.base)};
    }
    RAWFRAME_TRY_ASSIGN(const graph::Document kBase, material::readMaterial(kBaseText));
    RAWFRAME_TRY_ASSIGN(const std::span<const std::byte> kSidecarBytes,
                        reads.file(kInstance.base + std::string{content::kSidecarSuffix}));
    RAWFRAME_TRY_ASSIGN(
        const content::Sidecar kSidecar,
        content::readSidecar({reinterpret_cast<const char*>(kSidecarBytes.data()), kSidecarBytes.size()}));
    RAWFRAME_TRY_ASSIGN(const material::InstanceValues kValues, material::instanceValues(kBase, kInstance.overrides));
    RAWFRAME_TRY_ASSIGN(const std::optional<graph::Document> kVariant,
                        material::switchedVariant(kBase, kInstance.overrides));
    if (kVariant.has_value()) {
        if (!tools.has_value()) {
            return toolFailed("this material instance switches its base to a variant of its own, which the shader "
                              "toolchain builds, and the cook was given none");
        }
        return cookProgram(*kVariant, *tools, &kValues);
    }
    return Artifact{.type = content::ResourceTypeId{material::kMaterialType},
                    .representation = *content::RepresentationId::parse(material::kInstanceRepresentation),
                    .bytes = material::encodeInstance(
                        {.base = kSidecar.id.value, .parameters = kValues.parameters, .textures = kValues.textures}),
                    .subassets = {},
                    .report = {{"variants", 0}, {"axes", 0}, {"variantsHeadroom", kVariantsPerMaterial}}};
}

result::Result<Artifact>
cookMaterial(std::span<const std::byte> source, const std::optional<ShaderTools>& tools, Reads& reads) {
    const std::string_view kText{reinterpret_cast<const char*>(source.data()), source.size()};
    if (material::namesBase(kText)) {
        return cookInstance(kText, tools, reads);
    }
    RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, material::readMaterial(kText));
    auto compiled = material::compileQualities(kDocument);
    if (compiled.has_value()) {
        return Artifact{.type = content::ResourceTypeId{material::kMaterialType},
                        .representation = *content::RepresentationId::parse(material::kMaterialRepresentation),
                        .bytes = material::encode(*compiled),
                        .subassets = {},
                        .report = reportOf(*compiled)};
    }
    // What the blob cannot fold, a program says.
    if (compiled.error().domain() != material::kMaterialDomain ||
        compiled.error().code() != material::code(material::MaterialError::Unsupported)) {
        return std::unexpected<result::Error>{std::move(compiled).error()};
    }
    if (!tools.has_value()) {
        return toolFailed("this material's graph needs its own program, which the shader toolchain builds, and the "
                          "cook was given none: " +
                          std::string{compiled.error().description()});
    }
    return cookProgram(kDocument, *tools);
}

/// A post process folds to one form: one variant.
result::Result<Artifact> cookPostProcess(std::span<const std::byte> source, std::string_view, Reads&) {
    const std::string_view kText{reinterpret_cast<const char*>(source.data()), source.size()};
    RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, material::readPostProcess(kText));
    RAWFRAME_TRY_ASSIGN(const material::PostProcess kCompiled, material::compilePostProcess(kDocument));
    return Artifact{.type = content::ResourceTypeId{material::kPostProcessType},
                    .representation = *content::RepresentationId::parse(material::kPostProcessRepresentation),
                    .bytes = material::encodePostProcess(kCompiled),
                    .subassets = {},
                    .report = {{"variants", 1}, {"axes", 0}, {"variantsHeadroom", kVariantsPerMaterial - 1}}};
}

/// A canvas material folds to one form: one variant.
result::Result<Artifact> cookCanvas(std::span<const std::byte> source, std::string_view, Reads&) {
    const std::string_view kText{reinterpret_cast<const char*>(source.data()), source.size()};
    RAWFRAME_TRY_ASSIGN(const graph::Document kDocument, material::readCanvas(kText));
    RAWFRAME_TRY_ASSIGN(const material::CanvasMaterial kCompiled, material::compileCanvas(kDocument));
    return Artifact{.type = content::ResourceTypeId{material::kCanvasMaterialType},
                    .representation = *content::RepresentationId::parse(material::kCanvasMaterialRepresentation),
                    .bytes = material::encodeCanvas(kCompiled),
                    .subassets = {},
                    .report = {{"variants", 1}, {"axes", 0}, {"variantsHeadroom", kVariantsPerMaterial - 1}}};
}

} // namespace

Importer materialImporter(std::optional<ShaderTools> tools) {
    const base::Sha256Digest kIdentity = tools.has_value() ? tools->identity : base::Sha256Digest{};
    return Importer{.identity = "rawframe.material",
                    .normalize = &normalize,
                    .cook =
                        [tools = std::move(tools)](std::span<const std::byte> source, std::string_view, Reads& reads) {
                            return cookMaterial(source, tools, reads);
                        },
                    .tools = kIdentity,
                    .slow = true};
}

Importer postProcessImporter() noexcept {
    return Importer{.identity = "rawframe.postprocess", .normalize = &normalize, .cook = &cookPostProcess};
}

Importer canvasImporter() noexcept {
    return Importer{.identity = "rawframe.canvasmaterial", .normalize = &normalize, .cook = &cookCanvas};
}

} // namespace rawframe::cook
