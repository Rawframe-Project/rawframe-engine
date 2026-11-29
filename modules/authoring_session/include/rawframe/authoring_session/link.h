#pragma once

// A client of a running Runtime's tooling endpoint (world_tooling/server.h):
// what `rawframe-author connect` speaks through, and a session's
// preview, over QUIC or, for a Runtime this process runs, directly
// (world_tooling/direct.h); and a collaborator's of a shared session's host
// (host.h), what `rawframe-author join` speaks through.

#include "rawframe/authoring/authored_scene.h"
#include "rawframe/authoring_session/session.h"
#include "rawframe/document/json.h"
#include "rawframe/network/provider.h"
#include "rawframe/network_quic/quic.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::world_tooling {
class DirectTooling;
} // namespace rawframe::world_tooling

namespace rawframe::authoring_session {

/// The most a link keeps of what its endpoint says unasked until `heard`
/// takes it: 64 MiB, each line counted with `kUnheardLineCost` more for
/// its keeping; past it the oldest lines are let go. A bound in bytes, not
/// lines, since a line runs from a few bytes to a whole record: a count
/// would either hold gigabytes or cut a burst a host sends in the open.
/// `rawframe-author connect` and the debug adapter never take them, so this
/// is all they hold of it.
inline constexpr std::size_t kMostUnheardBytes = std::size_t{64} << 20U;
inline constexpr std::size_t kUnheardLineCost = 64;

class LineClient;
class Preview;

/// One connection to a tooling endpoint, welcomed: over QUIC (`open`),
/// said `tooling.end` and closed when it goes, or in this process to a
/// Runtime it runs (`direct`).
class ToolingLink {
public:
    ToolingLink(const ToolingLink&) = delete;
    ToolingLink& operator=(const ToolingLink&) = delete;
    virtual ~ToolingLink() = default;

    /// Connects to `endpoint`, trusting only the certificate `pinFile`
    /// names, and says hello with the token in `tokenFile`, each the first
    /// line of a regular file of at most 4 KiB. `said` is the
    /// welcome line, or the endpoint's refusal line, or why it could not be
    /// reached; the link only when welcomed.
    static std::unique_ptr<ToolingLink>
    open(std::string_view endpoint, const char* pinFile, const char* tokenFile, std::string& said);
    /// The endpoint of a Runtime this process runs, found through what its
    /// host lends it, `tooling`, which outlives the link; said hello with
    /// no token. `said` is the welcome, or why there is none: the Runtime
    /// is not running. Asked only between the Runtime's phases, on the
    /// thread that runs them, it answers at once: a record sent is
    /// answered by the time `heard` is next asked. The link closes when
    /// the Runtime stops.
    static std::unique_ptr<ToolingLink> direct(world_tooling::DirectTooling& tooling, std::string& said);

    /// Sends one record and waits for its reply line; none when the
    /// endpoint closed or kept silent.
    virtual std::optional<std::string> ask(std::string_view record) = 0;
    /// Sends a last record before the link is let go, waiting only until
    /// the endpoint has received it, and at most a moment: a busy program
    /// answers only in its next frame, and one stopped by the system never
    /// does. Whether it was received.
    virtual bool tellLast(std::string_view record) = 0;
    /// Sends one record answered later: its reply kept for `heard`
    /// under the record's own id, so who sends it never waits on the
    /// endpoint's next frame. Whether it was sent.
    virtual bool send(std::string_view record) = 0;
    /// The replies to records sent since last asked, each under its own
    /// id, and what the endpoint said unasked, at most
    /// `kMostUnheardBytes`; without waiting.
    virtual std::vector<std::string> heard() = 0;
    /// Whether the connection ended: the endpoint closed it, or this side
    /// did on a line past its limit (`overran`).
    [[nodiscard]] virtual bool closed() const noexcept = 0;
    /// Whether the endpoint sent a line past the most the tooling protocol
    /// sends at once, 4 MiB, and the link ended rather than hold it.
    [[nodiscard]] virtual bool overran() const noexcept = 0;
    /// Whether the last record asked got no reply because the endpoint
    /// said nothing: its wait ran out, or the connection ended at the idle
    /// timeout while it waited.
    [[nodiscard]] virtual bool silent() const noexcept = 0;

protected:
    ToolingLink() = default;
};

/// One collaborator's connection to a shared session's host, welcomed;
/// said `authoring.end` and closed when it goes.
class HostLink {
public:
    HostLink(const HostLink&) = delete;
    HostLink& operator=(const HostLink&) = delete;
    ~HostLink();

    /// Connects to `endpoint`, trusting only the certificate `pinFile`
    /// names, and says hello with the token in `tokenFile`, as
    /// `ToolingLink::open` does; `said` is the welcome, or the host's
    /// refusal, or why it could not be reached.
    static std::unique_ptr<HostLink>
    open(std::string_view endpoint, const char* pinFile, const char* tokenFile, std::string& said);

    /// Sends one record and waits for its reply line; none when the host
    /// closed or kept silent. What the host says unasked meanwhile is kept
    /// for `heard`.
    std::optional<std::string> ask(std::string_view record);
    /// Sends one record the host answers when it ends (`cook`),
    /// its progress and reply then heard under its own id; whether it was
    /// sent. `cancel`'s operation is that id too.
    [[nodiscard]] bool send(std::string_view record);
    /// The number a record sent with `send` went out under, by its own id.
    [[nodiscard]] std::optional<std::int64_t> sentAs(const document::Value& id) const;
    /// What the host said unasked (`authoring.changed`, presence, a
    /// revocation, and what a record sent is answered with), at most
    /// `kMostUnheardBytes`, waiting up to `withinMilliseconds` for the
    /// first where none was kept.
    std::vector<std::string> heard(std::int64_t withinMilliseconds);
    /// Whether the connection ended: the host closed it, or this side did
    /// on a line past its limit (`overran`).
    [[nodiscard]] bool closed() const noexcept;
    /// Whether the host sent a line past the largest session record,
    /// `authoring::kMaximumSessionRecordBytes`, and the link ended rather
    /// than hold it.
    [[nodiscard]] bool overran() const noexcept;

private:
    HostLink();

    std::unique_ptr<network_quic::QuicNetwork> network_;
    std::unique_ptr<network::Provider> provider_;
    std::unique_ptr<LineClient> client_;
};

/// A shared session's host joined, answering records as a session held
/// here does, so a client of one speaks to the other unchanged: its
/// hello answered with the host's welcome, what the host says unasked
/// given by `poll`, and `end` ending the connection. A record the host
/// answers when it ends (`cook`) is answered as a session answers it,
/// later, through `poll`. The preview of a game played here, which
/// the host cannot reach, is held here: `preview` and the records
/// that only act on it are answered here, the view handed it where this
/// author looks, as they say it and as the host answers.
class JoinedSession final : public Answering {
public:
    JoinedSession(const JoinedSession&) = delete;
    JoinedSession& operator=(const JoinedSession&) = delete;
    ~JoinedSession() override;
    /// Joins as `HostLink::open` does; `said` is the welcome, or why not.
    static std::unique_ptr<JoinedSession>
    open(std::string_view endpoint, const char* pinFile, const char* tokenFile, std::string& said);

    [[nodiscard]] std::string answer(std::string_view line, bool& ended) override;
    [[nodiscard]] std::vector<std::string> poll() override;
    /// Whether the host closed the connection.
    [[nodiscard]] bool closed() const noexcept;

private:
    JoinedSession(std::unique_ptr<HostLink> link, std::string welcome);
    /// A record for the preview held here, answered here.
    [[nodiscard]] std::string answerHere(std::string_view line);
    /// Where this author looks in `scene`, as a record or a reply says it,
    /// handed the preview where it shows that scene.
    void looked(const document::Value& said, std::string_view scene);

    std::unique_ptr<HostLink> link_;
    std::string welcome_;
    std::unique_ptr<Preview> preview_;
    std::map<std::string, authoring::SceneView, std::less<>> views_;
};

/// Whether a reply line is an answer rather than an error.
bool answered(std::string_view reply);

/// `endpoint` (`host:port`) written again from what it was read as, where
/// its host is a loopback literal: 127.0.0.0/8 in four plain decimal parts,
/// or `[::1]`. None for anything else, a name such as `localhost` among
/// them, since a name is resolved and may lead off this machine.
std::optional<std::string> loopbackEndpoint(std::string_view endpoint);

} // namespace rawframe::authoring_session
