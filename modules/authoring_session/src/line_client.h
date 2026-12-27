#pragma once

// One QUIC connection carrying records a line each, on one stream the
// client opens: the client side shared by a link to a
// running Runtime's tooling endpoint and one to a shared session's host.

#include "outbox.h"
#include "rawframe/document/json.h"
#include "rawframe/execution/time.h"
#include "rawframe/network/provider.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::authoring_session {

/// The first line of a regular file of at most 4 KiB; none for anything
/// else, so a device or a large file is never read.
[[nodiscard]] std::optional<std::string> firstLine(const char* path);

class LineClient {
public:
    /// Over `provider`, taking and sending lines of at most `maximumLine` bytes
    /// before their newline: the longest record of the endpoint's protocol.
    LineClient(network::Provider& provider, std::size_t maximumLine) : provider_(provider), maximumLine_(maximumLine) {
    }

    /// Waits until the connection is ready to carry records.
    [[nodiscard]] bool connected(std::string_view endpoint);

    /// Sends one record and waits for its reply line; none when the
    /// endpoint closed or kept silent, which it does not while a long line is on
    /// its way either way. A line that is no reply, which the
    /// endpoint said unasked meanwhile, is kept for `heard`.
    [[nodiscard]] std::optional<std::string> ask(std::string_view record);
    /// The same, waiting at most `within` for the reply: a last record to an
    /// endpoint that may have gone.
    [[nodiscard]] std::optional<std::string> ask(std::string_view record, std::chrono::milliseconds within);

    /// Sends one last record and waits, at most `within`, only until the
    /// endpoint has received it, not for its reply: whether it was
    /// received. Its connection acknowledges what arrives whatever its
    /// program is doing, so a busy program holds no one up. Received is not
    /// read: the machine there holds the bytes, and a close that follows at
    /// once can reach the program before them.
    [[nodiscard]] bool tell(std::string_view record, std::chrono::milliseconds within);

    /// Tells the endpoint `record`, the last there is, as `tell` does, and closes
    /// the connection once the endpoint has answered it, which says that it read
    /// all before it too. A program too busy to answer within half a second is
    /// waited for no longer.
    void end(std::string_view record, std::chrono::milliseconds within);

    /// Sends one record answered later, its reply and what is said of it
    /// meanwhile (a cook's progress) kept for `heard` under the record's own
    /// id. Whether it is on its way.
    [[nodiscard]] bool send(std::string_view record);
    /// The number a record sent with `send` went out under, by the id it
    /// was given; none for one not waiting for its reply.
    [[nodiscard]] std::optional<std::int64_t> sentAs(const document::Value& id) const;

    /// What the endpoint said unasked, waiting up to `withinMilliseconds`
    /// for the first where none was kept.
    [[nodiscard]] std::vector<std::string> heard(std::int64_t withinMilliseconds);

    [[nodiscard]] bool closed() const noexcept {
        return closed_;
    }
    /// Whether the endpoint sent a line past `maximumLine`, and this side
    /// closed the connection rather than hold it.
    [[nodiscard]] bool overran() const noexcept {
        return overran_;
    }
    /// Whether the last question waited out its bound unanswered, or the
    /// connection ended for want of anything from the endpoint while it
    /// waited: an endpoint stopped by its system, which a last record need
    /// not wait for again.
    [[nodiscard]] bool silent() const noexcept {
        return silent_;
    }

    void close() noexcept {
        provider_.close(connection_);
    }

private:
    void pump();
    [[nodiscard]] std::optional<std::string>
    ask(std::string_view record, std::chrono::milliseconds within, bool whileItMoves);
    /// `record` numbered `id` in place of its own, as a line.
    static std::string numbered(const document::Value& record, std::int64_t id);
    /// `line` with `id` its id in place of the number it came under.
    static std::string renumbered(const document::Value& line, const document::Value& id);
    /// The whole lines received, each taken: a reply returned where it is
    /// the one numbered `id`, every other line that is no reply kept.
    std::optional<std::string> take(std::optional<std::int64_t> id);
    /// Keeps a line said unasked, letting the oldest go past
    /// `kMostUnheardBytes`.
    void keep(std::string line);

    network::Provider& provider_;
    /// What a wait for the endpoint sleeps on between looks: a plain
    /// sleep of 1 ms takes 15.6 on Windows, on every question asked.
    execution::Sleeper sleeper_;
    network::ConnectionId connection_;
    network::StreamId stream_;
    std::vector<network::Event> events_;
    std::string received_;
    Outbox outbox_;
    /// The bytes of `received_` after its last newline: the line still
    /// coming.
    std::size_t open_ = 0;
    std::size_t maximumLine_;
    bool overran_ = false;
    /// At most `kMostUnheardBytes`, counted in `unheardBytes_`, the
    /// oldest let go first.
    std::deque<std::string> unasked_;
    std::size_t unheardBytes_ = 0;
    /// Records sent with `send` whose reply has not come, by the number
    /// each went out under: the id each was given.
    std::map<std::int64_t, document::Value> waiting_;
    bool ready_ = false;
    bool closed_ = false;
    bool silent_ = false;
    /// Whether the connection ended at the idle timeout.
    bool quiet_ = false;
    /// The questions asked, each one's number.
    std::int64_t asked_ = 0;
};

} // namespace rawframe::authoring_session
