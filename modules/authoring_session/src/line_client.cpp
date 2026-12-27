#include "line_client.h"

#include "rawframe/authoring_session/link.h"
#include "rawframe/document/json.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace rawframe::authoring_session {

namespace {

/// How long a reply may take before the client gives up on the endpoint.
constexpr auto kReplyWithin = std::chrono::seconds(10);

/// How long an endpoint that has received the last record may take to answer it.
constexpr auto kEndReadWithin = std::chrono::milliseconds(500);

/// A pin or token file's bytes at most, as the endpoint's token file.
constexpr std::size_t kMaximumLineFile = 4096;

/// Whether a line is a reply, of either protocol, rather than something
/// said unasked.
bool replies(const document::Value& line) {
    const document::Value* kKind = line.find("kind");
    return kKind != nullptr && kKind->kind() == document::Value::Kind::String &&
           (*kKind->text() == "authoring.reply" || *kKind->text() == "tooling.reply");
}

} // namespace

std::optional<std::string> firstLine(const char* path) {
    std::error_code failed;
    if (!std::filesystem::is_regular_file(path, failed) ||
        std::filesystem::file_size(path, failed) > kMaximumLineFile || failed) {
        return std::nullopt;
    }
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    std::string text(kMaximumLineFile, '\0');
    file.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(file.gcount()));
    text.resize(std::min(text.find('\n'), text.size()));
    if (!text.empty() && text.back() == '\r') {
        text.pop_back();
    }
    return text;
}

bool LineClient::connected(std::string_view endpoint) {
    auto connection = provider_.connect(network::Endpoint{std::string{endpoint}});
    if (!connection.has_value()) {
        return false;
    }
    connection_ = *connection;
    const auto kUntil = std::chrono::steady_clock::now() + kReplyWithin;
    while (std::chrono::steady_clock::now() < kUntil && !closed_) {
        pump();
        if (ready_) {
            auto stream = provider_.openStream(connection_, false);
            if (!stream.has_value()) {
                return false;
            }
            stream_ = *stream;
            return true;
        }
        sleeper_.sleep(execution::MonotonicDuration::fromMilliseconds(1));
    }
    return false;
}

std::string LineClient::numbered(const document::Value& record, std::int64_t id) {
    document::Value made = document::Value::object();
    for (const std::string& kName : record.names()) {
        if (kName != "id") {
            made.add(kName, *record.find(kName));
        }
    }
    made.add("id", document::Value::integer(id));
    return document::writeCompact(made) + "\n";
}

std::string LineClient::renumbered(const document::Value& line, const document::Value& id) {
    document::Value made = document::Value::object();
    for (const std::string& kName : line.names()) {
        made.add(kName, kName == "id" ? id : *line.find(kName));
    }
    return document::writeCompact(made);
}

std::optional<std::string> LineClient::ask(std::string_view record) {
    return ask(record, std::chrono::duration_cast<std::chrono::milliseconds>(kReplyWithin), true);
}

std::optional<std::string> LineClient::ask(std::string_view record, std::chrono::milliseconds within) {
    return ask(record, within, false);
}

std::optional<std::string>
LineClient::ask(std::string_view record, std::chrono::milliseconds within, bool whileItMoves) {
    // Each question numbered afresh, and only the reply with its number
    // taken: one that came after its asker stopped waiting is left behind,
    // not read as the next question's answer.
    const auto kParsed = document::parse(record);
    const bool kNumbered = kParsed.has_value() && kParsed->kind() == document::Value::Kind::Object;
    const std::int64_t kId = ++asked_;
    const std::string kLine = kNumbered ? numbered(*kParsed, kId) : std::string{record} + "\n";
    if (kLine.size() > maximumLine_) {
        // Longer than the endpoint takes: it never leaves.
        silent_ = quiet_;
        return std::nullopt;
    }
    // Where the connection is going, its close, reported once MsQuic is done with
    // it, says how: closed, or silent by the idle timeout. It is waited for within
    // the reply's own wait, never longer.
    auto until = std::chrono::steady_clock::now() + within;
    outbox_.push(kLine);
    while (std::chrono::steady_clock::now() < until) {
        const std::size_t kWaited = outbox_.bytes();
        const std::size_t kCame = open_;
        pump();
        if (whileItMoves && (outbox_.bytes() < kWaited || open_ > kCame)) {
            until = std::chrono::steady_clock::now() + within;
        }
        if (auto reply = take(kNumbered ? std::optional{kId} : std::nullopt); reply.has_value()) {
            silent_ = false;
            if (!kNumbered) {
                return reply;
            }
            // Answered under the caller's own id, where its record had
            // one, in its place.
            const document::Value* kAsked = kParsed->find("id");
            return renumbered(*document::parse(*reply), kAsked != nullptr ? *kAsked : document::Value{});
        }
        if (closed_) {
            silent_ = quiet_;
            return std::nullopt;
        }
        sleeper_.sleep(execution::MonotonicDuration::fromMilliseconds(1));
    }
    silent_ = !closed_ || quiet_;
    return std::nullopt;
}

bool LineClient::tell(std::string_view record, std::chrono::milliseconds within) {
    const auto kParsed = document::parse(record);
    if (!kParsed.has_value() || kParsed->kind() != document::Value::Kind::Object) {
        return false;
    }
    const std::string kLine = numbered(*kParsed, ++asked_);
    if (kLine.size() > maximumLine_) {
        return false;
    }
    outbox_.push(kLine);
    const auto kUntil = std::chrono::steady_clock::now() + within;
    while (std::chrono::steady_clock::now() < kUntil) {
        pump();
        if (closed_) {
            return false;
        }
        if (outbox_.bytes() == 0 && provider_.pendingBytes(connection_, stream_) == 0) {
            silent_ = false;
            return true;
        }
        sleeper_.sleep(execution::MonotonicDuration::fromMilliseconds(1));
    }
    silent_ = true;
    return false;
}

void LineClient::end(std::string_view record, std::chrono::milliseconds within) {
    if (tell(record, within)) {
        const auto kUntil = std::chrono::steady_clock::now() + kEndReadWithin;
        while (!take(asked_).has_value() && !closed_ && std::chrono::steady_clock::now() < kUntil) {
            sleeper_.sleep(execution::MonotonicDuration::fromMilliseconds(1));
            pump();
        }
    }
    close();
}

bool LineClient::send(std::string_view record) {
    const auto kParsed = document::parse(record);
    if (!kParsed.has_value() || kParsed->kind() != document::Value::Kind::Object) {
        return false;
    }
    const std::int64_t kId = ++asked_;
    const std::string kLine = numbered(*kParsed, kId);
    if (kLine.size() > maximumLine_) {
        return false;
    }
    outbox_.push(kLine);
    if (!outbox_.flush(provider_, connection_, stream_)) {
        return false;
    }
    const document::Value* kAsked = kParsed->find("id");
    waiting_[kId] = kAsked != nullptr ? *kAsked : document::Value{};
    return true;
}

std::optional<std::int64_t> LineClient::sentAs(const document::Value& id) const {
    const std::string kId = document::writeCompact(id);
    for (const auto& [kNumber, kGiven] : waiting_) {
        if (document::writeCompact(kGiven) == kId) {
            return kNumber;
        }
    }
    return std::nullopt;
}

std::vector<std::string> LineClient::heard(std::int64_t withinMilliseconds) {
    const auto kUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(withinMilliseconds);
    for (;;) {
        pump();
        static_cast<void>(take(std::nullopt));
        if (!unasked_.empty() || closed_ || std::chrono::steady_clock::now() >= kUntil) {
            break;
        }
        sleeper_.sleep(execution::MonotonicDuration::fromMilliseconds(1));
    }
    std::vector<std::string> said{std::make_move_iterator(unasked_.begin()), std::make_move_iterator(unasked_.end())};
    unasked_.clear();
    unheardBytes_ = 0;
    return said;
}

std::optional<std::string> LineClient::take(std::optional<std::int64_t> id) {
    for (std::size_t end = received_.find('\n'); end != std::string::npos; end = received_.find('\n')) {
        std::string line = received_.substr(0, end);
        received_.erase(0, end + 1);
        const auto kLine = document::parse(line);
        const document::Value* kAnswers = kLine.has_value() ? kLine->find("id") : nullptr;
        const std::optional<std::int64_t> kNumber = kAnswers != nullptr ? kAnswers->integer() : std::nullopt;
        // What is said of a record sent to be answered later, and its
        // reply, kept under the record's own id.
        if (const auto kWaiting = kNumber.has_value() ? waiting_.find(*kNumber) : waiting_.end();
            kWaiting != waiting_.end()) {
            keep(renumbered(*kLine, kWaiting->second));
            if (replies(*kLine)) {
                waiting_.erase(kWaiting);
            }
            continue;
        }
        if (!kLine.has_value() || !replies(*kLine)) {
            keep(std::move(line));
            continue;
        }
        if (!id.has_value() || (kAnswers != nullptr && kAnswers->integer() == *id)) {
            return line;
        }
    }
    return std::nullopt;
}

void LineClient::keep(std::string line) {
    unheardBytes_ += line.size() + kUnheardLineCost;
    unasked_.push_back(std::move(line));
    while (unheardBytes_ > kMostUnheardBytes) {
        unheardBytes_ -= unasked_.front().size() + kUnheardLineCost;
        unasked_.pop_front();
    }
}

void LineClient::pump() {
    if (outbox_.bytes() > 0) {
        // One that takes no more has its close among the events.
        static_cast<void>(outbox_.flush(provider_, connection_, stream_));
    }
    events_.clear();
    provider_.poll(events_, 64);
    for (const network::Event& event : events_) {
        if (event.kind == network::EventKind::Connected) {
            ready_ = true;
        } else if (event.kind == network::EventKind::StreamBytes && !overran_) {
            const std::string_view kBytes{reinterpret_cast<const char*>(event.bytes.data()), event.bytes.size()};
            const std::size_t kBase = received_.size();
            received_.append(kBytes);
            // Every line the bytes end or go on, measured: the first adds to
            // the one still coming, and each after a newline starts afresh.
            // A line past the most the endpoint sends at once is no record
            // of its protocol: the link ends rather than hold it, keeping
            // the whole lines before it.
            std::size_t lineStart = kBase - open_;
            for (std::size_t at = 0;;) {
                const std::size_t kNewline = kBytes.find('\n', at);
                open_ += (kNewline == std::string_view::npos ? kBytes.size() : kNewline) - at;
                if (open_ > maximumLine_) {
                    overran_ = true;
                    closed_ = true;
                    received_.resize(lineStart);
                    open_ = 0;
                    provider_.close(connection_);
                    break;
                }
                if (kNewline == std::string_view::npos) {
                    break;
                }
                at = kNewline + 1;
                open_ = 0;
                lineStart = kBase + at;
            }
        } else if (event.kind == network::EventKind::Closed) {
            closed_ = true;
            // Ended by the idle timeout: the endpoint said nothing, which
            // is silence whichever ran out first, that or a reply's wait.
            quiet_ = event.reason == network::CloseReason::Silent;
        }
    }
}

} // namespace rawframe::authoring_session
