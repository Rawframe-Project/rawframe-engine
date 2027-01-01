// A standalone game's launcher (the standalone export, which may start a
// local dedicated-server process). It starts the
// game's dedicated server and its client side by side, so that both load at
// once: the client awaits the certificate fingerprint the server writes as it
// listens (`network.quic.pin_awaited`), and connects then. When the
// client ends, the launcher asks the server to stop as a Host stops and kills it if it
// has not within its grace. A stop asked of the launcher (Ctrl+C, SIGTERM,
// the console closing) is passed on the same way, client first.
//
//   rawframe-play [--config <file>]
//
// With no file it reads `play.conf` beside its own executable. Paths in the
// file are under the file's directory:
//
//   play.server          the dedicated server's executable
//   play.server_config   its configuration
//   play.server_log      where its output goes (optional)
//   play.client          the client's executable (any process that plays)
//   play.client_config   its configuration
//   play.client_log      where its output goes (optional)
//   play.free_port       true: the game is played on a port of this machine
//                        that nothing holds, in place of the one both
//                        configurations name (false); not where the server keeps
//                        a save, which two of them would write
//   play.title           the game's name, for what is told the player
//   play.says            true: a game started where nobody reads what it writes
//                        tells the player in a box how it ended, if not well; on
//                        Windows it does so without being told to (false)
//   play.wait_ms         how long the server has to listen (60000)
//   play.grace_ms        how long it has to stop (10000)
//
// Where the server writes its fingerprint and the client awaits it is a folder of
// this one start, whatever their configurations say (`--set`), so what an earlier
// one left is never taken for this one's.
//
// A game is started once at a time from its folder. A second start brings the
// window of the first forward, on Windows, or says that the game is running, and
// ends with 3; where the first is just ending, it waits for that and plays. A copy
// of the folder is a game of its own.
//
// A game that follows a release channel is updated before it plays:
// with `play.installer`, the launcher first runs that program (an
// rawframe-install) as `follow <library> <subject> <channel> <origin>`,
// which installs the channel's Release if the pointer moved past the one
// the library last followed and verifies. Whatever it ends with (an
// update, nothing new, an origin out of reach, a refusal), the game then
// plays what the library has active, as the server and the client read
// it from `content.library` alone. Where it ends with 3, the channel's game
// is of a newer version of the engine, and the player is told, once for each
// Release: what they were told of is kept beside the follow's log.
//
//   play.installer           the install program (optional)
//   play.library             the library it updates
//   play.follow_subject      the game's subject, `<publisher>/<name>`
//   play.follow_channel      its channel (stable)
//   play.follow_origin       its mirror: an http or https URL, or a
//                            directory under the file's
//   play.follow_authorities  a PEM file of the authorities an https
//                            mirror's certificate is verified against,
//                            instead of the system's (optional)
//   play.follow_log          where the install program's output goes
//   play.follow_ms           how long it has (60000)
//
// It ends with the client's exit code, or 1 when the server did not listen
// or ended first, 2 for a configuration it cannot read, or 3 where the game is
// running already.
//
// A player who starts it by a double click reads no console. Its own lines then
// go to `play.log` beside it, and what ended a game that did not end well is told
// in a box of the system's, in the player's language (told.h). On Windows it is a
// windowed program, which knows that it was started so by having no standard
// error; elsewhere `play.says` and no terminal say it.

#include "bring_forward.h"
#include "rawframe/base/file_lock.h"
#include "rawframe/base/processor.h"
#include "rawframe/base/secure_random.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/diagnostics/player_told.h"
#include "rawframe/process/child.h"
#include "rawframe/process/self.h"
#include "told.h"

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file; the first
// keeps windows.h from bringing the older winsock.h in, so winsock2.h may follow.
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

using namespace rawframe;

// This program's one process-wide value, as a Host's: a signal handler can
// reach nothing else. It is only ever set, and only read by the loop below.
std::atomic<bool> stopAsked{false};

extern "C" void askStop(int) {
    stopAsked.store(true, std::memory_order_release);
}

#if defined(_WIN32)
BOOL WINAPI askStopOnEvent(DWORD event) {
    switch (event) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        askStop(0);
        return TRUE;
    default:
        return FALSE;
    }
}

VOID CALLBACK askStopOnEventSet(PVOID, BOOLEAN) {
    askStop(0);
}
#endif

void bridgeStops() {
#if defined(_WIN32)
    ::SetConsoleCtrlHandler(&askStopOnEvent, TRUE);
    // Started by Studio or another launcher, it is asked by the event it
    // inherited.
    if (const char* event = std::getenv(process::kStopVariable); event != nullptr) {
        auto* held = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(std::strtoull(event, nullptr, 10)));
        HANDLE wait = nullptr;
        static_cast<void>(
            ::RegisterWaitForSingleObject(&wait, held, &askStopOnEventSet, nullptr, INFINITE, WT_EXECUTEONLYONCE));
    }
#else
    std::signal(SIGINT, &askStop);
    std::signal(SIGTERM, &askStop);
#endif
}

constexpr auto kPoll = std::chrono::milliseconds{20};

bool readFile(const std::filesystem::path& path, std::string& text) {
    std::FILE* file = std::fopen(path.string().c_str(), "rb");
    if (file == nullptr) {
        return false;
    }
    std::array<char, 4096> buffer{};
    std::size_t read = 0;
    while ((read = std::fread(buffer.data(), 1, buffer.size(), file)) > 0) {
        text.append(buffer.data(), read);
    }
    const bool kRead = std::ferror(file) == 0;
    std::fclose(file);
    return kRead;
}

/// Whether the file holds something, as the server writes it once it
/// listens.
bool written(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && std::filesystem::file_size(path, error) > 0 && !error;
}

/// A UDP port of this machine that nothing held a moment ago, picked by the
/// system, or none.
std::optional<std::uint16_t> freePort() {
#if defined(_WIN32)
    WSADATA began{};
    if (::WSAStartup(MAKEWORD(2, 2), &began) != 0) {
        return std::nullopt;
    }
    const SOCKET kSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const bool kOpen = kSocket != INVALID_SOCKET;
    int size = sizeof(sockaddr_in);
#else
    const int kSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const bool kOpen = kSocket >= 0;
    socklen_t size = sizeof(sockaddr_in);
#endif
    sockaddr_in where{};
    where.sin_family = AF_INET;
    where.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool kNamed = kOpen && ::bind(kSocket, reinterpret_cast<const sockaddr*>(&where), sizeof where) == 0 &&
                        ::getsockname(kSocket, reinterpret_cast<sockaddr*>(&where), &size) == 0;
#if defined(_WIN32)
    if (kOpen) {
        ::closesocket(kSocket);
    }
    ::WSACleanup();
#else
    if (kOpen) {
        ::close(kSocket);
    }
#endif
    return kNamed ? std::optional{ntohs(where.sin_port)} : std::nullopt;
}

/// A new folder of this user's alone among the system's temporary ones, gone with
/// this.
class OwnFolder {
public:
    OwnFolder() {
        std::array<char, 40> name{};
        static_cast<void>(std::snprintf(name.data(),
                                        name.size(),
                                        "rawframe-play-%016llx",
                                        static_cast<unsigned long long>(base::secureRandomWord())));
        std::error_code error;
        const std::filesystem::path kPath = std::filesystem::temp_directory_path(error) / name.data();
        // One that is there already is somebody else's.
        if (error || !std::filesystem::create_directory(kPath, error) || error) {
            return;
        }
        path_ = kPath;
        std::filesystem::permissions(kPath, std::filesystem::perms::owner_all, error);
    }
    ~OwnFolder() {
        if (!path_.empty()) {
            std::error_code error;
            std::filesystem::remove_all(path_, error);
        }
    }
    OwnFolder(const OwnFolder&) = delete;
    OwnFolder& operator=(const OwnFolder&) = delete;

    /// Empty where there is none.
    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

/// Asks the child to stop and waits its grace, then kills it; its exit code.
int stopWithin(process::Child& child, std::chrono::milliseconds grace, std::string_view name = "server") {
    if (const auto kEnded = child.exited()) {
        return *kEnded;
    }
    static_cast<void>(child.requestStop());
    const auto kUntil = std::chrono::steady_clock::now() + grace;
    while (!child.exited().has_value() && std::chrono::steady_clock::now() < kUntil) {
        std::this_thread::sleep_for(kPoll);
    }
    if (!child.exited().has_value()) {
        std::fprintf(stderr,
                     "rawframe-play: the %.*s did not stop within its grace; it is killed\n",
                     static_cast<int>(name.size()),
                     name.data());
        child.kill();
    }
    return child.exited().value_or(-1);
}

/// What following a channel needs, read from the configuration.
struct Follow {
    std::string installer;
    std::string library;
    std::string subject;
    std::string channel;
    std::string origin;
    std::string authorities;
    std::string log;
    std::chrono::milliseconds within{};
};

/// The follow the configuration asks for, if any; false for one it names
/// only in part.
bool followOf(const composition::Configuration& configuration,
              const std::filesystem::path& base,
              std::optional<Follow>& follow) {
    const auto kInstaller = configuration.path("play.installer");
    if (!kInstaller.has_value()) {
        return true;
    }
    const auto kLibrary = configuration.path("play.library");
    const auto kSubject = configuration.text("play.follow_subject");
    const auto kOrigin = configuration.text("play.follow_origin");
    const auto kWithin = configuration.unsignedInteger("play.follow_ms", 60'000);
    if (!kLibrary.has_value() || !kSubject.has_value() || !kOrigin.has_value() || !kWithin.has_value()) {
        return false;
    }
    // A URL as it is; a directory under the file's, as every other path.
    const std::string_view kOriginText = *kOrigin;
    const bool kUrl = kOriginText.starts_with("http://") || kOriginText.starts_with("https://");
    follow = Follow{.installer = std::string{*kInstaller},
                    .library = std::string{*kLibrary},
                    .subject = std::string{*kSubject},
                    .channel = std::string{configuration.text("play.follow_channel").value_or("stable")},
                    .origin = kUrl ? std::string{kOriginText} : (base / std::string{kOriginText}).string(),
                    .authorities = std::string{configuration.path("play.follow_authorities").value_or("")},
                    .log = std::string{configuration.path("play.follow_log").value_or("")},
                    .within = std::chrono::milliseconds{*kWithin}};
    return true;
}

/// What a follow ends with where the channel's game is of a newer version of the
/// engine than this folder, and of an older one.
constexpr int kNewerEngine = 3;
constexpr int kOlderEngine = 4;

/// Runs the install program's follow, within its time; false when a stop
/// was asked meanwhile. What it ends with is said, never a reason not to
/// play, and `newer` is whether it was `kNewerEngine`.
bool followed(const Follow& follow, std::chrono::milliseconds grace, bool& newer) {
    std::vector<std::string> arguments{"follow", follow.library, follow.subject, follow.channel, follow.origin};
    if (!follow.authorities.empty()) {
        arguments.insert(arguments.end(), {"--authorities", follow.authorities});
    }
    auto child =
        process::Child::start({.program = follow.installer, .arguments = std::move(arguments), .output = follow.log});
    if (!child.has_value()) {
        std::fprintf(stderr,
                     "rawframe-play: %s; playing what the library has\n",
                     std::string{child.error().description()}.c_str());
        return true;
    }
    const auto kUntil = std::chrono::steady_clock::now() + follow.within;
    while (!child->exited().has_value() && !stopAsked.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < kUntil) {
        std::this_thread::sleep_for(kPoll);
    }
    const bool kInTime = child->exited().has_value();
    const int kCode = stopWithin(*child, grace, "install program");
    if (stopAsked.load(std::memory_order_acquire)) {
        return false;
    }
    if (!kInTime) {
        std::fputs("rawframe-play: following the channel took too long; playing what the library has\n", stderr);
    } else if (kCode == kNewerEngine) {
        newer = true;
        std::fputs("rawframe-play: the channel has a game of a newer version of the engine, which needs a new "
                   "export of it; playing what the library has\n",
                   stderr);
    } else if (kCode == kOlderEngine) {
        std::fputs("rawframe-play: the channel's game is of an older version of the engine than this folder; playing "
                   "what the library has\n",
                   stderr);
    } else if (kCode != 0) {
        std::fprintf(
            stderr, "rawframe-play: following the channel ended with %d; playing what the library has\n", kCode);
    }
    return true;
}

/// Whether a player started this with nowhere to read what it writes.
bool unread = false;

/// Whether the game of a newer engine that the install program's `log` names
/// (`newer engine ...`) is the one a player was told of last; it is from here on.
/// Never where there is no log, or none can be kept beside it.
bool toldBefore(const std::string& log) {
    std::string text;
    if (!unread || log.empty() || !readFile(log, text)) {
        return false;
    }
    const std::size_t kFrom = text.find("newer engine ");
    const std::string kNamed =
        kFrom == std::string::npos ? std::string{} : text.substr(kFrom, text.find('\n', kFrom) - kFrom);
    const std::string kKept = log + ".told";
    if (std::string told; readFile(kKept, told) && told == kNamed) {
        return true;
    }
    std::ofstream{kKept, std::ios::binary | std::ios::trunc} << kNamed;
    return false;
}

/// Why the program whose log this is did not start, in its own words: the
/// message of its last `start_failed` record; empty where there is none.
std::string reasonIn(const std::string& log) {
    std::string text;
    if (log.empty() || !readFile(log, text)) {
        return {};
    }
    constexpr std::string_view kMessage = "\"message\":\"";
    const std::size_t kRecord = text.rfind("\"code\":\"start_failed\"");
    const std::size_t kFrom = kRecord == std::string::npos ? kRecord : text.find(kMessage, kRecord);
    if (kFrom == std::string::npos || text.find('\n', kRecord) < kFrom) {
        return {};
    }
    const std::size_t kStart = kFrom + kMessage.size();
    return text.substr(kStart, text.find('"', kStart) - kStart);
}

/// Tells a player who reads no console, in a message under the game's title.
void show(const composition::Configuration& configuration,
          play::Told told,
          std::string_view log = {},
          std::string_view why = {}) {
    if (unread) {
        static_cast<void>(play::tellPlayer(configuration.text("play.title").value_or("Rawframe"), told, log, why));
    }
}

/// Says why the game cannot be started before any program of it ran, to whoever
/// reads the console, and to a player who reads none in a message under `title`;
/// the exit code `code`.
int notStarted(std::string_view title, const std::string& why, int code) {
    std::fprintf(stderr, "rawframe-play: %s\n", why.c_str());
    if (unread) {
        static_cast<void>(play::tellPlayer(title, play::Told::NotStarted, {}, why));
    }
    return code;
}

/// Says that `who` (the server, the client) ended the game and how, and to a
/// player who reads no console what `told` says. Where it never `ran`, its log is
/// not looked at: it may be an earlier run's.
void tell(const composition::Configuration& configuration,
          play::Told told,
          const std::string& who,
          std::string how,
          bool ran = true) {
    const std::string kLog = ran ? configuration.path("play." + who + "_log").value_or("") : "";
    // A client that knows why, as one without a graphics card does, says so in
    // the player's language and writes that it has: no second message then.
    const std::string kRecord = "\"code\":\"" + std::string{diagnostics::kPlayerToldCode} + "\"";
    std::string text;
    const bool kTold = !kLog.empty() && readFile(kLog, text) && text.contains(kRecord);
    const std::string kReason = reasonIn(kLog);
    if (!kReason.empty()) {
        how += " (" + kReason + ")";
    }
    std::fprintf(
        stderr, "rawframe-play: the %s %s%s\n", who.c_str(), how.c_str(), kTold ? ", and told the player why" : "");
    if (!kTold) {
        show(configuration, told, kLog, kReason);
    }
}

/// Where the game is played from this folder already: brings its window forward,
/// or says so where there is none after a moment, one that is only starting or a
/// player of another account. Whether the game ended in that moment instead, its
/// window closed just before.
bool endedMeanwhile(base::FileLock& playing,
                    const composition::Configuration& configuration,
                    const std::string& client) {
    const auto kUntil = std::chrono::steady_clock::now() + std::chrono::seconds{4};
    bool forward = false;
    while (!forward && std::chrono::steady_clock::now() < kUntil) {
        std::this_thread::sleep_for(kPoll);
        if (playing.holder() != base::Holder::Another) {
            return true;
        }
        forward = play::bringForward(client);
    }
    std::fputs("rawframe-play: the game is running already, started from this folder\n", stderr);
    if (!forward) {
        show(configuration, play::Told::Running);
    }
    return false;
}

/// Waits for a launcher whose game was closed and whose server is still stopping;
/// whether it ended within `ending`.
bool ended(base::FileLock& folder, std::chrono::milliseconds ending) {
    const auto kUntil = std::chrono::steady_clock::now() + ending;
    while (folder.holder() == base::Holder::Another) {
        if (std::chrono::steady_clock::now() > kUntil) {
            return false;
        }
        std::this_thread::sleep_for(kPoll);
    }
    return true;
}

/// Whether the server `configuration` describes keeps a save.
bool keepsSave(const std::string& configuration) {
    std::string text;
    if (!readFile(configuration, text)) {
        return false;
    }
    const auto kServer = composition::Configuration::parse(text, ".");
    return kServer.has_value() && kServer->text("save.directory").has_value();
}

} // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    HANDLE standardError = ::GetStdHandle(STD_ERROR_HANDLE);
    unread = standardError == nullptr || standardError == INVALID_HANDLE_VALUE ||
             ::GetFileType(standardError) == FILE_TYPE_UNKNOWN;
#else
    // Until its settings are read, which say it: started bare, as a player starts
    // it, and not by a script.
    unread = argc == 1 && ::isatty(STDERR_FILENO) == 0;
#endif
    std::filesystem::path file;
    if (argc == 3 && std::string_view{argv[1]} == "--config") {
        file = argv[2];
    } else if (argc == 1) {
        std::error_code error;
        file = std::filesystem::canonical(process::ownExecutable(), error).parent_path() / "play.conf";
    } else {
        std::fputs("usage: rawframe-play [--config <file>]\n", stderr);
        return 2;
    }
    std::error_code error;
    const std::filesystem::path kBase = std::filesystem::absolute(file, error).parent_path();
    std::string text;
    if (error || !readFile(file, text)) {
        return notStarted("Rawframe", "cannot read " + file.string(), 2);
    }
    const auto kConfiguration = composition::Configuration::parse(text, kBase.string());
    if (!kConfiguration.has_value()) {
        return notStarted("Rawframe", std::string{kConfiguration.error().description()}, 2);
    }
    const composition::Configuration& configuration = *kConfiguration;
    const std::string kTitle{configuration.text("play.title").value_or("Rawframe")};
    const auto kServer = configuration.path("play.server");
    const auto kServerConfig = configuration.path("play.server_config");
    const auto kClient = configuration.path("play.client");
    const auto kClientConfig = configuration.path("play.client_config");
    const auto kFreePort = configuration.truth("play.free_port", false);
    const auto kSays = configuration.truth("play.says", false);
    const auto kWait = configuration.unsignedInteger("play.wait_ms", 60'000);
    const auto kGrace = configuration.unsignedInteger("play.grace_ms", 10'000);
    if (!kServer || !kServerConfig || !kClient || !kClientConfig || !kFreePort.has_value() || !kSays.has_value() ||
        !kWait.has_value() || !kGrace.has_value()) {
        return notStarted(kTitle, "the configuration names the server, the client and their configurations", 2);
    }
#if !defined(_WIN32)
    unread = *kSays && ::isatty(STDERR_FILENO) == 0;
#endif
    // The server and the client would each refuse, to nobody who reads them.
    if (const std::string kWhy = base::processorRefused(base::thisProcessor()); !kWhy.empty()) {
        std::fprintf(stderr, "rawframe-play: %s\n", kWhy.c_str());
        show(configuration, play::Told::OldProcessor, {}, kWhy);
        return base::kProcessorRefusedExit;
    }
    const std::chrono::milliseconds kGraceTime{*kGrace};
    // One start of a game at a time from one folder: its settings, its logs and what
    // the driver compiled for it lie there, and two would write over one another's.
    // One is held while the game is played, and one until its server has stopped: a
    // start between the two waits a moment and plays.
    base::FileLock playing{*kClientConfig};
    base::FileLock folder{file};
    if (playing.holder() == base::Holder::Another && !endedMeanwhile(playing, configuration, *kClient)) {
        return 3;
    }
    if (!ended(folder, kGraceTime + std::chrono::seconds{1})) {
        std::fputs("rawframe-play: the game's last server does not end\n", stderr);
        show(configuration, play::Told::Closing);
        return 3;
    }
    // Not before: a second start leaves the first one's lines alone.
    if (unread) {
        std::error_code beside;
        const std::string kLog =
            (std::filesystem::canonical(process::ownExecutable(), beside).parent_path() / "play.log").string();
        // A folder nothing may be written in has none.
        if (std::ofstream{kLog, std::ios::app}.is_open()) {
            static_cast<void>(std::freopen(kLog.c_str(), "w", stderr));
        }
    }
    // For as long as a box says why, the next start is not held up.
    const auto kNotStarted = [&](const std::string& why, int code) {
        playing.release();
        folder.release();
        return notStarted(kTitle, why, code);
    };
    std::optional<Follow> follow;
    if (!followOf(configuration, kBase, follow)) {
        return kNotStarted("a follow names the installer, the library, the subject, and the origin", 2);
    }
    bridgeStops();
    bool newer = false;
    if (follow.has_value() && !followed(*follow, kGraceTime, newer)) {
        return 1;
    }
    if (newer && !toldBefore(follow->log)) {
        show(configuration, play::Told::NewerEngine);
    }

    const OwnFolder kOwn;
    if (kOwn.path().empty()) {
        return kNotStarted("no folder can be made among the system's temporary ones", 1);
    }
    const std::filesystem::path kFingerprint = kOwn.path() / "fingerprint";
    std::vector<std::string> serverArguments = {
        "--config", *kServerConfig, "--set", "network.quic.fingerprint_file=" + kFingerprint.generic_string()};
    std::vector<std::string> clientArguments = {"--config",
                                                *kClientConfig,
                                                "--set",
                                                "network.quic.pin_file=" + kFingerprint.generic_string(),
                                                "--set",
                                                "network.quic.pin_awaited=true"};
    // A server that keeps a save stays on the port the files name, which another
    // one of this folder, started by hand or still ending, holds against it.
    if (*kFreePort && !keepsSave(*kServerConfig)) {
        const auto kPort = freePort();
        if (!kPort.has_value()) {
            return kNotStarted("this machine has no free port", 1);
        }
        const std::string kWhere = "127.0.0.1:" + std::to_string(*kPort);
        serverArguments.insert(serverArguments.end(), {"--set", "replication.endpoint=" + kWhere});
        clientArguments.insert(clientArguments.end(), {"--set", "bots.endpoint=" + kWhere});
    }
    // The server and the client stop with the launcher however it ends, so
    // a launcher killed leaves no server holding the game's port.
    // Both are told one secret, by which the server knows its own player.
    const std::vector<std::pair<std::string, std::string>> kOwnPlayer = {
        {process::kOwnPlayerVariable, process::ownPlayerSecret()}};
    auto server = process::Child::start({.program = *kServer,
                                         .arguments = serverArguments,
                                         .output = configuration.path("play.server_log").value_or(""),
                                         .stopsWithThis = true,
                                         .given = kOwnPlayer});
    if (!server.has_value()) {
        playing.release();
        folder.release();
        tell(configuration,
             play::Told::NotStarted,
             "server",
             "cannot be started (" + std::string{server.error().description()} + ")",
             false);
        return 1;
    }
    auto client = process::Child::start({.program = *kClient,
                                         .arguments = clientArguments,
                                         .output = configuration.path("play.client_log").value_or(""),
                                         .stopsWithThis = true,
                                         .given = kOwnPlayer});
    if (!client.has_value()) {
        stopWithin(*server, kGraceTime);
        playing.release();
        folder.release();
        tell(configuration,
             play::Told::NotStarted,
             "client",
             "cannot be started (" + std::string{client.error().description()} + ")",
             false);
        return 1;
    }
    // Until the client ends, the server ends or listens too late, or a stop is
    // asked.
    const auto kUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds{*kWait};
    bool listening = false;
    while (!client->exited().has_value() && !server->exited().has_value() &&
           !stopAsked.load(std::memory_order_acquire)) {
        listening = listening || written(kFingerprint);
        if (!listening && std::chrono::steady_clock::now() > kUntil) {
            break;
        }
        std::this_thread::sleep_for(kPoll);
    }
    const bool kStopped = stopAsked.load(std::memory_order_acquire);
    const bool kClientFirst = client->exited().has_value();
    const bool kServerFirst = !kClientFirst && server->exited().has_value();
    const int kClientCode = stopWithin(*client, kGraceTime, "client");
    playing.release();
    const int kServerCode = stopWithin(*server, kGraceTime);
    // Both have ended: a message left open keeps no next start away.
    folder.release();
    if (!kStopped && !kClientFirst) {
        tell(configuration,
             listening ? play::Told::ServerStopped : play::Told::NotStarted,
             "server",
             kServerFirst ? "ended with " + std::to_string(kServerCode) : std::string{"did not listen in time"});
        return 1;
    }
    if (!kStopped && kClientCode != 0) {
        tell(configuration, play::Told::Stopped, "client", "ended with " + std::to_string(kClientCode));
    }
    return kClientCode;
}
