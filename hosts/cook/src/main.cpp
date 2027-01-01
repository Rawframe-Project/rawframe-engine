// The cook tool: cooks every sidecar-identified source under a
// directory into content-addressed artifacts, a content manifest, and a
// receipt; or, asked to map, gives each subasset a source holds and its
// sidecar does not map a new random identity, and writes the sidecar.
// Import tooling, run by an author or by CI; never part of a client or a
// server.
//
//   rawframe-cook [--target <profile>] [--jobs <count>] [--all] [--once] <sources> <output> [<cache>]
//   rawframe-cook --map <sources> [<source>]
//
// It cooks as many sources at once as the machine has processors, at most
// eight, or as `--jobs` says; what it writes is the same for any number.
//
// Textures, meshes, materials, light volumes and sounds, which take longest,
// are cooked last. Where another source is refused, the cook ends before them, as
// it would publish nothing; `--all` cooks them nevertheless, so the next cook
// finds them in the cache. What is refused is told at once, on the error
// output.
//
// Each source is cooked twice and the two compared, which finds an importer
// that does not write the same each time. `--once` cooks it once, for daily
// work: no Build is packed from that, and a cook without `--once` cooks once
// more what the cache has of one, and compares.
//
// The target profile is `any` unless named: `desktop`, `web`, `android`,
// `ios` or `android-etc2`, which chooses a texture's block compression
// (BC7, ASTC 4x4 on a phone, ETC2 on a phone without ASTC).
//
// Each source is told on standard output as it is begun
// (`cooking <n>/<count> <source>`), so a caller shows how far it is; a stop
// request (SIGTERM, or Ctrl+Break on Windows) stops the cook before the next
// source, publishing nothing, and it ends with 3 (the long-running
// operations).
//
// A material whose graph the blob cannot fold is built with the shader
// toolchain: the engine's tools/gen_shaders.py run by the python3 on
// the path (`python` or `py` on Windows), with the pinned Slang compiler
// RAWFRAME_SLANGC names or the slangc on the path, and dxc, spirv-cross,
// spirv-val, spirv-dis and spirv-as on the path; or the toolchain Studio's
// package lays beside this tool in `shader-tools`. Without them such
// a material is refused, and every other source cooks as before.

#include "rawframe/host/main.h"

#include "generated/program_scene_digest.h"
#include "rawframe/base/bits128.h"
#include "rawframe/base/processor.h"
#include "rawframe/base/secure_random.h"
#include "rawframe/base/sha256.h"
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
#include "rawframe/execution/parallelism.h"
#include "rawframe/process/child.h"
#include "rawframe/process/self.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

/// How many sources are cooked at once where no one says. A program material
/// is built twice at once, by as many compilers as this shared among the
/// programs being built, one each at the least: 28 at the most for eight
/// materials, some 130 MB each. A large texture takes some hundred megabytes.
constexpr std::size_t kMostJobsUnasked = 8;

/// The file a failure is about: its last `path`, any before it being a
/// place in the file.
std::string_view fileOf(const rawframe::result::Error& error) {
    std::string_view file;
    for (const auto& field : error.context()) {
        file = field.key == "path" ? field.value : file;
    }
    return file;
}

/// One failure on one line: the file, the place in it, what is wrong, and
/// whatever else the error holds. An editor reads the file up to the first
/// colon. `why` is what this tool knows of the reason besides.
void print(const rawframe::result::Error& error, std::string_view why = {}) {
    const std::string_view kFile = fileOf(error);
    std::string line{"rawframe-cook: "};
    line += kFile;
    line += ": ";
    std::string more;
    for (const auto& field : error.context()) {
        if (field.value.empty() || (field.key == "path" && field.value == kFile)) {
            continue;
        }
        if (field.key == "path") {
            line += std::string{field.value} + ": ";
        } else if (field.key == "subasset") {
            more = ": " + std::string{field.value} + more;
        } else {
            more += " (" + std::string{field.key} + ": " + std::string{field.value} + ")";
        }
    }
    line += error.description();
    line += more;
    line += why;
    std::fprintf(stderr, "%s\n", line.c_str());
}

/// What a compiler said of a source that failed, each line set in under its
/// failure's, so none reads as a failure of its own.
void printSaid(std::string_view rest) {
    while (!rest.empty()) {
        const std::string_view kLine = rest.substr(0, rest.find('\n'));
        std::fprintf(stderr, "  %.*s\n", static_cast<int>(kLine.size()), kLine.data());
        rest.remove_prefix(std::min(kLine.size() + 1, rest.size()));
    }
}

/// A new random identity, its first half never nought: a game knows a
/// subasset by it.
rawframe::content::ResourceId freshIdentity() {
    rawframe::base::Bits128 made{.high = rawframe::base::secureRandomWord(), .low = rawframe::base::secureRandomWord()};
    while (made.high == 0) {
        made.high = rawframe::base::secureRandomWord();
    }
    return rawframe::content::ResourceId{made};
}

/// The program named `name` in the first directory of the path that has
/// one, with the system's ending for a program (`.exe` on Windows, whose
/// path is split at `;`, and never its WindowsApps aliases); an empty path
/// for none.
std::filesystem::path onPath(std::string_view name) {
#if defined(_WIN32)
    constexpr char kSeparator = ';';
    const std::string kFile = std::string{name} + ".exe";
#else
    constexpr char kSeparator = ':';
    const std::string kFile{name};
#endif
    const char* kPath = std::getenv("PATH");
    std::string_view path = kPath != nullptr ? kPath : "";
    while (!path.empty()) {
        const std::size_t kEnd = std::min(path.find(kSeparator), path.size());
        const std::string_view kDirectory = path.substr(0, kEnd);
        const std::filesystem::path kFound = std::filesystem::path{std::string{kDirectory}} / kFile;
        std::error_code unknown;
        // Windows' WindowsApps holds python.exe that opens the Store.
        if (!kDirectory.ends_with("WindowsApps") && std::filesystem::is_regular_file(kFound, unknown)) {
            return kFound;
        }
        path.remove_prefix(std::min(kEnd + 1, path.size()));
    }
    return {};
}

/// The program `name` in the `bin` of a toolchain packaged beside this
/// tool; an empty path for none.
std::filesystem::path packagedTool(const std::filesystem::path& packaged, std::string_view name) {
#if defined(_WIN32)
    const std::filesystem::path kBeside = packaged / "bin" / (std::string{name} + ".exe");
#else
    const std::filesystem::path kBeside = packaged / "bin" / std::string{name};
#endif
    std::error_code error;
    return std::filesystem::is_regular_file(kBeside, error) ? kBeside : std::filesystem::path{};
}

/// The digest of the scene a program is linked with, as the generator tells
/// it: of the sources a program can import, of no other shader, and of the
/// tools that make a program. Else what it said.
std::expected<std::string, std::string> programScene(const std::filesystem::path& python,
                                                     const std::filesystem::path& generator) {
    namespace fs = std::filesystem;
    std::error_code ignored;
    std::array<char, rawframe::base::kBits128HexDigits> name{};
    rawframe::base::formatBits128Hex(freshIdentity().value, name);
    const fs::path kInto =
        fs::temp_directory_path(ignored) / ("rawframe-scene-" + std::string{name.data(), name.size()});
    fs::create_directories(kInto, ignored);
    const fs::path kLog = kInto / "said";
    auto child = rawframe::process::Child::start(
        {.program = python, .arguments = {generator.string(), "--program-scene", kInto.string()}, .output = kLog});
    std::string told;
    std::string said;
    if (child.has_value()) {
        std::optional<int> exited;
        while (!(exited = child->exited()).has_value()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        std::ifstream file{kInto / "program_scene.digest"};
        if (*exited == 0) {
            std::getline(file, told);
        }
        // An error of Python's ends with what went wrong.
        std::ifstream log{kLog};
        for (std::string line; std::getline(log, line);) {
            said = line.empty() ? said : line;
        }
    } else {
        said = child.error().description();
    }
    fs::remove_all(kInto, ignored);
    if (told.empty()) {
        return std::unexpected{generator.string() + " run by " + python.string() + " failed" +
                               (said.empty() ? std::string{} : ": " + said)};
    }
    return told;
}

/// The shader toolchain where all of it is found, its identity the
/// digest of every file that has a say in a program: the generator, Maul
/// RHI's tools and the contract its container writer reads, the sources of
/// the scene a program is linked with, the Slang compiler with its libraries,
/// dxc, spirv-cross, spirv-val, spirv-dis, and spirv-as; else why there is
/// none: what is missing and where it was looked for, or that it is another
/// engine's. A toolchain packaged beside this tool (`shader-tools`, as Studio's package
/// lays one out) is taken first: the generator and the sources under
/// it as in the engine's tree, the programs in its `bin`; else the engine
/// tree's generator this tool was built from, and the programs on the path
/// (the Slang compiler where RAWFRAME_SLANGC names it, unless the package
/// has its own). Python is `python3`, or on Windows `python` or `py`.
std::expected<rawframe::cook::ShaderTools, std::string> shaderTools(const std::optional<std::filesystem::path>& cache) {
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path kFolder = fs::canonical(rawframe::process::ownExecutable(), error).parent_path();
    const fs::path kPackaged = kFolder / "shader-tools";
    const fs::path kBesideGenerator = kPackaged / "tools" / "gen_shaders.py";
    const bool kBeside = fs::is_regular_file(kBesideGenerator, error);
    // Only where the tool lies as it was built: from anywhere else that way
    // leads to somebody else's file.
    const bool kBuilt = kFolder.filename() == "cook" && kFolder.parent_path().filename() == "hosts";
    const fs::path kGenerator = kBeside  ? kBesideGenerator
                                : kBuilt ? (kFolder / RAWFRAME_SHADER_GENERATOR).lexically_normal()
                                         : fs::path{};
    const auto kTool = [&kPackaged](std::string_view name) {
        const fs::path kFound = packagedTool(kPackaged, name);
        return kFound.empty() ? onPath(name) : kFound;
    };
    const char* kNamed = std::getenv("RAWFRAME_SLANGC");
    const fs::path kOwnSlangc = packagedTool(kPackaged, "slangc");
    const fs::path kSlangc = !kOwnSlangc.empty() ? kOwnSlangc : kNamed != nullptr ? fs::path{kNamed} : onPath("slangc");
    fs::path python = onPath("python3");
#if defined(_WIN32)
    // Python's installer for Windows puts `py` on the path by default, and
    // `python` only when asked to.
    for (const std::string_view kName : {"python", "py"}) {
        if (python.empty()) {
            python = onPath(kName);
        }
    }
#endif
    const fs::path kDxc = kTool("dxc");
    const fs::path kCross = kTool("spirv-cross");
    const fs::path kValidator = kTool("spirv-val");
    const fs::path kDisassembler = kTool("spirv-dis");
    const fs::path kAssembler = kTool("spirv-as");
    std::string missing;
    const auto kLacks = [&missing](std::string_view what) {
        missing += (missing.empty() ? "" : ", ") + std::string{what};
    };
    if (!fs::is_regular_file(kGenerator, error)) {
        const fs::path kNone = fs::is_directory(kPackaged, error) ? kBesideGenerator : kPackaged;
        return std::unexpected{"there is no " + kNone.string()};
    }
    if (!fs::is_regular_file(kSlangc, error)) {
        kLacks(kNamed != nullptr && kOwnSlangc.empty() ? "slangc (RAWFRAME_SLANGC names " + std::string{kNamed} + ")"
                                                       : std::string{"slangc"});
    }
    if (python.empty()) {
        kLacks("python3");
    }
    for (const auto& [kName, kFound] : {std::pair<std::string_view, const fs::path&>{"dxc", kDxc},
                                        {"spirv-cross", kCross},
                                        {"spirv-val", kValidator},
                                        {"spirv-dis", kDisassembler},
                                        {"spirv-as", kAssembler}}) {
        if (kFound.empty()) {
            kLacks(kName);
        }
    }
    if (!missing.empty()) {
        return std::unexpected{missing + " found neither in " + (kPackaged / "bin").string() + " nor on the path"};
    }
    const fs::path kRoot = kGenerator.parent_path().parent_path();
    std::vector<fs::path> files = {kGenerator,
                                   kRoot / "third_party" / "maul-rhi" / "contract" / "mrhi.json",
                                   kSlangc,
                                   kDxc,
                                   kCross,
                                   kValidator,
                                   kDisassembler,
                                   kAssembler};
    std::error_code failed;
    for (const fs::path& kDirectory : {kRoot / "third_party" / "maul-rhi" / "tools",
                                       kRoot / "modules" / "render_scene_gpu" / "shaders",
                                       kRoot / "modules" / "render" / "shaders",
                                       kSlangc.parent_path().parent_path() / "lib"}) {
        std::vector<fs::path> held;
        for (const fs::directory_entry& each : fs::directory_iterator{kDirectory, failed}) {
            std::error_code unknown;
            if (each.is_regular_file(unknown)) {
                held.push_back(each.path());
            }
        }
        std::ranges::sort(held);
        files.insert(files.end(), held.begin(), held.end());
    }
    // On Windows the Slang compiler's libraries are beside it.
    std::vector<fs::path> libraries;
    for (const fs::directory_entry& each : fs::directory_iterator{kSlangc.parent_path(), failed}) {
        std::error_code unknown;
        if (each.is_regular_file(unknown) && each.path().extension() == ".dll") {
            libraries.push_back(each.path());
        }
    }
    std::ranges::sort(libraries);
    files.insert(files.end(), libraries.begin(), libraries.end());
    // Kept in the cook's cache under a stamp of each file's path, size, and
    // time last written, so a cook digests the toolchain (hundreds of
    // megabytes: Slang's and dxc's libraries, 16 s on the Windows test
    // machine) only when a file of it changed; one changed with its size
    // and time kept is missed, as a compiler cache misses it.
    const auto kStampOf = [](std::span<const fs::path> of) {
        rawframe::base::Sha256 stamped;
        std::error_code unread;
        for (const fs::path& kFile : of) {
            const auto kSize = fs::file_size(kFile, unread);
            const auto kWritten = fs::last_write_time(kFile, unread);
            stamped.update(kFile.generic_string());
            stamped.update(std::to_string(kSize) + " " +
                           std::to_string(static_cast<long long>(kWritten.time_since_epoch().count())));
        }
        return stamped.finish();
    };
    const rawframe::base::Sha256Digest kStamp = kStampOf(files);
    rawframe::cook::ShaderTools tools{.python = python,
                                      .generator = kGenerator,
                                      .programs = cache.has_value() ? *cache / "programs" : fs::path{},
                                      .unchanged = [files, kStamp, kStampOf] {
                                          return kStampOf(files) == kStamp;
                                      }};
    // One file for each stamp, so trees that share a cache, each with a
    // toolchain of its own, neither overwrite nor mix theirs.
    std::string stampName;
    for (const std::byte kByte : kStamp) {
        constexpr std::string_view kHex = "0123456789abcdef";
        stampName += kHex[std::to_integer<unsigned>(kByte) >> 4U];
        stampName += kHex[std::to_integer<unsigned>(kByte) & 0xFU];
    }
    // Under the engine's own scene: another engine's cook takes other tools.
    const std::string_view kEngine{reinterpret_cast<const char*>(kProgramScene.data()),
                                   rawframe::base::kBits128HexDigits};
    const fs::path kKept = cache.has_value() ? *cache / "toolchains" / kEngine / stampName : fs::path{};
    if (cache.has_value()) {
        if (std::FILE* file = std::fopen(kKept.string().c_str(), "rb"); file != nullptr) {
            const bool kRead =
                std::fread(tools.identity.data(), 1, tools.identity.size(), file) == tools.identity.size();
            std::fclose(file);
            if (kRead) {
                return tools;
            }
        }
    }
    const std::expected<std::string, std::string> kScene = programScene(python, kGenerator);
    if (!kScene.has_value()) {
        return std::unexpected{kScene.error()};
    }
    // Linked with another scene, no program is one this engine draws with.
    if (*kScene != kEngine) {
        // In the tree it was built in, a shader was changed since.
        const bool kOwn = kRoot != kPackaged;
        return std::unexpected{"those in " + kRoot.string() + (kOwn ? "" : " are another engine's, which") +
                               " link with scene " + *kScene + " where this " + (kOwn ? "cook's engine" : "one") +
                               " draws with " + std::string{kEngine} +
                               (kOwn ? "; run tools/gen_shaders.py there and build again" : "")};
    }
    rawframe::base::Sha256 identity;
    identity.update("rawframe.toolchain.v2 " + *kScene);
    for (const fs::path& kFile : files) {
        // The shaders have their say through the scene's digest.
        if (kFile.parent_path().filename() == "shaders") {
            continue;
        }
        const auto kDigest = rawframe::cook::digestOfFile(kFile);
        if (!kDigest.has_value()) {
            return std::unexpected{kFile.string() + " cannot be read"};
        }
        identity.update(kFile.filename().string());
        identity.update(*kDigest);
    }
    tools.identity = identity.finish();
    if (cache.has_value()) {
        fs::create_directories(kKept.parent_path(), failed);
        if (std::FILE* file = std::fopen(kKept.string().c_str(), "wb"); file != nullptr) {
            static_cast<void>(std::fwrite(tools.identity.data(), 1, tools.identity.size(), file));
            std::fclose(file);
        }
    }
    return tools;
}

} // namespace

int main(int argc, char** argv) {
    if (!rawframe::base::processorRuns("rawframe-cook")) {
        return rawframe::base::kProcessorRefusedExit;
    }
    // A target profile and how many sources to cook at once first, where
    // they are named.
    std::string target = "any";
    std::size_t jobs = std::min(rawframe::execution::effectiveParallelism(), kMostJobsUnasked);
    bool all = false;
    bool once = false;
    while (argc >= 3) {
        const std::string_view kNamed{argv[1]};
        if (kNamed == "--all") {
            all = true;
            argv += 1;
            argc -= 1;
            continue;
        }
        if (kNamed == "--once") {
            once = true;
            argv += 1;
            argc -= 1;
            continue;
        }
        const std::string_view kGiven{argv[2]};
        if (kNamed == "--target") {
            target = kGiven;
        } else if (kNamed == "--jobs") {
            const auto kRead = std::from_chars(kGiven.data(), kGiven.data() + kGiven.size(), jobs);
            if (kRead.ec != std::errc{} || kRead.ptr != kGiven.data() + kGiven.size() || jobs == 0) {
                std::fputs("rawframe-cook: --jobs takes a number from 1\n", stderr);
                return 2;
            }
        } else {
            break;
        }
        argv += 2;
        argc -= 2;
    }
    const bool kMap = (argc == 3 || argc == 4) && std::string_view{argv[1]} == "--map" && target == "any";
    if (!kMap && argc != 3 && argc != 4) {
        std::fputs("usage: rawframe-cook [--target <profile>] [--jobs <count>] [--all] [--once] <sources> <output> "
                   "[<cache>]\n"
                   "       rawframe-cook --map <sources> [<source>]\n",
                   stderr);
        return 2;
    }
    // The tool's own bytes are its identity in every cook key.
    const auto kToolchain = rawframe::cook::digestOfFile(rawframe::process::ownExecutable());
    if (!kToolchain.has_value()) {
        std::fputs("rawframe-cook: cannot read its own executable\n", stderr);
        return 1;
    }
    auto tools = shaderTools(!kMap && argc == 4 ? std::optional<std::filesystem::path>{argv[3]} : std::nullopt);
    const std::string kNoTools = tools.has_value() ? std::string{} : " (no shader tools: " + tools.error() + ")";
    if (tools.has_value()) {
        tools->once = once;
        tools->atOnce = jobs;
    }
    const std::vector<rawframe::cook::Importer> kImporters =
        rawframe::cook::engineImporters(tools.has_value() ? std::optional{*std::move(tools)} : std::nullopt);
    if (kMap) {
        // One source alone where named, its path under the sources.
        const auto kReport = rawframe::cook::mapSubassets(
            argv[2], kImporters, &freshIdentity, argc == 4 ? std::optional<std::string>{argv[3]} : std::nullopt);
        if (!kReport.has_value()) {
            print(kReport.error());
            return 2;
        }
        for (const auto& [kSidecar, kKeys] : kReport->written) {
            for (const std::string& key : kKeys) {
                std::printf("%s: %s\n", kSidecar.c_str(), key.c_str());
            }
        }
        for (const auto& failure : kReport->failures) {
            print(failure);
        }
        std::printf("mapped %zu sidecars, failed %zu\n", kReport->written.size(), kReport->failures.size());
        return kReport->failures.empty() ? 0 : 1;
    }
    rawframe::cook::CookRequest request{.sources = argv[1],
                                        .output = argv[2],
                                        .cache = std::nullopt,
                                        .importers = kImporters,
                                        .toolchain = *kToolchain,
                                        .target = target,
                                        .atOnce = jobs,
                                        .once = once,
                                        .goesOn = all};
    if (argc == 4) {
        request.cache = argv[3];
    }
    rawframe::host::installStopBridge();
    request.step = [](const rawframe::cook::CookStep& step) {
        if (rawframe::host::stopRequested().load(std::memory_order_acquire)) {
            return false;
        }
        std::printf("cooking %zu/%zu %.*s\n",
                    step.index + 1,
                    step.count,
                    static_cast<int>(step.source.size()),
                    step.source.data());
        std::fflush(stdout);
        return true;
    };
    request.refused = [&kNoTools](const rawframe::result::Error& failure, std::string_view said) {
        // Without the shader tools, a tool that failed is theirs.
        const bool kWants = failure.domain() == rawframe::cook::kCookDomain &&
                            failure.code() == rawframe::cook::code(rawframe::cook::CookError::ToolFailed);
        print(failure, kWants ? std::string_view{kNoTools} : std::string_view{});
        printSaid(said);
    };
    const auto kReport = rawframe::cook::cookSources(request);
    if (!kReport.has_value()) {
        print(kReport.error());
        return 2;
    }
    if (kReport->stopped) {
        std::printf("stopped, cooked %zu, reused %zu, published nothing\n", kReport->cooked, kReport->reused);
        return 3;
    }
    std::printf("cooked %zu, reused %zu, failed %zu\n", kReport->cooked, kReport->reused, kReport->failures.size());
    for (const auto& [kSource, kSides] : kReport->uncompressed) {
        std::printf("%s is %lld by %lld: a device takes no picture in blocks whose sides are no multiples of four, so "
                    "it stays uncompressed and takes four times the memory; %lld by %lld would not\n",
                    kSource.c_str(),
                    static_cast<long long>(kSides.width),
                    static_cast<long long>(kSides.height),
                    static_cast<long long>((kSides.width + 3) / 4 * 4),
                    static_cast<long long>((kSides.height + 3) / 4 * 4));
    }
    for (const auto& [kGraph, kStates] : kReport->deadEnds) {
        for (const std::string& state : kStates) {
            std::printf(
                "%s: no transition leads out of a state of a machine with a target, node and state %s: a figure "
                "there goes to no other, whatever the target says. Right for one that is taken away\n",
                kGraph.c_str(),
                state.c_str());
        }
    }
    for (const auto& [kGame, kStates] : kReport->unsaidStates) {
        for (const std::string& state : kStates) {
            std::printf("%s: the enum that sends a graph has no case for one of its states or shots, graph, node and "
                        "name %s: the program can neither send a figure there nor stop at it\n",
                        kGame.c_str(),
                        state.c_str());
        }
    }
    for (const auto& [kGame, kClips] : kReport->soundsElsewhere) {
        for (const std::string& clip : kClips) {
            std::printf("%s: a sound plays %s, which is no sound clip among these sources: another Package has to "
                        "bring it. Without it no client starts, or, if the sound is on demand, it goes unheard\n",
                        kGame.c_str(),
                        clip.c_str());
        }
    }
    for (const auto& [kGame, kHeld] : kReport->heldSounds) {
        constexpr double kMebibyte = 1024.0 * 1024.0;
        std::printf("%s: its sounds take %.1f MiB decoded, and a client holds %.0f: the last of them, in the order it "
                    "declares them, go unheard. The longest:\n",
                    kGame.c_str(),
                    static_cast<double>(kHeld.bytes) / kMebibyte,
                    static_cast<double>(request.heldSoundBytes) / kMebibyte);
        for (const auto& [kClip, kBytes] : kHeld.clips | std::views::take(8)) {
            std::printf("  %s, %.1f MiB\n", kClip.c_str(), static_cast<double>(kBytes) / kMebibyte);
        }
        std::printf("give a sound of long ones \"loading\": \"stream\", and its clips \"tier\": \"opus\"\n");
    }
    if (kReport->differed > 0) {
        std::printf("%zu differed from what a cook with --once had left in the cache, and took its place: a tool "
                    "was changed since, or an importer does not always write the same\n",
                    kReport->differed);
    }
    if (kReport->left > 0) {
        std::printf("%zu textures, meshes, materials, light volumes and sounds left until the others cook "
                    "(--all cooks them now)\n",
                    kReport->left);
    }
    return kReport->failures.empty() ? 0 : 1;
}
