// The export tool (the standalone export: a headless operation over the
// one container model, with receipts):
// a game made into a folder that plays on this machine with nothing else.
// It runs the cook and the build tool as they run for any Build (the game
// cooked, packed into a Build signed by the publisher's key, installed into
// the folder's library, which pins the publisher's key set, and named by a
// Composition), copies the dedicated server, the client, and the launcher
// beside it, and writes their configurations: the launcher starts the
// server on this machine's loopback, at the port given or else at one nothing
// holds, and beside it the client, which plays it pinned to the certificate the
// server makes as it starts.
//
//   rawframe-export <game directory> <output directory> [--game <file>]
//                   [--port <port>] [--version <version>] [--tools <directory>]
//                   [--key <secret key> --publisher <name>] [--target web]
//                   [--target android --address <host>
//                    [--android-client <library> --packager <script> [--package <name>]
//                     [--android-keystore <file> --android-key-alias <alias>]]]
//                   [--target ios --address <host> [--ios-client <application>]]
//                   [--follow <origin> [--channel <channel>]] [--title <title>]
//                   [--icon <image>]
//
// With `--key`, the Build is signed by that secret (`rawframe-build key`
// writes it beside `<publisher>.keys`, which the folder's library pins);
// the secret is read, never copied. Without it, a key is made for this
// export under the publisher `local`, and its secret deleted once the Build
// is signed.
//
// The client's window, or the page of a web export, carries `--title`, the
// game's directory name unless given. A native folder's window has the icon
// `--icon` names, a square image of 16 pixels a side or more (PNG, JPEG, BMP,
// or TGA), else the game's own `icon.png` where it has one.
//
// The game is `<directory name>.game` unless named. The tools (rawframe-cook,
// rawframe-build, rawframe-server, rawframe-client, rawframe-play) are found
// beside this program unless `--tools` names their directory, or a
// `--<tool> <path>` names one (`--cook`, `--build`, `--server`, `--client`,
// `--play`). The output directory must not exist, or be empty. Running the
// folder's launcher, named after the game's directory (`rawframe-play` where
// that name is one of the other programs'), plays the game;
// `export.receipt` lists what was
// written, each file's SHA-256, the Build's root, and the Composition.
//
// The folder's library is installed as `rawframe-install` leaves one: its
// Composition kept under `compositions/` and named active by `installed`,
// so the server and the client play the library's active Composition.
// With `--follow`, the game follows its subject's channel
// (`stable` unless `--channel` names another) on that origin, a directory
// or an http or https URL: `rawframe-install` is copied beside the
// launcher, found as the other tools are (`--install`), and the launcher
// runs its `follow` before each play, so a Release the publisher points the
// channel at is installed, verified against the key set the library pins,
// before the game starts.
//
// With `--target web` the game is packed for the web and the folder
// holds a site and its server instead. `web/` is served as it is by any
// static file server: its page (`index.html`, with the page's modules under
// `page/`), the web client (`client.wasm`), Maul Window's and Maul RHI's
// page sides, the Composition, the library, and `play.json`, which names
// them, the title, the configuration the client plays, and the server's port.
// `server/` holds the dedicated server and its configuration: it listens on
// every address at the port, for browsers over WebTransport, with an
// identity made as it starts, whose fingerprint it writes into `web/` for
// the page to trust; the page reaches it on the host the page came from.
// The web client and the page sides are found under `<tools>/web/`
// (`rawframe-web-client.wasm`, `maul-window.mjs`, `maul-rhi.mjs`,
// `maul-ui.mjs`, and `page/`, the page's own files) unless named
// (`--web-client`, `--maul-window`, `--maul-rhi`, `--maul-ui`, `--page`).
//
// With `--target android` the game is packed for Android and the
// folder holds what its package carries and the server it plays on.
// `android/game/` is the directory `tools/android_apk.sh` carries into the
// client's package: the library with its active Composition, and the
// client's configuration, pinned to the server's identity and reaching it at
// `--address`, the host or IP address a phone reaches the server's machine
// by. `server/` holds the dedicated server, listening on every address at
// the port with that identity, which the export makes once (a self-signed
// P-256 certificate and its key, `server/identity.pem` and
// `server/identity.key`): a package is made once and cannot read a
// fingerprint a server writes as it starts, as a page or a native folder
// does. The identity is the game server's secret; the package holds only its
// fingerprint. With `--android-client` (the Android build's
// `librawframe_client.so`) and `--packager` (`tools/android_apk.sh`, which
// finds the SDK by ANDROID_HOME), the export makes the package itself,
// `android/<name>.apk`, named `<publisher>.<name>` unless `--package` names
// it. With `--android-keystore` and `--android-key-alias`, the
// publisher's key signs a release package, not debuggable, the keystore's
// password read by the packager from RAWFRAME_ANDROID_KEYSTORE_PASSWORD and
// never given on a command line.
//
// With `--target ios` the game is packed for iOS as for Android:
// `ios/game/` holds what the application carries, read by the iOS client
// from `game/` in its bundle, and `server/` the server it plays on,
// pinned the same way. With `--ios-client` (the iOS build's
// `rawframe-client.app`) the export makes the application itself,
// `ios/<name>.app`, the client's bundle with `ios/game/` in it as `game/`,
// identified as `<publisher>.<name>` and named by the title. It is for the
// simulator, whose applications need no signature; one for a device is
// signed by its publisher, which this does not do yet.

#include "folders.h"
#include "licenses.h"
#include "rawframe/base/sha256.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/content/composition_record.h"
#include "rawframe/content/library.h"
#include "rawframe/content/named_path.h"
#include "rawframe/document/json.h"
#include "rawframe/document/source_text.h"
#include "rawframe/input/actions.h"
#include "rawframe/network_quic/certificate.h"
#include "rawframe/process/child.h"
#include "rawframe/process/self.h"
#include "rawframe/release/release.h"
#include "rawframe/texture/texture.h"
#include "rawframe/texture_import/import.h"
#include "rawframe/world_kest/game.h"
#include "rawframe/world_kest/loading_picture.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace rawframe;
using namespace rawframe::export_tool;

std::string hexOf(const base::Sha256Digest& digest) {
    static constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text;
    for (const std::byte kByte : digest) {
        text += kDigits[std::to_integer<unsigned>(kByte) >> 4U];
        text += kDigits[std::to_integer<unsigned>(kByte) & 15U];
    }
    return text;
}

/// Runs a tool to its end and returns what it printed, or nothing (with why
/// said) when it did not end with code 0.
std::optional<std::string> runTool(const fs::path& program, std::vector<std::string> arguments, const fs::path& log) {
    auto child = process::Child::start(
        {.program = program, .arguments = std::move(arguments), .output = log, .stopsWithThis = true});
    if (!child.has_value()) {
        std::fprintf(stderr, "rawframe-export: %s cannot be started\n", program.string().c_str());
        return std::nullopt;
    }
    while (!child->exited().has_value()) {
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    auto printed = readText(log);
    if (*child->exited() != 0 || !printed.has_value()) {
        std::fprintf(stderr,
                     "rawframe-export: %s failed:\n%s",
                     program.filename().string().c_str(),
                     printed.value_or("").c_str());
        return std::nullopt;
    }
    return printed;
}

/// The word after `label` in a tool's line `<label> <word> ...`.
std::optional<std::string> wordAfter(const std::string& printed, std::string_view label) {
    const std::string kPrefix = std::string{label} + " ";
    std::size_t at = 0;
    while (at < printed.size()) {
        const std::size_t kEnd = printed.find('\n', at);
        std::string_view line{printed.data() + at, (kEnd == std::string::npos ? printed.size() : kEnd) - at};
        // A Windows tool's text output ends its lines with a carriage
        // return too, which is no part of the line's last word.
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        const std::string_view kLine = line;
        if (kLine.starts_with(kPrefix)) {
            const std::string_view kRest = kLine.substr(kPrefix.size());
            return std::string{kRest.substr(0, kRest.find(' '))};
        }
        at = kEnd == std::string::npos ? printed.size() : kEnd + 1;
    }
    return std::nullopt;
}

/// A control as a player reads it, not as the action set names it:
/// `key_a` is A, `arrow_up` the up arrow, `face_south` the bottom face
/// button, `trigger_left` the left trigger.
std::string controlText(std::string_view name) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 19> kNamed = {{
        {"space", "Space"},
        {"arrow_up", "up arrow"},
        {"arrow_down", "down arrow"},
        {"enter", "Enter"},
        {"escape", "Esc"},
        {"tab", "Tab"},
        {"backspace", "Backspace"},
        {"face_south", "bottom face button (A, Cross)"},
        {"face_east", "right face button (B, Circle)"},
        {"face_west", "left face button (X, Square)"},
        {"face_north", "top face button (Y, Triangle)"},
        {"stick_left_click", "left stick press"},
        {"stick_right_click", "right stick press"},
        {"start", "Start"},
        {"select", "Select"},
        {"guide", "Guide"},
        {"middle", "middle button"},
        {"wheel_y", "wheel"},
        {"motion", "movement"},
    }};
    if (const auto kFound = std::ranges::find(kNamed, name, &std::pair<std::string_view, std::string_view>::first);
        kFound != kNamed.end()) {
        return std::string{kFound->second};
    }
    std::string text;
    if (name.starts_with("key_") || name.starts_with("digit_")) {
        for (const char kLetter : name.substr(name.find('_') + 1)) {
            text += static_cast<char>(std::toupper(static_cast<unsigned char>(kLetter)));
        }
        return text;
    }
    if (name.size() <= 3 && name.starts_with('f')) {
        return "F" + std::string{name.substr(1)};
    }
    if (name.starts_with("dpad_")) {
        return "D-pad " + std::string{name.substr(5)};
    }
    if (name == "left" || name == "right") {
        return std::string{name} + " button";
    }
    // `<thing>_left` is the left thing, and the rest is read with spaces.
    std::string_view rest = name;
    for (const std::string_view kSide : {std::string_view{"left"}, std::string_view{"right"}}) {
        if (rest.ends_with("_" + std::string{kSide})) {
            text = std::string{kSide} + " ";
            rest.remove_suffix(kSide.size() + 1);
        }
    }
    for (const char kLetter : rest) {
        text += kLetter == '_' ? ' ' : kLetter;
    }
    return text;
}

/// A binding as a player reads it: its device, then its control, or each
/// of a pair's or a quad's by what it does.
std::string bindingText(const rawframe::input::Binding& binding) {
    using rawframe::input::Composite;
    std::string text{rawframe::input::nameOf(binding.device)};
    const auto kControl = [&binding](std::size_t at) {
        return controlText(rawframe::input::nameOf(binding.controls.at(at)));
    };
    if (binding.composite == Composite::None) {
        return text + " " + kControl(0);
    }
    if (binding.composite == Composite::Pair) {
        return text + " " + kControl(0) + " and " + kControl(1);
    }
    return text + " " + kControl(0) + ", " + kControl(1) + ", " + kControl(2) + ", " + kControl(3) +
           " (up, down, left, right)";
}

/// The launcher's name in an exported folder: the game's directory, as a
/// player looks for it (`stalls.exe`), unless that is a name the folder's
/// other programs have.
std::string launcherOf(const std::string& game) {
    if (game.empty() || game == "rawframe-server" || game == "rawframe-client" || game == "rawframe-install") {
        return "rawframe-play";
    }
    return game;
}

/// The C++ runtime's libraries the programs import on Windows, from beside
/// this tool (where Studio's package keeps them) or else the system's
/// directory; Microsoft lets an application carry them in its own folder.
/// None elsewhere, and none of a build that does not import them.
std::vector<fs::path> runtimeFor(const fs::path& self) {
    std::vector<fs::path> found;
#if defined(_WIN32)
    const char* system = std::getenv("SystemRoot");
    for (const char* name : {"msvcp140.dll", "msvcp140_2.dll", "vcruntime140.dll", "vcruntime140_1.dll"}) {
        std::error_code error;
        if (fs::is_regular_file(self.parent_path() / name, error)) {
            found.push_back(self.parent_path() / name);
        } else if (system != nullptr && fs::is_regular_file(fs::path{system} / "System32" / name, error)) {
            found.push_back(fs::path{system} / "System32" / name);
        }
    }
#else
    static_cast<void>(self);
#endif
    return found;
}

/// The game's name in its subject, as `content::validSubject` reads one:
/// its directory's name in lower case, each run of anything but a letter or
/// a digit one `-`, none at either end, and `game` where nothing is left; a
/// game made in Studio is `my_game`.
std::string subjectNameOf(std::string_view game) {
    std::string name;
    for (const char kEach : game) {
        const char kLower = kEach >= 'A' && kEach <= 'Z' ? static_cast<char>(kEach - 'A' + 'a') : kEach;
        if ((kLower >= 'a' && kLower <= 'z') || (kLower >= '0' && kLower <= '9')) {
            name += kLower;
        } else if (!name.empty() && name.back() != '-') {
            name += '-';
        }
    }
    while (!name.empty() && name.back() == '-') {
        name.pop_back();
    }
    return name.empty() ? std::string{"game"} : name;
}

/// Each action of the game's `actions` file with its default bindings, as
/// the folder's README lists them; nothing for a game with none. An action
/// with no display name is the game's own affair and is left out.
std::string controlsOf(const std::filesystem::path& game, const std::string& gameFile) {
    std::string text;
    // The game's sources, whose checkout may end their lines with CRLF.
    const auto kSource = [&game](const std::string& name) {
        const auto kPath = rawframe::content::fileWithin(game, name);
        std::string source = kPath ? readText(*kPath).value_or(std::string{}) : std::string{};
        rawframe::document::endLinesWithLineFeeds(source);
        return source;
    };
    std::istringstream description{kSource(gameFile)};
    std::string line;
    while (std::getline(description, line)) {
        if (!line.starts_with("actions ")) {
            continue;
        }
        const auto kSet = rawframe::input::readActionSet(kSource(line.substr(8)));
        if (!kSet.has_value()) {
            break;
        }
        if (std::ranges::any_of(kSet->actions, [](const rawframe::input::Action& action) {
                return !action.displayName.empty();
            })) {
            text += "\nControls:\n";
        }
        for (const rawframe::input::Action& kAction : kSet->actions) {
            if (kAction.displayName.empty()) {
                continue;
            }
            text += "  " + kAction.displayName + ":";
            const char* separator = " ";
            for (const rawframe::input::Binding& kBinding : kAction.bindings) {
                text += separator + bindingText(kBinding);
                separator = "; ";
            }
            text += "\n";
        }
        break;
    }
    return text;
}

/// The file of notices the game's description names for what it did not make
/// itself, or none.
std::optional<std::string> noticesOf(const std::filesystem::path& game, const std::string& gameFile) {
    std::string source = readText(game / gameFile).value_or(std::string{});
    rawframe::document::endLinesWithLineFeeds(source);
    std::istringstream description{source};
    std::string line;
    while (std::getline(description, line)) {
        if (line.starts_with("notices ")) {
            return line.substr(8);
        }
    }
    return std::nullopt;
}

/// The README's last lines.
std::string builtWith() {
    return "\n" + std::string{kBuiltWith} + "What else the game is made of is in LICENSES.txt.\n";
}

/// What a player of the exported game reads first: how to start it, and
/// the game's controls.
std::string
howToPlay(const std::filesystem::path& game, const std::string& gameFile, const std::string& launcher, bool headset) {
    std::string text = "To play, run " + launcher +
                       " in this folder: it starts the game's server and the game in a window.\n"
                       "Closing the window ends both. The server's and the game's records are\n"
                       "written beside them, in server.log and client.log. F11, or Alt and Enter,\n"
                       "puts the window on the whole screen and back; window.fullscreen = true in\n"
                       "client.conf starts it there. Where the graphics device cannot keep up, the\n"
                       "picture is drawn at fewer pixels, down to half each way;\n"
                       "scene.render_scale_least_percent = 100 in client.conf keeps every one.\n";
    if (headset) {
        text += "\nThe game is shown on a VR headset where the system's OpenXR runtime has one\n"
                "(SteamVR, Meta's, or Monado made active), and played flat in the window\n"
                "where it has none; xr.headset = false in client.conf always plays it flat.\n";
    }
    return text + controlsOf(game, gameFile) + builtWith();
}

/// What whoever hosts a web export reads first: how to start its
/// server, serve its site, and play it, and the game's controls. The
/// command is written with the system's separator, as its shell reads it:
/// cmd takes `server/...` for a switch.
std::string howToHost(const std::filesystem::path& game,
                      const std::string& gameFile,
                      const std::string& server,
                      const std::string& port) {
    const std::string kProgram = (std::filesystem::path{"server"} / server).make_preferred().string();
    const std::string kConfig = (std::filesystem::path{"server"} / "server.conf").make_preferred().string();
    return "This folder is the game for the web: web/ is its site and server/ its server.\n"
           "\n"
           "To host it, start the server: " +
           kProgram + " --config " + kConfig +
           " from this\n"
           "folder. It listens on UDP port " +
           port +
           " for browsers over WebTransport, and writes web/fingerprint\n"
           "as it starts, by which the page trusts it. Then serve web/ with any static file server,\n"
           "for example python -m http.server 8000 run inside web/, and open\n"
           "http://localhost:8000/ in Chrome or Edge. The page reaches the server on the host it\n"
           "came from: for players elsewhere, serve web/ over HTTPS from the server's host, with\n"
           "UDP port " +
           port +
           " open. A browser plays it where it offers WebGPU, with hardware\n"
           "acceleration on.\n" +
           controlsOf(game, gameFile) + builtWith();
}

constexpr std::string_view kPlatform =
#if defined(_WIN32)
    "windows";
#elif defined(__APPLE__)
    "macos";
#else
    "linux";
#endif

constexpr std::string_view kArchitecture =
#if defined(__aarch64__) || defined(_M_ARM64)
    "arm64";
#else
    "x86_64";
#endif

/// The 32 hexadecimal digits after `"resourceId": "` in a sidecar.
std::optional<std::string> resourceOf(const std::string& sidecar) {
    constexpr std::string_view kKey = "\"resourceId\": \"";
    const std::size_t kAt = sidecar.find(kKey);
    if (kAt == std::string::npos || sidecar.size() < kAt + kKey.size() + 32) {
        return std::nullopt;
    }
    std::string id = sidecar.substr(kAt + kKey.size(), 32);
    for (const char kDigit : id) {
        if ((kDigit < '0' || kDigit > '9') && (kDigit < 'a' || kDigit > 'f')) {
            return std::nullopt;
        }
    }
    return id;
}

/// A port, 1 to 65535, written plainly.
bool portLike(const std::string& text) {
    if (text.empty() || text.size() > 5 || text.front() == '0') {
        return false;
    }
    std::uint32_t value = 0;
    for (const char kDigit : text) {
        if (kDigit < '0' || kDigit > '9') {
            return false;
        }
        value = (value * 10U) + static_cast<std::uint32_t>(kDigit - '0');
    }
    return value <= 65535U;
}

/// The port a game's export uses unless one is given: 20000 to 29999, from
/// FNV-1a over the game's resource identity, so two exported games running
/// at once do not reach for the same one. The window is under the
/// ports systems hand out for outgoing connections (from 32768 on Linux,
/// 49152 on Windows and macOS).
std::string portOf(const std::string& gameResource) {
    std::uint32_t hash = 2166136261U;
    for (const char kByte : gameResource) {
        hash = (hash ^ static_cast<std::uint8_t>(kByte)) * 16777619U;
    }
    return std::to_string(20000U + (hash % 10000U));
}

/// Whether `address` names a host or an IPv4 address alone: letters,
/// digits, dots, and dashes.
bool addressLike(std::string_view address) {
    return !address.empty() && address.size() <= 253 && std::ranges::all_of(address, [](char each) {
        return std::isalnum(static_cast<unsigned char>(each)) != 0 || each == '.' || each == '-';
    });
}

/// Whether `name` is an Android package name: two or more dot-separated
/// parts, each a lower-case letter then lower-case letters, digits, or
/// underscores.
bool packageLike(std::string_view name) {
    if (name.empty() || name.size() > 255 || name.find('.') == std::string_view::npos) {
        return false;
    }
    bool partStart = true;
    for (const char kEach : name) {
        if (kEach == '.') {
            if (partStart) {
                return false;
            }
            partStart = true;
        } else if (partStart ? (kEach >= 'a' && kEach <= 'z')
                             : ((kEach >= 'a' && kEach <= 'z') || (kEach >= '0' && kEach <= '9') || kEach == '_')) {
            partStart = false;
        } else {
            return false;
        }
    }
    return !partStart;
}

/// The ground of the game's loading as `#rrggbb`; empty for a game without one.
/// What does not read is the cook's to refuse, which says where.
std::string backgroundOf(const fs::path& game, const std::string& file) {
    const auto kSource = [&game](const std::string& name) {
        const auto kPath = rawframe::content::fileWithin(game, name);
        std::string text = kPath ? readText(*kPath).value_or(std::string{}) : std::string{};
        rawframe::document::endLinesWithLineFeeds(text);
        return text;
    };
    const auto kDescription = rawframe::world_kest::parseGame(kSource(file));
    if (!kDescription.has_value() || kDescription->loading.empty()) {
        return {};
    }
    const auto kLoading = rawframe::world_kest::readLoading(kSource(kDescription->loading));
    if (!kLoading.has_value()) {
        return {};
    }
    std::array<char, 8> digits{};
    std::snprintf(digits.data(), digits.size(), "#%06x", static_cast<unsigned>(kLoading->ground >> 8U));
    return digits.data();
}

/// The icon at `path` as the client reads it: its texture, every
/// level down to one texel, exact; or why not.
std::expected<std::vector<std::byte>, std::string> iconOf(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    std::vector<std::byte> bytes;
    if (file) {
        const std::string kText{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
        for (const char kByte : kText) {
            bytes.push_back(static_cast<std::byte>(kByte));
        }
    }
    if (bytes.empty()) {
        return std::unexpected<std::string>{"not readable"};
    }
    const auto kImage = rawframe::texture_import::decodeImage(bytes, {.maximumSide = 4096});
    if (!kImage.has_value()) {
        return std::unexpected<std::string>{"not an image this export reads (PNG, JPEG, BMP, or TGA)"};
    }
    if (kImage->width != kImage->height || kImage->width < 16) {
        return std::unexpected<std::string>{"not square, or less than 16 pixels a side"};
    }
    const auto kCooked = rawframe::texture_import::cookTexture(*kImage, {.srgb = true, .exact = true, .levels = true});
    if (!kCooked.has_value()) {
        return std::unexpected<std::string>{"not made a texture: " + std::string{kCooked.error().description()}};
    }
    auto encoded = rawframe::texture::encode(*kCooked);
    if (!encoded.has_value()) {
        return std::unexpected<std::string>{"not made a texture: " + std::string{encoded.error().description()}};
    }
    return std::move(*encoded);
}

/// Whether `title` fits one configuration value: a line, not blank, of
/// at most the value bound, with no space at either end to be trimmed off.
bool titleLike(std::string_view title) {
    return !title.empty() && title.size() <= rawframe::composition::kMaximumConfigurationValueBytes &&
           title.find_first_of("\r\n") == std::string_view::npos && title.front() != ' ' && title.back() != ' ' &&
           title.front() != '\t' && title.back() != '\t';
}

int usage() {
    std::fputs("usage: rawframe-export <game directory> <output directory> [--game <file>] [--port <port>]\n"
               "                       [--version <version>] [--tools <directory>] [--<tool> <path>]...\n"
               "                       [--key <secret key> --publisher <name>] [--target web]\n"
               "                       [--target android --address <host>]\n"
               "                       [--android-client <library> --packager <script> [--package <name>]\n"
               "                        [--android-keystore <file> --android-key-alias <alias>]]\n"
               "                       [--target ios --address <host> [--ios-client <application>]]\n"
               "                       [--follow <origin> [--channel <channel>]] [--title <title>]\n"
               "                       [--icon <image>]\n"
               "                       [--headset true]\n",
               stderr);
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        return usage();
    }
    const fs::path kGame = argv[1];
    const fs::path kOutput = argv[2];
    std::error_code error;
    const fs::path kSelf = fs::canonical(process::ownExecutable(), error);
    const std::string kSuffix = kSelf.extension().string();
    std::string gameFile = kGame.filename().string() + ".game";
    std::optional<std::string> port;
    std::string version = "0.1.0";
    std::optional<fs::path> key;
    std::string publisher = "local";
    enum class Target {
        Native,
        Web,
        Android,
        Ios
    };
    Target target = Target::Native;
    std::optional<std::string> address;
    std::optional<fs::path> androidClient;
    std::optional<fs::path> iosClient;
    std::optional<fs::path> packager;
    std::optional<std::string> package;
    std::optional<fs::path> keystore;
    std::optional<std::string> keyAlias;
    std::optional<std::string> follow;
    std::string channel = "stable";
    std::string title = kGame.filename().string();
    std::optional<bool> headset;
    std::optional<fs::path> icon;
    fs::path toolDirectory = kSelf.parent_path();
    std::map<std::string, fs::path, std::less<>> tools;
    for (int at = 3; at + 1 < argc; at += 2) {
        const std::string_view kOption = argv[at];
        const std::string kValue = argv[at + 1];
        if (kOption == "--game") {
            gameFile = kValue;
        } else if (kOption == "--port") {
            port = kValue;
        } else if (kOption == "--version") {
            version = kValue;
        } else if (kOption == "--key") {
            key = fs::absolute(kValue);
        } else if (kOption == "--publisher") {
            publisher = kValue;
        } else if (kOption == "--tools") {
            toolDirectory = kValue;
        } else if (kOption == "--target" &&
                   (kValue == "web" || kValue == "native" || kValue == "android" || kValue == "ios")) {
            target = kValue == "web"       ? Target::Web
                     : kValue == "android" ? Target::Android
                     : kValue == "ios"     ? Target::Ios
                                           : Target::Native;
        } else if (kOption == "--address") {
            address = kValue;
        } else if (kOption == "--android-client") {
            androidClient = fs::absolute(kValue);
        } else if (kOption == "--ios-client") {
            iosClient = fs::absolute(kValue);
        } else if (kOption == "--packager") {
            packager = fs::absolute(kValue);
        } else if (kOption == "--package") {
            package = kValue;
        } else if (kOption == "--android-keystore") {
            keystore = fs::absolute(kValue);
        } else if (kOption == "--android-key-alias") {
            keyAlias = kValue;
        } else if (kOption == "--follow") {
            follow = kValue;
        } else if (kOption == "--channel") {
            channel = kValue;
        } else if (kOption == "--title") {
            title = kValue;
        } else if (kOption == "--icon") {
            icon = fs::absolute(kValue);
        } else if (kOption == "--headset" && (kValue == "true" || kValue == "false")) {
            headset = kValue == "true";
        } else if (kOption == "--cook" || kOption == "--build" || kOption == "--server" || kOption == "--client" ||
                   kOption == "--play" || kOption == "--install" || kOption == "--web-client" ||
                   kOption == "--maul-window" || kOption == "--maul-rhi" || kOption == "--maul-ui" ||
                   kOption == "--page") {
            tools.emplace(kOption.substr(2), kValue);
        } else {
            return usage();
        }
    }
    // A web export's page updates as its site does; following is native.
    // A phone's package reaches its server at the address given, and only
    // it is given one.
    const bool kWeb = target == Target::Web;
    const bool kAndroid = target == Target::Android;
    const bool kIos = target == Target::Ios;
    const bool kMobile = kAndroid || kIos;
    // The package is made with both its library and its packager, and named
    // only where it is made.
    const bool kPackaged = androidClient.has_value() || packager.has_value() || package.has_value();
    if (argc % 2 == 0 || (port.has_value() && !portLike(*port)) || (target != Target::Native && follow.has_value()) ||
        kMobile != address.has_value() || (address.has_value() && !addressLike(*address)) ||
        (iosClient.has_value() && !kIos) ||
        (kPackaged && (!kAndroid || !androidClient.has_value() || !packager.has_value())) ||
        keystore.has_value() != keyAlias.has_value() || (keystore.has_value() && !androidClient.has_value()) ||
        !rawframe::release::channelNamed(channel).has_value() || !titleLike(title) ||
        (headset.value_or(false) && target != Target::Native)) {
        return usage();
    }
    const auto kTool = [&](const char* name) {
        const auto kNamed = tools.find(name);
        return kNamed != tools.end() ? fs::absolute(kNamed->second)
                                     : toolDirectory / (std::string{"rawframe-"} + name + kSuffix);
    };
    // What goes to a player: all of it the shipping programs under
    // `<tools>/player/`, where the tools came with such a folder, and never some
    // of those beside development ones.
    const fs::path kPlayer = toolDirectory / "player";
    std::error_code none;
    const bool kShips = fs::exists(kPlayer, none);
    const auto kPlayers = [&](const char* name) {
        return kShips && !tools.contains(name) ? kPlayer / (std::string{"rawframe-"} + name + kSuffix) : kTool(name);
    };
    // What a web export takes from the web build, under `<tools>/web/`.
    const auto kWebFile = [&](const char* name, const char* file) {
        const auto kNamed = tools.find(name);
        return kNamed != tools.end() ? fs::absolute(kNamed->second) : toolDirectory / "web" / file;
    };
    if (fs::exists(kOutput, error) && !fs::is_empty(kOutput, error)) {
        std::fprintf(stderr, "rawframe-export: %s is not empty\n", kOutput.string().c_str());
        return 1;
    }
    // What the target is made from, all found before anything is cooked: a
    // web export once failed a minute in, for the web player Studio's
    // package did not carry.
    std::vector<std::pair<std::string, fs::path>> needed = {{"the cook tool", kTool("cook")},
                                                            {"the build tool", kTool("build")},
                                                            {"the dedicated server", kPlayers("server")}};
    if (kShips) {
        needed.emplace_back("the version of the player's programs", kPlayer / "version.txt");
    }
    if (target == Target::Native) {
        needed.emplace_back("the client", kPlayers("client"));
        needed.emplace_back("the launcher", kPlayers("play"));
        if (follow.has_value()) {
            needed.emplace_back("the install tool", kPlayers("install"));
        }
    } else if (kWeb) {
        for (const auto& [kOption, kFile] : {std::pair{"web-client", "rawframe-web-client.wasm"},
                                             std::pair{"maul-window", "maul-window.mjs"},
                                             std::pair{"maul-rhi", "maul-rhi.mjs"},
                                             std::pair{"maul-ui", "maul-ui.mjs"}}) {
            needed.emplace_back("the web player's " + std::string{kFile}, kWebFile(kOption, kFile));
        }
        needed.emplace_back("the web player's page", kWebFile("page", "page") / "play.html");
    }
    // Tools beside no web player at all are a package made without one, not
    // one that lost a file.
    if (kWeb && !tools.contains("web-client") && !fs::exists(toolDirectory / "web", error)) {
        std::fprintf(stderr,
                     "rawframe-export: the tools at %s came without the web player, so they cannot export to the web: "
                     "take a Studio package made with it, or name a web build's with --web-client, --maul-window, "
                     "--maul-rhi, --maul-ui and --page\n",
                     toolDirectory.string().c_str());
        return 1;
    }
    for (const auto& [kWhat, kPath] : needed) {
        if (!fs::exists(kPath, error)) {
            std::fprintf(stderr, "rawframe-export: %s is not at %s\n", kWhat.c_str(), kPath.string().c_str());
            return 1;
        }
    }
    if (kShips) {
        std::string theirs = readText(kPlayer / "version.txt").value_or(std::string{});
        theirs.erase(std::ranges::find_if(theirs,
                                          [](char each) {
                                              return each == '\r' || each == '\n';
                                          }),
                     theirs.end());
        if (theirs != RAWFRAME_ENGINE_VERSION) {
            std::fprintf(stderr,
                         "rawframe-export: the programs in %s are of version %s and these tools of %s\n",
                         kPlayer.string().c_str(),
                         theirs.c_str(),
                         RAWFRAME_ENGINE_VERSION);
            return 1;
        }
    }
    // The license texts of what goes to a player, which the build lays beside
    // each of its programs.
    std::vector<fs::path> programs = {kPlayers("server")};
    if (target == Target::Native) {
        programs.push_back(kPlayers("client"));
        programs.push_back(kPlayers("play"));
        if (follow.has_value()) {
            programs.push_back(kPlayers("install"));
        }
    } else if (kWeb) {
        programs.push_back(kWebFile("web-client", "rawframe-web-client.wasm"));
    } else if (androidClient.has_value()) {
        programs.push_back(*androidClient);
    } else if (iosClient.has_value()) {
        programs.push_back(*iosClient);
    }
    std::vector<fs::path> licenses;
    std::vector<std::pair<std::string, fs::path>> texts;
    for (const fs::path& kProgram : programs) {
        licenses.push_back(licensesBeside(kProgram));
        texts.emplace_back("the license text of " + kProgram.filename().string(), licenses.back());
    }
    const std::optional<std::string> kNoticesFile = noticesOf(kGame, gameFile);
    const auto kNotices = kNoticesFile ? rawframe::content::fileWithin(kGame, *kNoticesFile) : std::nullopt;
    if (kNoticesFile.has_value()) {
        if (!kNotices) {
            std::fprintf(stderr,
                         "rawframe-export: the game's file of notices is named by a path within its own directory, "
                         "and not %s\n",
                         kNoticesFile->c_str());
            return 1;
        }
        texts.emplace_back("the game's file of notices", *kNotices);
    }
    for (const auto& [kWhat, kPath] : texts) {
        if (!fs::is_regular_file(kPath, error)) {
            std::fprintf(stderr, "rawframe-export: %s is not at %s\n", kWhat.c_str(), kPath.string().c_str());
            return 1;
        }
    }
    // The game's own icon on its window, checked before anything is
    // made, as what the target needs is.
    if (!icon.has_value() && target == Target::Native && fs::is_regular_file(kGame / "icon.png", error)) {
        icon = rawframe::content::fileWithin(kGame, "icon.png");
        if (!icon.has_value()) {
            std::fputs("rawframe-export: the game's icon.png is a link out of its directory; name one by --icon\n",
                       stderr);
            return 1;
        }
    }
    std::vector<std::byte> iconTexture;
    if (icon.has_value()) {
        const auto kIcon = iconOf(*icon);
        if (target != Target::Native || !kIcon.has_value()) {
            std::fprintf(stderr,
                         "rawframe-export: the icon %s is %s\n",
                         icon->string().c_str(),
                         target != Target::Native ? "a native folder's" : kIcon.error().c_str());
            return 1;
        }
        iconTexture = *kIcon;
    }
    // A folder this export makes is taken away again if it fails, so a
    // failed export leaves nothing half made behind.
    struct Unmade {
        fs::path folder;
        bool made = false;
        ~Unmade() {
            if (!made && !folder.empty()) {
                std::error_code ignored;
                fs::remove_all(folder, ignored);
            }
        }
    } unmade{.folder = fs::exists(kOutput, error) ? fs::path{} : kOutput};
    const std::string kName = kGame.filename().string();
    const std::string kSubject = publisher + "/" + subjectNameOf(kName);
    const auto kSidecar = readText(kGame / (gameFile + ".rfmeta"));
    const auto kResource = kSidecar ? resourceOf(*kSidecar) : std::nullopt;
    if (!kResource.has_value()) {
        std::fprintf(stderr, "rawframe-export: %s has no sidecar naming its resource\n", gameFile.c_str());
        return 1;
    }
    const std::string& kGameResource = *kResource;
    const bool kPortGiven = port.has_value();
    if (!kPortGiven) {
        port = portOf(kGameResource);
    }

    // The working files under the output, gone at the end.
    const fs::path kWork = kOutput / ".export";
    // The folder the client plays from: the site, for the web, and what the
    // package carries, for a phone.
    const fs::path kSite = kWeb       ? kOutput / "web"
                           : kAndroid ? kOutput / "android" / "game"
                           : kIos     ? kOutput / "ios" / "game"
                                      : kOutput;
    const fs::path kLibrary = kSite / "library";
    fs::create_directories(kWork, error);
    fs::create_directories(kLibrary / "keys", error);
    if (error) {
        std::fprintf(stderr, "rawframe-export: %s cannot be written\n", kOutput.string().c_str());
        return 1;
    }
    // Cooked for the devices it runs on: a phone's textures in ASTC 4x4, a
    // desktop's and a browser's in BC7.
    const std::string kCookTarget = kAndroid ? "android" : kIos ? "ios" : kWeb ? "web" : "desktop";
    if (!runTool(kTool("cook"),
                 {"--target", kCookTarget, kGame.string(), (kWork / "cooked").string(), (kWork / "cache").string()},
                 kWork / "cook.log")) {
        return 1;
    }
    // The publisher's key set pinned by the library: the one beside the
    // secret given, or one made for this export.
    fs::path secret;
    if (key.has_value()) {
        fs::copy_file(key->parent_path() / (publisher + ".keys"), kLibrary / "keys" / (publisher + ".keys"), error);
        if (error) {
            std::fprintf(stderr, "rawframe-export: no %s.keys beside the key\n", publisher.c_str());
            return 1;
        }
        secret = *key;
    } else {
        const auto kKeyMade =
            runTool(kTool("build"), {"key", publisher, (kLibrary / "keys").string()}, kWork / "key.log");
        const auto kKid = kKeyMade ? wordAfter(*kKeyMade, "key") : std::nullopt;
        if (!kKid.has_value()) {
            return 1;
        }
        secret = kLibrary / "keys" / (*kKid + ".key");
    }
    const auto kBuilt = runTool(kTool("build"),
                                {(kWork / "cooked").string(),
                                 (kWork / "build").string(),
                                 kSubject,
                                 version,
                                 std::string{kWeb       ? "web"
                                             : kAndroid ? "android"
                                             : kIos     ? "ios"
                                                        : kPlatform},
                                 std::string{kWeb      ? "wasm32"
                                             : kMobile ? "arm64"
                                                       : kArchitecture},
                                 "client",
                                 std::string{"build."} + RAWFRAME_CONFIGURATION_NAME,
                                 "tool",
                                 secret.string()},
                                kWork / "build.log");
    // A secret made here goes once it has signed; one given stays where it is.
    if (!key.has_value()) {
        fs::remove(secret, error);
    }
    if (!kBuilt.has_value()) {
        return 1;
    }
    const auto kInstalled =
        runTool(kTool("build"), {"install", (kWork / "build").string(), kLibrary.string()}, kWork / "install.log");
    const auto kRoot = kInstalled ? wordAfter(*kInstalled, "installed") : std::nullopt;
    if (!kRoot.has_value()) {
        return 1;
    }
    const std::string kRecord = kName + ".composition";
    const auto kComposed = runTool(kTool("build"),
                                   {"compose", kLibrary.string(), *kRoot, "tool", (kSite / kRecord).string()},
                                   kWork / "compose.log");
    const auto kComposition = kComposed ? wordAfter(*kComposed, "composition") : std::nullopt;
    if (!kComposition.has_value()) {
        return 1;
    }
    // A native folder's library, and a phone package's, is installed as
    // rawframe-install leaves one: the record kept by its digest and named
    // active.
    std::vector<std::string> installed;
    if (!kWeb && !installRecord(kOutput, kLibrary, kSite / kRecord, installed)) {
        return 1;
    }

    // The programs, and what each reads: every path under the folder.
    const Exported kExported{.output = kOutput,
                             .record = kRecord,
                             .subject = kSubject,
                             .follow = follow,
                             .channel = channel,
                             .gameResource = kGameResource,
                             .port = *port,
                             .portGiven = kPortGiven,
                             .title = title,
                             .background = backgroundOf(kGame, gameFile),
                             .suffix = kSuffix,
                             .launcher = launcherOf(kName),
                             .runtime = runtimeFor(kSelf),
                             .headset = headset.value_or(false),
                             .icon = std::move(iconTexture)};
    std::vector<std::string> written = std::move(installed);
    const bool kWritten =
        kAndroid
            ? writeMobile(kExported,
                          {.directory = "android",
                           .what = "Android package",
                           .player = "# The player on Android, from the activity's window, pinned to the server's\n"
                                     "# identity, drawn on the phone's Vulkan device and heard on its sound.\n"},
                          *address,
                          kPlayers("server"),
                          written)
        : kIos ? writeMobile(kExported,
                             {.directory = "ios",
                              .what = "iOS application",
                              .player = "# The player on iOS, from the application's window, pinned to the server's\n"
                                        "# identity, drawn on the phone's Metal device and heard on its sound.\n"},
                             *address,
                             kPlayers("server"),
                             written)
        : kWeb ? writeWeb(kExported,
                          {.client = kWebFile("web-client", "rawframe-web-client.wasm"),
                           .window = kWebFile("maul-window", "maul-window.mjs"),
                           .device = kWebFile("maul-rhi", "maul-rhi.mjs"),
                           .ui = kWebFile("maul-ui", "maul-ui.mjs"),
                           .page = kWebFile("page", "page"),
                           .server = kPlayers("server")},
                          written)
               : writeNative(kExported,
                             {kPlayers("server"), kPlayers("client"), kPlayers("play"), kPlayers("install")},
                             written);
    if (!kWritten) {
        return 1;
    }
    // What the game is made of and under which terms, where whoever is given
    // any of it finds it: in the folder, and in the site or the package.
    const std::string_view kAwaited = target == Target::Android && !androidClient.has_value() ? "librawframe_client.so"
                                      : target == Target::Ios && !iosClient.has_value()       ? "rawframe-client"
                                                                                              : "";
    if (!kAwaited.empty()) {
        std::fprintf(stderr,
                     "rawframe-export: LICENSES.txt lacks what the client holds: put %.*s.licenses.txt into it as the "
                     "client is packed\n",
                     static_cast<int>(kAwaited.size()),
                     kAwaited.data());
    }
    const auto kSets = hrtfLicenses(kWork / "cooked");
    if (!kSets.has_value()) {
        std::fprintf(
            stderr, "rawframe-export: cannot read the license of an HRTF set from %s\n", kSets.error().c_str());
        return 1;
    }
    const auto kLicenses =
        licensesFor(title,
                    kNotices.has_value() ? readText(*kNotices).value_or(std::string{}) : std::string{},
                    *kSets,
                    kAwaited,
                    licenses);
    if (!kLicenses.has_value()) {
        std::fprintf(stderr, "rawframe-export: cannot take the license texts from %s\n", kLicenses.error().c_str());
        return 1;
    }
    std::vector<fs::path> places = {"LICENSES.txt"};
    if (target != Target::Native) {
        places.push_back(kSite.lexically_relative(kOutput) / "LICENSES.txt");
        // The server's folder goes to whoever runs it, alone.
        places.emplace_back("server/LICENSES.txt");
    }
    for (const fs::path& kPlace : places) {
        if (!writeText(kOutput / kPlace, *kLicenses)) {
            std::fprintf(stderr, "rawframe-export: %s cannot be written\n", kPlace.generic_string().c_str());
            return 1;
        }
        written.push_back(kPlace.generic_string());
    }
    // The package itself, carrying `android/game`.
    if (androidClient.has_value()) {
        const std::string kPackage = package.value_or(publisher + "." + kName);
        const std::string kApk = "android/" + kName + ".apk";
        if (!packageLike(kPackage)) {
            std::fprintf(stderr, "rawframe-export: %s is not an Android package name\n", kPackage.c_str());
            return 1;
        }
        // Made under the work directory, where the packager keeps its debug
        // key beside it, and moved into the folder alone.
        std::vector<std::string> packed = {
            (kWork / "package.apk").string(), androidClient->string(), kPackage, title, kSite.string()};
        // A release package, under the publisher's key.
        if (keystore.has_value()) {
            packed.push_back(keystore->string());
            packed.push_back(*keyAlias);
        }
        if (!runTool(*packager, std::move(packed), kWork / "package.log")) {
            return 1;
        }
        fs::rename(kWork / "package.apk", kOutput / kApk, error);
        if (error) {
            std::fprintf(stderr, "rawframe-export: %s cannot be written\n", kApk.c_str());
            return 1;
        }
        written.push_back(kApk);
    }
    // The application itself, carrying `ios/game`.
    if (iosClient.has_value() && !bundleIdentifierLike(publisher + "." + kName)) {
        std::fprintf(stderr, "rawframe-export: %s.%s is not a bundle identifier\n", publisher.c_str(), kName.c_str());
        return 1;
    }
    if (iosClient.has_value() &&
        !writeApplication(kExported, *iosClient, "ios/" + kName + ".app", publisher + "." + kName, written)) {
        return 1;
    }
    // How to play it, for a native folder's player, or host it, for a web
    // folder's.
    if (target == Target::Native || kWeb) {
        if (!writeText(kOutput / "README.txt",
                       kWeb ? howToHost(kGame, gameFile, "rawframe-server" + kSuffix, kExported.port)
                            : howToPlay(kGame, gameFile, kExported.launcher + kSuffix, headset.value_or(false)))) {
            std::fputs("rawframe-export: README.txt cannot be written\n", stderr);
            return 1;
        }
        written.emplace_back("README.txt");
    }
    fs::remove_all(kWork, error);

    // The receipt: what was written, by digest, and the Build it plays.
    document::Value files = document::Value::array();
    for (const std::string& file : written) {
        const auto kBytes = readText(kOutput / file);
        document::Value each = document::Value::object();
        each.add("path", document::Value::string(file));
        each.add("sha256", document::Value::string(hexOf(base::sha256(kBytes.value_or("")))));
        files.push(std::move(each));
    }
    document::Value receipt = document::Value::object();
    receipt.add("build", document::Value::string(*kRoot));
    receipt.add("composition", document::Value::string(*kComposition));
    receipt.add("files", std::move(files));
    receipt.add("formatVersion", document::Value::integer(1));
    receipt.add("game", document::Value::string(kGameResource));
    receipt.add("kind", document::Value::string("export.receipt"));
    receipt.add("port", document::Value::integer(std::stoll(*port)));
    receipt.add("target", document::Value::string(kWeb ? "web" : kAndroid ? "android" : kIos ? "ios" : "native"));
    const auto kReceipt = document::writeCanonicalRecord(receipt);
    if (!kReceipt.has_value() || !writeText(kOutput / "export.receipt", *kReceipt)) {
        std::fputs("rawframe-export: the receipt cannot be written\n", stderr);
        return 1;
    }
    unmade.made = true;
    std::printf("exported %s, build %s, composition %s\n", kName.c_str(), kRoot->c_str(), kComposition->c_str());
    return 0;
}
