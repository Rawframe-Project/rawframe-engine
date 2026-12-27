// A tooling link against an endpoint that misbehaves, over QUIC on this
// machine's loopback interface: a line past the most the tooling protocol
// sends at once ends the link, and what the endpoint says unasked is kept
// to its last kMostUnheardBytes. A link over QUIC and one in this process
// are answered alike, and a session reaches its preview through the
// opener it is given. The part of a mark's gizmo the pointer lights is
// the part drawn under it, at every distance and field of view. A shared
// session refuses a collaborator who takes nothing before it does what is
// asked, and lets them go only once nothing moves.

#include "rawframe/authoring/operations.h"
#include "rawframe/authoring/session.h"
#include "rawframe/authoring_session/host.h"
#include "rawframe/authoring_session/link.h"
#include "rawframe/authoring_session/session.h"
#include "rawframe/document/json.h"
#include "rawframe/network/provider.h"
#include "rawframe/network_quic/certificate.h"
#include "rawframe/network_quic/quic.h"
#include "rawframe/scene/scene.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/view/gizmo.h"
#include "rawframe/world_tooling/direct.h"
#include "rawframe/world_tooling/server.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace rawframe;
using namespace rawframe::authoring_session;

namespace {

/// The most the tooling protocol sends at once, which a link takes as its
/// longest line.
const std::size_t kMostAtOnce = world_tooling::toolingProfile(1).maximumStreamSend;

/// A UDP port nothing holds right now, from the kernel. Anything on the
/// machine may take it next, so it is only a guess: see listening.
std::uint16_t freePort() {
#if defined(_WIN32)
    // Windows' sockets start per process; starting them twice is counted.
    WSADATA started{};
    ::WSAStartup(MAKEWORD(2, 2), &started);
    const SOCKET kSocket = ::socket(AF_INET, SOCK_DGRAM, 0);
    int length = sizeof(sockaddr_in);
#else
    const int kSocket = ::socket(AF_INET, SOCK_DGRAM, 0);
    socklen_t length = sizeof(sockaddr_in);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(kSocket, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    ::getsockname(kSocket, reinterpret_cast<sockaddr*>(&address), &length);
#if defined(_WIN32)
    ::closesocket(kSocket);
#else
    ::close(kSocket);
#endif
    return ntohs(address.sin_port);
}

/// Has `provider` listen on the loopback, and its port. Only the listening
/// takes a port, so where another program had the free one first, the next is
/// tried.
std::uint16_t listening(network::Provider& provider) {
    for (int tries = 0; tries < 16; ++tries) {
        const std::uint16_t kPort = freePort();
        const result::Status kListens = provider.listen({"127.0.0.1:" + std::to_string(kPort)});
        if (kListens.has_value()) {
            return kPort;
        }
        if (kListens.error().errorClass() != result::ErrorClass::AlreadyExists) {
            break;
        }
    }
    RAWFRAME_EXPECT(!"a provider listens");
    return 0;
}

/// The reply line to the record numbered `id`, its answer `answer`.
std::string replyLine(std::int64_t id, std::string_view answer) {
    return R"({"kind":"tooling.reply","id":)" + std::to_string(id) + R"(,"answer":)" + std::string{answer} + "}\n";
}

/// A tooling endpoint on its own thread that welcomes any hello and answers
/// every other record with the bytes `answer` gives for its kind and
/// number, line or not: one sending after another, each begun only once
/// the peer has received all of the one before, so a sending's bytes
/// reach it together.
class Endpoint {
public:
    using Answer = std::function<std::vector<std::string>(std::string_view kind, std::int64_t id)>;

    explicit Endpoint(Answer answer) : answer_(std::move(answer)) {
        const auto kIdentity = network_quic::makeSelfSignedCertificate("rawframe-test", 1);
        auto network = network_quic::QuicNetwork::create(network_quic::QuicSettings{.certificate = *kIdentity});
        network_ = std::move(*network);
        provider_ = std::move(*network_->provider(world_tooling::toolingProfile(1)));
        port_ = listening(*provider_);
        std::ofstream{"link_test.pin"} << network_quic::formatFingerprint(*network_quic::fingerprintOf(*kIdentity))
                                       << "\n";
        std::ofstream{"link_test.token"} << "a token the endpoint takes whatever it is\n";
        thread_ = std::thread{[this] {
            run();
        }};
    }
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;
    ~Endpoint() {
        stop_.store(true);
        thread_.join();
    }

    [[nodiscard]] std::unique_ptr<ToolingLink> link() const {
        std::string said;
        auto made = ToolingLink::open("127.0.0.1:" + std::to_string(port_), "link_test.pin", "link_test.token", said);
        RAWFRAME_EXPECT(made != nullptr);
        return made;
    }

private:
    void run() {
        std::vector<network::Event> events;
        std::string pending;
        std::string outgoing;
        std::deque<std::string> later;
        std::optional<network::ConnectionId> connection;
        network::StreamId stream{};
        while (!stop_.load()) {
            events.clear();
            provider_->poll(events, 64);
            for (const network::Event& kEvent : events) {
                if (kEvent.kind == network::EventKind::StreamBytes) {
                    connection = kEvent.connection;
                    stream = kEvent.stream;
                    pending.append(reinterpret_cast<const char*>(kEvent.bytes.data()), kEvent.bytes.size());
                } else if (kEvent.kind == network::EventKind::Closed) {
                    connection.reset();
                    outgoing.clear();
                    later.clear();
                }
            }
            for (std::size_t end = pending.find('\n'); end != std::string::npos; end = pending.find('\n')) {
                const auto kRecord = document::parse(std::string_view{pending}.substr(0, end));
                pending.erase(0, end + 1);
                const document::Value* kKind = kRecord.has_value() ? kRecord->find("kind") : nullptr;
                const document::Value* kId = kRecord.has_value() ? kRecord->find("id") : nullptr;
                const std::int64_t kNumber = kId != nullptr ? kId->integer().value_or(0) : 0;
                const std::string kNamed = kKind != nullptr && kKind->text() != nullptr ? *kKind->text() : "";
                for (std::string& each : kNamed == "tooling.hello"
                                             ? std::vector{replyLine(kNumber, R"({"kind":"tooling.welcome"})")}
                                             : answer_(kNamed, kNumber)) {
                    later.push_back(std::move(each));
                }
            }
            if (connection.has_value() && outgoing.empty() && !later.empty() &&
                provider_->pendingBytes(*connection, stream) == 0) {
                outgoing = std::move(later.front());
                later.pop_front();
            }
            // Sent a piece at a time while what the peer has not acknowledged
            // stays within half of what a connection holds, so neither a
            // late acknowledgement nor a send past that holding stalls it.
            constexpr std::size_t kPiece = std::size_t{64} << 10U;
            constexpr std::size_t kInFlight = std::size_t{256} << 10U;
            while (connection.has_value() && !outgoing.empty() &&
                   provider_->pendingBytes(*connection, stream) + kPiece <= kInFlight) {
                const std::size_t kSending = std::min(outgoing.size(), kPiece);
                const auto kBytes = std::as_bytes(std::span{outgoing.data(), kSending});
                if (provider_->send(*connection, stream, kBytes).has_value()) {
                    outgoing.erase(0, kSending);
                } else {
                    outgoing.clear();
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
    }

    Answer answer_;
    std::unique_ptr<network_quic::QuicNetwork> network_;
    std::unique_ptr<network::Provider> provider_;
    std::uint16_t port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

/// A reply line whose bytes before its newline are exactly `bytes`.
std::string replyOfLength(std::int64_t id, std::size_t bytes) {
    const std::string kShell = replyLine(id, R"({"pad":""})");
    return replyLine(id, R"({"pad":")" + std::string(bytes - (kShell.size() - 1), 'x') + R"("})");
}

} // namespace

RAWFRAME_TEST(ALineAsLongAsTheProtocolSendsIsTakenAndOnePastItEndsTheLink) {
    const Endpoint kEndpoint{[](std::string_view kind, std::int64_t id) {
        // The longest line the protocol sends, then one byte more and no
        // newline at all.
        return std::vector{kind == "test.longest" ? replyOfLength(id, kMostAtOnce) : std::string(kMostAtOnce + 1, 'x')};
    }};
    const auto kLink = kEndpoint.link();
    if (kLink == nullptr) {
        return;
    }
    const auto kLongest = kLink->ask(R"({"kind":"test.longest","id":1})");
    RAWFRAME_EXPECT(kLongest.has_value() && kLongest->find(R"("pad":"xxx)") != std::string::npos);
    RAWFRAME_EXPECT(!kLink->overran() && !kLink->closed());
    RAWFRAME_EXPECT(!kLink->ask(R"({"kind":"test.past","id":2})").has_value());
    RAWFRAME_EXPECT(kLink->overran() && kLink->closed() && !kLink->silent());
}

RAWFRAME_TEST(ALinkClosesOnceItsLastRecordIsRead) {
    // A program that is a tenth of a second at something else when the last
    // record comes: its machine has it long before.
    std::atomic<bool> read{false};
    const Endpoint kEndpoint{[&read](std::string_view kind, std::int64_t id) {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        read.store(read.load() || kind == "tooling.end");
        return std::vector{replyLine(id, R"({"kind":"tooling.ended"})")};
    }};
    auto link = kEndpoint.link();
    link.reset();
    RAWFRAME_EXPECT(read.load());
}

RAWFRAME_TEST(ALinePastTheLimitEndedWithinOneSendingEndsTheLink) {
    // The bytes that take a line past the limit come with the newline that
    // ends it, so a client that measured only what follows an event's last
    // newline would take it whole: once alone, and once between two other
    // lines.
    for (const bool kBetween : {false, true}) {
        const Endpoint kEndpoint{[kBetween](std::string_view, std::int64_t) {
            return std::vector{std::string{kBetween ? "a\n" : ""} + std::string(kMostAtOnce, 'x'),
                               std::string(100, 'x') + (kBetween ? "\nb" : "\n")};
        }};
        const auto kLink = kEndpoint.link();
        if (kLink == nullptr) {
            return;
        }
        RAWFRAME_EXPECT(!kLink->ask(R"({"kind":"test.past","id":1})").has_value());
        RAWFRAME_EXPECT(kLink->overran() && kLink->closed() && !kLink->silent());
    }
}

/// A line said unasked, numbered `n`, its bytes before its newline
/// `bytes`.
std::string saidLine(std::size_t n, std::size_t bytes) {
    const std::string kShell = R"({"kind":"test.said","n":)" + std::to_string(n) + R"(,"pad":""})";
    return kShell.substr(0, kShell.size() - 2) + std::string(bytes - kShell.size(), 'x') + "\"}\n";
}

RAWFRAME_TEST(WhatAnEndpointSaysUnaskedIsKeptToItsLastBytes) {
    // Lines that each cost a sixty-fourth of the bound with their keeping,
    // two said before each reply, as connect and the adapter, which never
    // take them, would have them said across a session: of 70 said, the 64
    // last are kept.
    constexpr std::size_t kLine = (kMostUnheardBytes / 64) - kUnheardLineCost;
    constexpr std::size_t kAsked = 35;
    std::size_t said = 0;
    const Endpoint kEndpoint{[&said](std::string_view, std::int64_t id) {
        std::string lines = saidLine(said, kLine) + saidLine(said + 1, kLine);
        said += 2;
        return std::vector{lines + replyLine(id, R"({"kind":"test.done"})")};
    }};
    const auto kLink = kEndpoint.link();
    if (kLink == nullptr) {
        return;
    }
    const auto kAskAll = [&kLink] {
        bool all = true;
        for (std::size_t each = 0; each < kAsked; ++each) {
            all = kLink->ask(R"({"kind":"test.say","id":1})").has_value() && all;
        }
        return all;
    };
    RAWFRAME_EXPECT(kAskAll());
    const std::vector<std::string> kHeard = kLink->heard();
    RAWFRAME_EXPECT(kHeard.size() == 64);
    RAWFRAME_EXPECT(!kHeard.empty() && kHeard.front() + "\n" == saidLine(6, kLine));
    RAWFRAME_EXPECT(!kHeard.empty() && kHeard.back() + "\n" == saidLine(69, kLine));
    // Taken, they are no longer counted: the next 70 again leave 64.
    RAWFRAME_EXPECT(kAskAll());
    const std::vector<std::string> kNext = kLink->heard();
    RAWFRAME_EXPECT(kNext.size() == 64 && kNext.front() + "\n" == saidLine(76, kLine));
    // What comes while nobody reads waits with the endpoint, far more than the
    // link holds, and the link goes on.
    for (std::size_t each = 0; each < 3; ++each) {
        RAWFRAME_EXPECT(kLink->send(R"({"kind":"test.say","id":1})"));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{300});
    RAWFRAME_EXPECT(kLink->ask(R"({"kind":"test.say","id":2})").has_value());
}

namespace {

/// The token the served endpoint takes.
const std::string kServedToken(40, 's');

/// A tooling server answering over QUIC on its own thread, as a Runtime's
/// endpoint does in its frames.
class Served {
public:
    explicit Served(world_tooling::ToolingSettings settings) {
        const auto kIdentity = network_quic::makeSelfSignedCertificate("rawframe-test", 1);
        auto network = network_quic::QuicNetwork::create(network_quic::QuicSettings{.certificate = *kIdentity});
        network_ = std::move(*network);
        provider_ = std::move(*network_->provider(world_tooling::toolingProfile(1)));
        port_ = listening(*provider_);
        std::ofstream{"link_test_served.pin"}
            << network_quic::formatFingerprint(*network_quic::fingerprintOf(*kIdentity)) << "\n";
        std::ofstream{"link_test_served.token"} << kServedToken << "\n";
        settings.token = kServedToken;
        server_ = std::move(*world_tooling::ToolingServer::create(*provider_, std::move(settings)));
        thread_ = std::thread{[this] {
            const execution::SteadyClock kClock;
            while (!stop_.load()) {
                server_->serve(nullptr, {}, kClock.now());
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
        }};
    }
    Served(const Served&) = delete;
    Served& operator=(const Served&) = delete;
    ~Served() {
        stop_.store(true);
        thread_.join();
    }

    [[nodiscard]] std::unique_ptr<ToolingLink> link(std::string& said) const {
        return ToolingLink::open(
            "127.0.0.1:" + std::to_string(port_), "link_test_served.pin", "link_test_served.token", said);
    }

private:
    std::unique_ptr<network_quic::QuicNetwork> network_;
    std::unique_ptr<network::Provider> provider_;
    std::unique_ptr<world_tooling::ToolingServer> server_;
    std::uint16_t port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

/// A Runtime this process runs, its endpoint reached through `tooling`, as
/// its host lends it: its tooling participant's part, while it runs.
class InProcess final : public world_tooling::DirectEndpoint {
public:
    InProcess(world_tooling::DirectTooling& tooling, world_tooling::ToolingSettings settings)
        : tooling_(tooling), server_(std::move(*world_tooling::ToolingServer::direct(std::move(settings)))) {
        tooling_.reach(this);
    }
    InProcess(const InProcess&) = delete;
    InProcess& operator=(const InProcess&) = delete;
    ~InProcess() override {
        tooling_.reach(nullptr);
    }

    std::string answer(std::string_view record, bool& ended) override {
        return server_->answerDirect(record, nullptr, {}, ended);
    }

private:
    world_tooling::DirectTooling& tooling_;
    std::unique_ptr<world_tooling::ToolingServer> server_;
};

/// What a link is answered to the same records: asked, sent and heard,
/// and the end.
std::vector<std::string> answersOf(ToolingLink& link) {
    std::vector<std::string> said;
    for (const std::string_view kRecord : {R"({"kind":"tooling.status","id":1})",
                                           R"({"kind":"tooling.read_entity","id":2,"entity":"1:1"})",
                                           R"({"kind":"tooling.pick","id":3,"origin":[0,0,0],"toward":[0,0,1]})",
                                           R"({"kind":"debug.status","id":4})",
                                           R"({"kind":"tooling.nothing","id":5})"}) {
        said.push_back(link.ask(kRecord).value_or("none"));
    }
    // Sent, its reply heard by the time the next asked is answered.
    RAWFRAME_EXPECT(link.send(R"({"kind":"tooling.clicked","id":"clicked"})"));
    said.push_back(link.ask(R"({"kind":"tooling.status","id":6})").value_or("none"));
    for (std::string& each : link.heard()) {
        said.push_back(std::move(each));
    }
    said.push_back(link.ask(R"({"kind":"tooling.end","id":7})").value_or("none"));
    return said;
}

} // namespace

RAWFRAME_TEST(ALinkInTheProcessIsAnsweredAsOneOverQuic) {
    const world_tooling::ToolingSettings kSettings{.grants = {.inspect = true, .view = true}};
    const Served kServed{kSettings};
    std::string welcomed;
    const auto kQuic = kServed.link(welcomed);
    RAWFRAME_EXPECT(kQuic != nullptr);
    // What the host lends outlives the Runtime and the links.
    world_tooling::DirectTooling lent;
    std::optional<InProcess> game{std::in_place, lent, kSettings};
    std::string welcomedHere;
    const auto kHere = ToolingLink::direct(lent, welcomedHere);
    RAWFRAME_EXPECT(kHere != nullptr);
    if (kQuic == nullptr || kHere == nullptr) {
        return;
    }
    RAWFRAME_EXPECT(welcomed == welcomedHere && welcomed.find(R"("grants":["inspect","view"])") != std::string::npos);
    const std::vector<std::string> kOverQuic = answersOf(*kQuic);
    const std::vector<std::string> kInProcess = answersOf(*kHere);
    RAWFRAME_EXPECT(kOverQuic.size() == 8 && kOverQuic == kInProcess);
    RAWFRAME_EXPECT(kOverQuic.size() == 8 && kOverQuic[6].find(R"("id":"clicked")") != std::string::npos);
    RAWFRAME_EXPECT(kHere->closed() && !kHere->silent() && !kHere->overran());

    // A link to a Runtime that stopped is closed, silent; one to a Runtime
    // not running is not made.
    std::string said;
    const auto kSecond = ToolingLink::direct(lent, said);
    RAWFRAME_EXPECT(kSecond != nullptr && !kSecond->closed());
    game.reset();
    RAWFRAME_EXPECT(kSecond != nullptr && !kSecond->ask(R"({"kind":"tooling.status","id":1})").has_value() &&
                    kSecond->closed() && kSecond->silent());
    world_tooling::DirectTooling stopped;
    RAWFRAME_EXPECT(ToolingLink::direct(stopped, said) == nullptr && said == "the game is not running");
}

RAWFRAME_TEST(ASessionReachesItsPreviewThroughItsOpener) {
    const std::filesystem::path kGame = test::scratchDirectory("opened");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    world_tooling::DirectTooling lent;
    const InProcess kRunning{lent, {.grants = {.inspect = true, .view = true}}};
    std::vector<bool> asked;
    bool declined = false;
    Session session{
        kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget& target, bool server, std::string& said) {
            asked.push_back(server);
            RAWFRAME_EXPECT(target.endpoint == "edited");
            return declined ? nullptr : ToolingLink::direct(lent, said);
        }};
    bool ended = false;
    RAWFRAME_EXPECT(session
                        .answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                    std::to_string(authoring::kSurfaceGeneration) + "}",
                                ended)
                        .find(R"("answer")") != std::string::npos);
    // Its endpoint is no address: only the opener reaches it, the game's
    // client and its server alike.
    const std::string kPreview =
        R"({"kind":"authoring.preview","id":2,"scene":"g.game","preview":{"endpoint":"edited","pinFile":"-",)"
        R"("tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})";
    RAWFRAME_EXPECT(session.answer(kPreview, ended).find(R"("previewing":true)") != std::string::npos);
    RAWFRAME_EXPECT((asked == std::vector{false, true}));
    // An opener that gives none and says nothing leaves the target to QUIC,
    // which reaches a loopback address alone.
    declined = true;
    RAWFRAME_EXPECT(session.answer(kPreview, ended).find(R"("code":"capability_denied")") != std::string::npos);
    RAWFRAME_EXPECT((asked == std::vector{false, true, false}));
}

namespace {

/// A scene of one entity, the gate, standing at the World's origin, in
/// the one form a scene is read in.
std::string gateScene() {
    scene::Scene made;
    made.schema.push_back({.component = "rawframe.physics3d.pose", .mark = 0x4c7ea4a8be350db8ULL});
    made.entities.push_back(
        scene::SceneEntity{.id = base::parseBits128Hex("6a1f3c520b7d4e98a2c491d5e8f7b360").value,
                           .name = "gate",
                           .components = {scene::SceneComponent{.name = "rawframe.physics3d.pose"}}});
    return scene::writeScene(made).value_or(std::string{});
}

/// Its gate and a post whose id comes before the gate's.
std::string gateAndPostScene() {
    scene::Scene made;
    made.schema.push_back({.component = "rawframe.physics3d.pose", .mark = 0x4c7ea4a8be350db8ULL});
    for (const auto& [kId, kName] : {std::pair{"1a1f3c520b7d4e98a2c491d5e8f7b360", "post"},
                                     std::pair{"6a1f3c520b7d4e98a2c491d5e8f7b360", "gate"}}) {
        made.entities.push_back(
            scene::SceneEntity{.id = base::parseBits128Hex(kId).value,
                               .name = kName,
                               .components = {scene::SceneComponent{.name = "rawframe.physics3d.pose"}}});
    }
    return scene::writeScene(made).value_or(std::string{});
}

/// A Runtime in this process pressed once, which keeps every record it is
/// asked and answers each as a preview that draws what it is told.
class Pressed final : public world_tooling::DirectEndpoint {
public:
    explicit Pressed(world_tooling::DirectTooling& tooling) : tooling_(tooling) {
        tooling_.reach(this);
    }
    Pressed(const Pressed&) = delete;
    Pressed& operator=(const Pressed&) = delete;
    ~Pressed() override {
        tooling_.reach(nullptr);
    }

    std::string answer(std::string_view record, bool&) override {
        asked.emplace_back(record);
        const auto kParsed = document::parse(record);
        const document::Value* kKind = kParsed.has_value() ? kParsed->find("kind") : nullptr;
        const document::Value* kId = kParsed.has_value() ? kParsed->find("id") : nullptr;
        const std::string kFor = kId != nullptr ? document::writeCompact(*kId) : "null";
        const std::string kWhat = kKind != nullptr && kKind->text() != nullptr ? *kKind->text() : std::string{};
        std::string answered = R"({"kind":"tooling.reply","id":)" + kFor + R"(,"answer":)";
        if (kWhat == "tooling.hello") {
            answered += R"({"kind":"tooling.welcome","protocolVersion":1,"grants":["inspect","view"]})";
        } else if (kWhat == "tooling.clicked") {
            // A preview slower than the picks has no answer for it yet.
            if (!answersClicks) {
                return {};
            }
            answered += clicked;
        } else if (kWhat == "tooling.pick" && !picked.empty()) {
            answered += picked;
        } else if (kWhat == "tooling.mark") {
            answered += R"({"kind":"tooling.marked","marked":true})";
        } else if (kWhat == "tooling.hold") {
            answered += R"({"kind":"tooling.held","entity":"2:1","held":true})";
        } else {
            answered += R"({"kind":"tooling.looking","previewing":true,"split":0})";
        }
        return answered + "}\n";
    }

    /// The records asked of kind `kind`, in order.
    std::vector<std::string> of(std::string_view kind) const {
        std::vector<std::string> found;
        for (const std::string& kRecord : asked) {
            if (kRecord.find(R"("kind":")" + std::string{kind} + "\"") != std::string::npos) {
                found.push_back(kRecord);
            }
        }
        return found;
    }

    /// The last record of `kind` it was asked, or nothing.
    std::string last(std::string_view kind) const {
        const std::vector<std::string> kFound = of(kind);
        return kFound.empty() ? std::string{} : kFound.back();
    }

    std::vector<std::string> asked;
    bool answersClicks = true;
    /// What it answers `tooling.clicked` with: one press, and where.
    std::string clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0,5,5],"toward":[0,-50,-50]})";
    /// What it answers `tooling.pick` with, where the ray meets something.
    std::string picked;

private:
    world_tooling::DirectTooling& tooling_;
};

} // namespace

RAWFRAME_TEST(EveryToolAMarkMayNameIsAGizmo) {
    for (std::size_t tool = 0; tool < authoring::kMarkTools.size(); ++tool) {
        RAWFRAME_EXPECT(view::gizmoToolNamed(authoring::kMarkTools.at(tool)) == static_cast<view::GizmoTool>(tool));
    }
}

RAWFRAME_TEST(ADragsMarkHoldsItsEntityInAPreviewInTheProcessAtOnce) {
    const std::filesystem::path kGame = test::scratchDirectory("held");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    RAWFRAME_EXPECT(session
                        .answer(R"({"kind":"authoring.preview","id":2,"scene":"g.game","preview":{"endpoint":"edited",)"
                                R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                                ended)
                        .find(R"("previewing":true)") != std::string::npos);
    // The first pick reads the press the preview has now: nothing waits
    // a frame for it.
    RAWFRAME_EXPECT(
        session.answer(R"({"kind":"authoring.pick","id":3,"scene":"g.game"})", ended).find(R"("clicks":1)") !=
        std::string::npos);
    // A drag's mark has the preview draw what it holds there, turned.
    const std::string kHeld =
        session.answer(R"({"kind":"authoring.mark","id":4,"scene":"g.game","at":[1,0,2],"held":)"
                       R"({"source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","turn":[0,0.6,0,0.8]}})",
                       ended);
    RAWFRAME_EXPECT(kHeld.find(R"("held":true)") != std::string::npos);
    RAWFRAME_EXPECT(running.of("tooling.hold") ==
                    std::vector<std::string>{R"({"kind":"tooling.hold","id":0,"scene":"g.game",)"
                                             R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","at":[1,0,2],)"
                                             R"("turn":[0,0.6,0,0.8]})"});
    RAWFRAME_EXPECT(running.last("tooling.mark").find(R"("at":[1,0,2])") != std::string::npos);
    // A plain mark leaves the hold to end itself; held null lets go, once.
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":5,"scene":"g.game","at":[1,0,2]})", ended));
    RAWFRAME_EXPECT(running.of("tooling.hold").size() == 1);
    for (const char* kLetGo : {R"({"kind":"authoring.mark","id":6,"scene":"g.game","at":[0,0,0],"held":null})",
                               R"({"kind":"authoring.mark","id":7,"scene":"g.game","at":[0,0,0],"held":null})"}) {
        static_cast<void>(session.answer(kLetGo, ended));
    }
    RAWFRAME_EXPECT(running.of("tooling.hold").size() == 2 &&
                    running.last("tooling.hold") == R"({"kind":"tooling.hold","id":0,"source":null})");
}

RAWFRAME_TEST(APickBeforeASlowPreviewAnswersSaysNothingOfItsPresses) {
    const std::filesystem::path kGame = test::scratchDirectory("slow");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    running.answersClicks = false;
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    RAWFRAME_EXPECT(session
                        .answer(R"({"kind":"authoring.preview","id":2,"scene":"g.game","preview":{"endpoint":"edited",)"
                                R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                                ended)
                        .find(R"("previewing":true)") != std::string::npos);
    // Pick after pick with no answer: its presses unknown, never none, so a
    // drag held is not taken for let go.
    for (const char* kPick : {R"({"kind":"authoring.pick","id":3,"scene":"g.game"})",
                              R"({"kind":"authoring.pick","id":4,"scene":"g.game"})"}) {
        const std::string kPicked = session.answer(kPick, ended);
        RAWFRAME_EXPECT(kPicked.find(R"("clicks":null)") != std::string::npos &&
                        kPicked.find(R"("clicks":0)") == std::string::npos);
    }
    RAWFRAME_EXPECT(running.of("tooling.clicked").size() == 1);
}

RAWFRAME_TEST(ADragsOutlineAndMarkGoWithWhatItHoldsAndBackOnceLetGo) {
    const std::filesystem::path kGame = test::scratchDirectory("held_outline");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    std::ofstream{kGame / "s.scene", std::ios::binary} << gateScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    RAWFRAME_EXPECT(
        session
            .answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                    R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                    ended)
            .find(R"("previewing":true)") != std::string::npos);
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":3,"scene":"s.scene","at":[0,0,0]})", ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.outline","id":4,"scene":"s.scene","outlines":)"
                                     R"([{"color":[0,0,1],"entities":["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]}]})",
                                     ended));
    RAWFRAME_EXPECT(running.last("tooling.outlines").find(R"("center":[0,0,0])") != std::string::npos);
    // Held five meters along X: its outline is drawn there.
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":5,"scene":"s.scene","at":[5,0,1],"held":)"
                                     R"({"source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","turn":[0,0,0,1]}})",
                                     ended));
    RAWFRAME_EXPECT(running.last("tooling.outlines").find(R"("center":[5,0,1])") != std::string::npos);
    // The pointer then over the mark's X axis where the drag has it, not
    // where it began: that part is lit there, so the mark stays with what
    // it holds.
    running.clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0,5,5],"toward":[0,-50,-50],"eye":[5.6,0,11],)"
                      R"("fieldOfView":60,"pointOrigin":[5.6,0,11],"pointToward":[0,0,-20]})";
    const std::size_t kMarksBefore = running.of("tooling.mark").size();
    static_cast<void>(session.answer(R"({"kind":"authoring.pick","id":6,"scene":"s.scene"})", ended));
    const std::vector<std::string> kMarks = running.of("tooling.mark");
    RAWFRAME_EXPECT(kMarks.size() == kMarksBefore + 1 && kMarks.back().find(R"("at":[5,0,1])") != std::string::npos &&
                    kMarks.back().find(R"("lit":"x")") != std::string::npos);
    // Let go: the outline goes back to where the scene has it.
    static_cast<void>(
        session.answer(R"({"kind":"authoring.mark","id":7,"scene":"s.scene","at":[0,0,0],"held":null})", ended));
    RAWFRAME_EXPECT(running.last("tooling.outlines").find(R"("center":[0,0,0])") != std::string::npos);
}

RAWFRAME_TEST(APressCalledOffMovesNothingHoweverThePointerMovesAfter) {
    const std::filesystem::path kGame = test::scratchDirectory("called_off");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game"} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest"} << "module p\n";
    std::ofstream{kGame / "s.scene"} << gateScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    static_cast<void>(session.answer(
        R"({"kind":"authoring.select","id":3,"scene":"s.scene","entities":["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]})",
        ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":4,"scene":"s.scene","at":[0,0,0]})", ended));
    // Pressed on the mark's X axis and not moved yet when the window is
    // lost: the pointer back over the view, no button held, drags nothing.
    running.clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"pointOrigin":[0.6,0,10],"pointToward":[0,0,-20]})";
    static_cast<void>(session.answer(R"({"kind":"authoring.pick","id":5,"scene":"s.scene"})", ended));
    running.clicked = R"({"kind":"tooling.clicked","count":1,"calledOff":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"pointOrigin":[2,0,10],"pointToward":[0,0,-20]})";
    for (const char* kPick : {R"({"kind":"authoring.pick","id":6,"scene":"s.scene"})",
                              R"({"kind":"authoring.pick","id":7,"scene":"s.scene"})"}) {
        const std::string kPicked = session.answer(kPick, ended);
        RAWFRAME_EXPECT(kPicked.find(R"("calledOff":1)") != std::string::npos &&
                        kPicked.find(R"("dragging":null)") != std::string::npos &&
                        kPicked.find(R"("moved":null)") != std::string::npos &&
                        kPicked.find(R"("box":null)") != std::string::npos);
    }
    // The next press drags as any does.
    running.clicked = R"({"kind":"tooling.clicked","count":2,"calledOff":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"pointOrigin":[2,0,10],"pointToward":[0,0,-20]})";
    RAWFRAME_EXPECT(
        session.answer(R"({"kind":"authoring.pick","id":8,"scene":"s.scene"})", ended).find(R"("by":[1.4,0,0])") !=
        std::string::npos);
}

RAWFRAME_TEST(ADragLetGoWhereItsRayMeetsNothingMovesAsFarAsItWasShown) {
    const std::filesystem::path kGame = test::scratchDirectory("let_go_past");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    std::ofstream{kGame / "s.scene", std::ios::binary} << gateScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    static_cast<void>(session.answer(
        R"({"kind":"authoring.select","id":3,"scene":"s.scene","entities":["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]})",
        ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":4,"scene":"s.scene","at":[0,0,0]})", ended));
    // Pressed on the mark's X axis and dragged along it, 1.4 meters on.
    running.clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"pointOrigin":[2,0,10],"pointToward":[0,0,-20]})";
    const std::string kDragging = session.answer(R"({"kind":"authoring.pick","id":5,"scene":"s.scene"})", ended);
    RAWFRAME_EXPECT(kDragging.find(R"("dragging":{)") != std::string::npos &&
                    kDragging.find(R"("by":[1.4,0,0])") != std::string::npos);
    // Let go with the pointer's ray along the axis, which it meets nowhere:
    // moved as far as it was shown, not back to where it began.
    running.clicked = R"({"kind":"tooling.clicked","count":1,"released":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"releaseOrigin":[0,0,5],"releaseToward":[1,0,0]})";
    const std::string kMoved = session.answer(R"({"kind":"authoring.pick","id":6,"scene":"s.scene"})", ended);
    RAWFRAME_EXPECT(kMoved.find(R"("moved":{)") != std::string::npos &&
                    kMoved.find(R"("by":[1.4,0,0])") != std::string::npos);
}

RAWFRAME_TEST(APressOnAPartNoDragMovesDragsTheEntityBehindItFreely) {
    const std::filesystem::path kGame = test::scratchDirectory("free_drag");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    std::ofstream{kGame / "s.scene", std::ios::binary} << gateScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    running.picked = R"({"kind":"tooling.picked","scene":"s.scene",)"
                     R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","point":[0,0,0]})";
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    static_cast<void>(session.answer(
        R"({"kind":"authoring.select","id":3,"scene":"s.scene","entities":["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]})",
        ended));
    // Move's center and Scale's, pressed from above over the gate and let
    // go three meters along X: the gate moved there across the level plane.
    int count = 0;
    for (const char* kTool : {"move", "scale"}) {
        static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":4,"scene":"s.scene","at":[0,0,0],"tool":")" +
                                             std::string{kTool} + "\"}",
                                         ended));
        const std::string kPress = R"({"kind":"tooling.clicked","count":)" + std::to_string(++count) +
                                   R"(,"origin":[0,10,0],"toward":[0,-20,0],"eye":[0,10,0],"fieldOfView":60,)";
        running.clicked = kPress + R"("pointOrigin":[0,10,0],"pointToward":[0,-20,0]})";
        static_cast<void>(session.answer(R"({"kind":"authoring.pick","id":5,"scene":"s.scene"})", ended));
        running.clicked = kPress + R"("released":)" + std::to_string(count) +
                          R"(,"releaseOrigin":[3,10,0],"releaseToward":[0,-20,0]})";
        const std::string kMoved = session.answer(R"({"kind":"authoring.pick","id":6,"scene":"s.scene"})", ended);
        RAWFRAME_EXPECT(kMoved.find(R"("moved":{)") != std::string::npos &&
                        kMoved.find(R"("how":"move","by":[3,0,0])") != std::string::npos);
    }
    RAWFRAME_EXPECT(running.of("tooling.pick").size() == 2);
}

namespace {

/// A point as the tooling writes one.
std::string pointText(const std::array<double, 3>& point) {
    char text[96];
    std::snprintf(text, sizeof text, "[%.17g,%.17g,%.17g]", point[0], point[1], point[2]);
    return text;
}

/// What a preview answers with its pointer from `eye`, seen through
/// `fieldOfView` degrees, over `at`: its ray from a tenth of a meter ahead
/// of the eye, a thousand meters on, and the view it made it in.
std::string pointingAt(const std::array<double, 3>& eye, double fieldOfView, const std::array<double, 3>& at) {
    const std::array<double, 3> kWay = {at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
    const double kLength = std::sqrt((kWay[0] * kWay[0]) + (kWay[1] * kWay[1]) + (kWay[2] * kWay[2]));
    const std::array<double, 3> kOrigin = {
        eye[0] + (kWay[0] / kLength / 10), eye[1] + (kWay[1] / kLength / 10), eye[2] + (kWay[2] / kLength / 10)};
    const std::array<double, 3> kToward = {
        kWay[0] / kLength * 1000, kWay[1] / kLength * 1000, kWay[2] / kLength * 1000};
    char field[32];
    std::snprintf(field, sizeof field, "%.17g", fieldOfView);
    return R"({"kind":"tooling.clicked","count":0,"eye":)" + pointText(eye) + R"(,"fieldOfView":)" + field +
           R"(,"pointOrigin":)" + pointText(kOrigin) + R"(,"pointToward":)" + pointText(kToward) + "}";
}

} // namespace

RAWFRAME_TEST(ASecondDragOfAMarksHandleMovesTheEntityTheFirstDid) {
    const std::filesystem::path kGame = test::scratchDirectory("dragged_twice");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game"} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest"} << "module p\n";
    std::ofstream{kGame / "s.scene"} << gateAndPostScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    // A box chose both, and the mark stands on the gate, whose id is the
    // later.
    static_cast<void>(session.answer(R"({"kind":"authoring.select","id":3,"scene":"s.scene","entities":)"
                                     R"(["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360",)"
                                     R"("1a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]})",
                                     ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":4,"scene":"s.scene",)"
                                     R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","at":[0,0,0]})",
                                     ended));
    // Its X axis dragged 1.4 meters, held there as it goes, and let go.
    running.clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"pointOrigin":[2,0,10],"pointToward":[0,0,-20]})";
    static_cast<void>(session.answer(R"({"kind":"authoring.pick","id":5,"scene":"s.scene"})", ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":6,"scene":"s.scene","at":[1.4,0,0],"held":)"
                                     R"({"source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","turn":[0,0,0,1]}})",
                                     ended));
    running.clicked = R"({"kind":"tooling.clicked","count":1,"released":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"releaseOrigin":[2,0,10],"releaseToward":[0,0,-20]})";
    const std::string kMoved = session.answer(R"({"kind":"authoring.pick","id":7,"scene":"s.scene"})", ended);
    RAWFRAME_EXPECT(kMoved.find(R"("moved":{)") != std::string::npos);
    // Held again where the scene has it once written, as the drag's hold
    // stands until the World follows. Its X axis pressed there and dragged
    // again: still the gate, not the post, which the selection has first.
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":8,"scene":"s.scene","at":[1.4,0,0],"held":)"
                                     R"({"source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","turn":[0,0,0,1]}})",
                                     ended));
    running.clicked = R"({"kind":"tooling.clicked","count":2,"released":1,"origin":[2,0,10],"toward":[0,0,-20],)"
                      R"("eye":[2,0,10],"fieldOfView":60,"pointOrigin":[3,0,10],"pointToward":[0,0,-20]})";
    const std::string kDragging = session.answer(R"({"kind":"authoring.pick","id":9,"scene":"s.scene"})", ended);
    const std::size_t kFrom = kDragging.find(R"("dragging":{)");
    RAWFRAME_EXPECT(kFrom != std::string::npos &&
                    kDragging.find(R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360")", kFrom) != std::string::npos &&
                    kDragging.find("1a1f3c52") == std::string::npos);
}

RAWFRAME_TEST(AMarkThatHoldsAnotherEntityStandsForItAfter) {
    const std::filesystem::path kGame = test::scratchDirectory("held_other");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game"} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest"} << "module p\n";
    std::ofstream{kGame / "s.scene"} << gateAndPostScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    // A box chose both, and the mark stands on the post.
    static_cast<void>(session.answer(R"({"kind":"authoring.select","id":3,"scene":"s.scene","entities":)"
                                     R"(["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360",)"
                                     R"("1a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]})",
                                     ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":4,"scene":"s.scene",)"
                                     R"("source":"1a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","at":[9,0,0]})",
                                     ended));
    // The gate is what a drag then holds, and the mark goes there with it:
    // the X axis pressed there moves the gate, not the post it stood on.
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":8,"scene":"s.scene","at":[1.4,0,0],"held":)"
                                     R"({"source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","turn":[0,0,0,1]}})",
                                     ended));
    running.clicked = R"({"kind":"tooling.clicked","count":2,"released":1,"origin":[2,0,10],"toward":[0,0,-20],)"
                      R"("eye":[2,0,10],"fieldOfView":60,"pointOrigin":[3,0,10],"pointToward":[0,0,-20]})";
    const std::string kDragging = session.answer(R"({"kind":"authoring.pick","id":9,"scene":"s.scene"})", ended);
    const std::size_t kFrom = kDragging.find(R"("dragging":{)");
    RAWFRAME_EXPECT(kFrom != std::string::npos &&
                    kDragging.find(R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360")", kFrom) != std::string::npos &&
                    kDragging.find("1a1f3c52") == std::string::npos);
}

RAWFRAME_TEST(APressLetGoSaysWhetherItMetSomethingAndTheKeysItHeld) {
    const std::filesystem::path kGame = test::scratchDirectory("boxed");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game"} << "program p.kest\n";
    std::ofstream{kGame / "p.kest"} << "module p\n";
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    RAWFRAME_EXPECT(session
                        .answer(R"({"kind":"authoring.preview","id":2,"scene":"g.game","preview":{"endpoint":"edited",)"
                                R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                                ended)
                        .find(R"("previewing":true)") != std::string::npos);
    // Pressed with Shift where the ray meets nothing and let go further
    // across: a box a tool may draw from empty space, adding.
    running.clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0,5,5],"toward":[0,-50,-50],"modifiers":1,)"
                      R"("released":1,"releaseOrigin":[0,5,5],"releaseToward":[10,-50,-50]})";
    const std::string kEmpty = session.answer(R"({"kind":"authoring.pick","id":3,"scene":"g.game"})", ended);
    RAWFRAME_EXPECT(kEmpty.find(R"("box":{"from":[0,-50,-50],"to":[10,-50,-50],"met":false,"modifiers":1})") !=
                    std::string::npos);
    // Pressed plainly on an entity: the box says it met one, so only the
    // Select tool draws it.
    running.picked = R"({"kind":"tooling.picked","scene":"g.game","source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360",)"
                     R"("point":[0,0,0]})";
    running.clicked = R"({"kind":"tooling.clicked","count":2,"origin":[0,5,5],"toward":[0,-50,-50],)"
                      R"("released":2,"releaseOrigin":[0,5,5],"releaseToward":[10,-50,-50]})";
    const std::string kMet = session.answer(R"({"kind":"authoring.pick","id":4,"scene":"g.game"})", ended);
    RAWFRAME_EXPECT(kMet.find(R"("met":true,"modifiers":0})") != std::string::npos);
}

RAWFRAME_TEST(AMarksHandlesMoveTheEntityItStandsFor) {
    const std::filesystem::path kGame = test::scratchDirectory("stands_for");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game"} << "program p.kest\nphysics3d gravity 0 -10 0\n";
    std::ofstream{kGame / "p.kest"} << "module p\n";
    std::ofstream{kGame / "s.scene"} << gateAndPostScene();
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"s.scene","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    static_cast<void>(session.answer(R"({"kind":"authoring.select","id":3,"scene":"s.scene","entities":)"
                                     R"(["6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360",)"
                                     R"("1a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360"]})",
                                     ended));
    // Both chosen, and the mark on the gate, whose id is the later: its X
    // axis moves the gate it stands on, not the post.
    static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":4,"scene":"s.scene",)"
                                     R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","at":[0,0,0]})",
                                     ended));
    running.clicked = R"({"kind":"tooling.clicked","count":1,"origin":[0.6,0,10],"toward":[0,0,-20],)"
                      R"("eye":[0.6,0,10],"fieldOfView":60,"pointOrigin":[2,0,10],"pointToward":[0,0,-20]})";
    const std::string kDragging = session.answer(R"({"kind":"authoring.pick","id":5,"scene":"s.scene"})", ended);
    const std::size_t kFrom = kDragging.find(R"("dragging":{)");
    RAWFRAME_EXPECT(kFrom != std::string::npos &&
                    kDragging.find(R"("source":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360")", kFrom) != std::string::npos &&
                    kDragging.find("1a1f3c52") == std::string::npos);
}

RAWFRAME_TEST(ThePartThePointerLightsIsThePartDrawnUnderIt) {
    const std::filesystem::path kGame = test::scratchDirectory("gizmo");
    std::filesystem::create_directories(kGame);
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    world_tooling::DirectTooling lent;
    Pressed running{lent};
    Session session{kGame / "g.game", kGame, {}, {}, [&](const authoring::PreviewTarget&, bool, std::string& said) {
                        return ToolingLink::direct(lent, said);
                    }};
    bool ended = false;
    static_cast<void>(session.answer(R"({"kind":"authoring.hello","id":1,"surfaceGeneration":)" +
                                         std::to_string(authoring::kSurfaceGeneration) + "}",
                                     ended));
    static_cast<void>(
        session.answer(R"({"kind":"authoring.preview","id":2,"scene":"g.game","preview":{"endpoint":"edited",)"
                       R"("pinFile":"-","tokenFile":"-","server":{"endpoint":"edited","pinFile":"-"}}})",
                       ended));
    const std::array<double, 3> kMark = {3, 1, -4};
    // Seen from above and aside, along no axis, near and far, through a
    // narrow lens and a wide one.
    const std::array<double, 3> kFrom = {0.48, 0.6, 0.64};
    std::int64_t id = 10;
    // The tool, a point of its gizmo in its units, the part drawn there,
    // and whether the point is on the gizmo's far side from the eye.
    struct Aim {
        std::string_view tool;
        std::array<double, 3> local;
        std::string_view drawn;
    };
    const double kRing = view::kGizmoRingRadius;
    const std::array<Aim, 9> kAims = {
        Aim{.tool = "move", .local = {0.9, 0, 0}, .drawn = "x"},
        Aim{.tool = "move", .local = {0, 0.5, 0}, .drawn = "y"},
        Aim{.tool = "move", .local = {0.31, 0, 0.31}, .drawn = "xz"},
        Aim{.tool = "move", .local = {0, 0, 0}, .drawn = "center"},
        // A ring's near half, and its far half, behind the center.
        Aim{.tool = "rotate", .local = {0, kRing * 0.5, kRing * 0.866}, .drawn = "ring_x"},
        Aim{.tool = "rotate", .local = {-kRing * 0.866, -kRing * 0.5, 0}, .drawn = "ring_z"},
        Aim{.tool = "scale", .local = {0, 0, view::kGizmoCubeAt}, .drawn = "scale_z"},
        // Beside an arrow and between the parts: nothing.
        Aim{.tool = "move", .local = {0.6, -0.2, 0}, .drawn = ""},
        Aim{.tool = "rotate", .local = {0.3, 0.3, 0.3}, .drawn = ""},
    };
    for (const double kDistance : {2.0, 20.0, 200.0}) {
        for (const double kField : {30.0, 60.0, 100.0}) {
            const std::array<double, 3> kEye = {kMark[0] + (kFrom[0] * kDistance),
                                                kMark[1] + (kFrom[1] * kDistance),
                                                kMark[2] + (kFrom[2] * kDistance)};
            const view::GizmoFrame kDrawn{.at = kMark, .scale = view::gizmoScale(kMark, kEye, kField)};
            for (const Aim& kAim : kAims) {
                static_cast<void>(session.answer(R"({"kind":"authoring.mark","id":)" + std::to_string(++id) +
                                                     R"(,"scene":"g.game","at":)" + pointText(kMark) + R"(,"tool":")" +
                                                     std::string{kAim.tool} + R"("})",
                                                 ended));
                running.clicked = pointingAt(kEye, kField, view::gizmoPlace(kDrawn, kAim.local));
                const std::string kPicked = session.answer(
                    R"({"kind":"authoring.pick","id":)" + std::to_string(++id) + R"(,"scene":"g.game"})", ended);
                const std::string kLit =
                    kAim.drawn.empty() ? std::string{R"("lit":null)"} : R"("lit":")" + std::string{kAim.drawn} + "\"";
                if (kPicked.find(kLit) == std::string::npos) {
                    std::printf("at %g m through %g degrees, %s's %s: %s\n",
                                kDistance,
                                kField,
                                std::string{kAim.tool}.c_str(),
                                std::string{kAim.drawn}.c_str(),
                                kPicked.c_str());
                }
                RAWFRAME_EXPECT(kPicked.find(kLit) != std::string::npos);
            }
        }
    }
    // The preview told to draw lit what the pointer lit, by its name.
    RAWFRAME_EXPECT(std::ranges::any_of(running.of("tooling.mark"), [](const std::string& record) {
        return record.find(R"("tool":"scale","lit":"scale_z")") != std::string::npos;
    }));
}

namespace {

/// A host's network with one collaborator on it, who says what the case has
/// them say. What they are sent is on its way until the next look, where they
/// take it if `takes`.
class OneCollaborator final : public network::Provider {
public:
    result::Status listen(const network::Endpoint& /*endpoint*/) override {
        return {};
    }
    result::Result<network::ConnectionId> connect(const network::Endpoint& /*endpoint*/) override {
        return network::ConnectionId{};
    }
    result::Result<network::StreamId> openStream(network::ConnectionId /*connection*/, bool /*one*/) override {
        return network::StreamId{};
    }
    result::Status send(network::ConnectionId /*connection*/,
                        network::StreamId /*stream*/,
                        std::span<const std::byte> bytes) override {
        heard.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        onItsWay += bytes.size();
        return {};
    }
    std::size_t pendingBytes(network::ConnectionId /*connection*/,
                             network::StreamId /*stream*/) const noexcept override {
        return onItsWay;
    }
    result::Status sendDatagram(network::ConnectionId /*connection*/, std::span<const std::byte> /*bytes*/) override {
        return {};
    }
    void close(network::ConnectionId /*connection*/) noexcept override {
        closed = true;
    }
    std::size_t poll(std::vector<network::Event>& into, std::size_t /*maximum*/) override {
        onItsWay = takes ? 0 : onItsWay;
        into.insert(into.end(), std::make_move_iterator(events.begin()), std::make_move_iterator(events.end()));
        return std::exchange(events, {}).size();
    }
    network::ProviderStatistics statistics() const noexcept override {
        return {};
    }

    void say(const std::string& record) {
        const auto kBytes = std::as_bytes(std::span{record.data(), record.size()});
        events.push_back({.kind = network::EventKind::StreamBytes,
                          .connection = {.value = connection},
                          .stream = network::StreamId{0},
                          .bytes = {kBytes.begin(), kBytes.end()}});
        events.back().bytes.push_back(std::byte{'\n'});
    }

    std::uint64_t connection = 1;
    bool takes = true;
    bool closed = false;
    std::size_t onItsWay = 0;
    std::string heard;
    std::vector<network::Event> events = {{.kind = network::EventKind::Accepted, .connection = {.value = 1}}};
};

} // namespace

RAWFRAME_TEST(ACollaboratorWhoTakesNothingIsRefusedBeforeAnythingIsDone) {
    const std::filesystem::path kGame = test::scratchDirectory("taking");
    std::filesystem::create_directories(kGame);
    const std::string kToken(48, 'a');
    std::ofstream{kGame / "g.game", std::ios::binary} << "program p.kest\n";
    std::ofstream{kGame / "p.kest", std::ios::binary} << "module p\n";
    std::ofstream{kGame / "s.scene", std::ios::binary} << gateScene();
    std::ofstream{kGame / "tokens", std::ios::binary} << kToken << " ada read edit\n";
    {
        std::ofstream large{kGame / "l.scatter", std::ios::binary};
        large << "scatter 1\nprefab s.scene\nseed 11\narea -27 6.5 54 3\nspacing 2\ncount 12\n";
        for (int line = 0; line < 90'000; ++line) {
            large << std::string(99, '#') << '\n';
        }
    }
    OneCollaborator network;
    Session session{kGame / "g.game", kGame};
    auto host = AuthoringHost::create(network, session, kGame / "tokens");
    RAWFRAME_EXPECT(host.has_value());
    if (!host.has_value()) {
        return;
    }
    const auto kServe = [&](std::int64_t seconds) {
        (*host)->serve({.nanoseconds = seconds * 1'000'000'000});
    };
    const auto kRename = [&](int id, std::size_t padding = 0) {
        network.say(std::string(padding, ' ') + R"({"kind":"authoring.apply","id":)" + std::to_string(id) +
                    R"(,"scene":"s.scene","request":{"formatVersion":1,"kind":"authoring.request","batch":"atomic",)"
                    R"("operations":[{"operation":"scene.rename_entity",)"
                    R"("entity":"6a1f3c52-0b7d-4e98-a2c4-91d5e8f7b360","name":"door"}]}})");
    };
    const auto kRead = [&](int id) {
        network.say(R"({"kind":"authoring.read","id":)" + std::to_string(id) +
                    R"(,"scene":"l.scatter","queries":{"formatVersion":1,"kind":"authoring.query",)"
                    R"("queries":[{"operation":"lines.read"}]}})");
    };
    const auto kHello = [&] {
        network.say(R"({"kind":"authoring.hello","id":0,"surfaceGeneration":)" +
                    std::to_string(authoring::kSurfaceGeneration) + R"(,"token":")" + kToken + "\"}");
    };
    const auto kNamed = [&] {
        std::ifstream scene{kGame / "s.scene", std::ios::binary};
        const std::string kText{std::istreambuf_iterator<char>{scene}, {}};
        return kText.find("\"door\"") != std::string::npos;
    };
    kHello();
    kServe(1);
    RAWFRAME_EXPECT(network.heard.find("authoring.welcome") != std::string::npos);
    // Two answers of 9 MB wait for one who takes nothing: a change asked for
    // then is refused and not made.
    network.takes = false;
    kRead(1);
    kRead(2);
    kRename(3);
    kServe(2);
    RAWFRAME_EXPECT(!kNamed() && (*host)->statistics().held > 18'000'000);
    // Slow is not still: whoever takes a piece now and then stays.
    kServe(20);
    network.takes = true;
    kServe(21);
    network.takes = false;
    kServe(22);
    kServe(51);
    RAWFRAME_EXPECT(!network.closed);
    // Taken at last, both came whole, and the refusal after them; asked again,
    // the change is made.
    const auto kTakesAll = [&](std::int64_t seconds) {
        network.takes = true;
        for (int look = 0; look < 200; ++look) {
            kServe(seconds);
        }
        network.takes = false;
    };
    kTakesAll(52);
    const std::size_t kFirst = network.heard.find(R"("id":1,"answer")");
    const std::size_t kSecond = network.heard.find(R"("id":2,"answer")");
    const std::size_t kRefused = network.heard.find(R"("id":3,"error":{"code":"limit_exceeded")");
    RAWFRAME_EXPECT(kFirst < kSecond && kSecond < kRefused && kRefused != std::string::npos &&
                    kSecond - kFirst > 9'000'000 && kRefused - kSecond > 9'000'000);
    kRename(4, 4'000'000);
    kTakesAll(53);
    RAWFRAME_EXPECT(kNamed() && network.heard.find(R"("id":4,"answer")") != std::string::npos);
    // Nor is the memory of what has gone, or was read, kept.
    RAWFRAME_EXPECT((*host)->statistics().held < 100'000);
    // One for whom something waits half a minute without a byte of it taken is
    // let go.
    kRead(5);
    kServe(60);
    kServe(61);
    kServe(90);
    RAWFRAME_EXPECT(!network.closed);
    kServe(92);
    kServe(93);
    kServe(104);
    RAWFRAME_EXPECT(network.closed);
    // Who leaves is closed to only once the last line has come, however slow.
    network.closed = false;
    network.connection = 2;
    network.onItsWay = 0;
    network.events.push_back({.kind = network::EventKind::Accepted, .connection = {.value = 2}});
    kHello();
    network.say(R"({"kind":"authoring.end","id":6})");
    kServe(110);
    kServe(114);
    kServe(116);
    RAWFRAME_EXPECT(!network.closed && network.heard.find("authoring.ended") != std::string::npos);
    network.takes = true;
    kServe(117);
    kServe(119);
    RAWFRAME_EXPECT(network.closed);
    // One who is not admitted yet has the host hold no long line.
    network.connection = 3;
    network.events.push_back({.kind = network::EventKind::Accepted, .connection = {.value = 3}});
    network.say(std::string(9'000, ' '));
    network.events.back().bytes.pop_back();
    kServe(120);
    RAWFRAME_EXPECT(network.heard.find("a hello is at most 8 KiB") != std::string::npos);
}
