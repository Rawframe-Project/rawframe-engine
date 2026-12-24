#include "cooking.h"

#include "rawframe/authoring/errors.h"
#include "rawframe/authoring/session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>
#include <utility>

namespace rawframe::authoring_session {

namespace {

using document::Value;

result::Error failure(authoring::AuthoringError error, result::ErrorClass kind, std::string_view why) {
    return result::fail(kind, authoring::kAuthoringDomain, code(error), why).error();
}

/// The counts a line of the tool's begins with after `prefix`: `<prefix>X,
/// reused Y`.
bool counted(std::string_view line, std::string_view prefix, unsigned long long& cooked, unsigned long long& reused) {
    return line.starts_with(prefix) &&
           std::sscanf(std::string{line.substr(prefix.size())}.c_str(), "%llu, reused %llu", &cooked, &reused) == 2;
}

/// A progress record from `cooking <n>/<count> <source>`, or none.
std::optional<std::string> progressOf(const Value& id, std::string_view line) {
    constexpr std::string_view kCooking = "cooking ";
    unsigned long long step = 0;
    unsigned long long steps = 0;
    int consumed = 0;
    if (!line.starts_with(kCooking) ||
        std::sscanf(std::string{line.substr(kCooking.size())}.c_str(), "%llu/%llu %n", &step, &steps, &consumed) != 2 ||
        consumed == 0) {
        return std::nullopt;
    }
    Value made = Value::object();
    made.add("kind", Value::string("authoring.progress"));
    made.add("id", id);
    made.add("step", Value::integer(static_cast<std::int64_t>(step)));
    made.add("steps", Value::integer(static_cast<std::int64_t>(steps)));
    made.add("source", Value::string(std::string{line.substr(kCooking.size() + static_cast<std::size_t>(consumed))}));
    return document::writeCompact(made) + "\n";
}

} // namespace

Cooking::Cooking(std::filesystem::path program) : program_(std::move(program)) {
}

Cooking::~Cooking() {
    if (child_.has_value()) {
        child_->kill();
    }
}

std::optional<std::filesystem::path> Cooking::writing() const {
    if (!child_.has_value()) {
        return std::nullopt;
    }
    std::error_code error;
    return std::filesystem::weakly_canonical(output_, error);
}

result::Status Cooking::start(const document::Value& id,
                              const std::filesystem::path& sources,
                              const std::filesystem::path& output,
                              const std::optional<std::filesystem::path>& cache) {
    if (program_.empty()) {
        return std::unexpected{failure(authoring::AuthoringError::UnsupportedOperation,
                                       result::ErrorClass::FailedPrecondition,
                                       "this session has no cook tool")};
    }
    if (child_.has_value()) {
        return std::unexpected{failure(authoring::AuthoringError::LimitExceeded,
                                       result::ErrorClass::ResourceExhausted,
                                       "a session cooks one game at a time")
                                   .withContext("operations", std::to_string(kMaximumSessionOperations))};
    }
    // Never into the sources, which the tool refuses too: checked before
    // anything is made there.
    std::error_code error;
    const std::filesystem::path kSources = std::filesystem::weakly_canonical(sources, error);
    const std::filesystem::path kOutput = std::filesystem::weakly_canonical(output, error);
    const auto [kEnd, kAt] = std::ranges::mismatch(kSources, kOutput);
    if (error || kEnd == kSources.end()) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::InvalidArgument,
                                       "a game is cooked outside its own directory")
                                   .withContext("output", output.string())};
    }
    // What the tool says goes beside what it makes: the last cook's account
    // of itself, next to its receipt.
    std::filesystem::create_directories(output, error);
    if (error || !std::filesystem::is_directory(output, error)) {
        return std::unexpected{failure(authoring::AuthoringError::ValidationFailed,
                                       result::ErrorClass::InvalidArgument,
                                       "the cook's output cannot be made")
                                   .withContext("output", output.string())};
    }
    // For playing and looking at; an export cooks for itself, twice.
    std::vector<std::string> arguments = {"--once", sources.string(), output.string()};
    if (cache.has_value()) {
        arguments.push_back(cache->string());
    }
    log_ = output / "cook.log";
    auto child = process::Child::start(
        {.program = program_, .arguments = std::move(arguments), .output = log_, .stopsWithThis = true});
    if (!child.has_value()) {
        return std::unexpected{failure(authoring::AuthoringError::Internal,
                                       result::ErrorClass::Unavailable,
                                       "the cook tool cannot be started")
                                   .withContext("program", program_.string())};
    }
    child_ = std::move(*child);
    id_ = id;
    output_ = output;
    read_ = 0;
    partial_.clear();
    stopping_.clear();
    firstFailure_.clear();
    failures_ = 0;
    cooked_ = 0;
    reused_ = 0;
    accounted_ = false;
    return {};
}

bool Cooking::cancel(const document::Value& id) {
    if (!child_.has_value() || document::writeCompact(id) != document::writeCompact(id_)) {
        return false;
    }
    if (stopping_.empty()) {
        stopping_ = "requested";
        static_cast<void>(child_->requestStop());
    }
    return true;
}

std::vector<std::string> Cooking::poll(bool& failed) {
    failed = false;
    std::vector<std::string> said;
    if (!child_.has_value()) {
        return said;
    }
    // Whether it has ended asked first, so what is read after is all it
    // said.
    const std::optional<int> kExit = child_->exited();
    std::string text;
    if (std::FILE* file = std::fopen(log_.string().c_str(), "rb")) {
        if (std::fseek(file, static_cast<long>(read_), SEEK_SET) == 0) {
            char buffer[4096];
            std::size_t got = 0;
            while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
                text.append(buffer, got);
            }
        }
        std::fclose(file);
    }
    read_ += text.size();
    partial_ += text;
    std::vector<std::string> lines;
    for (std::size_t at = partial_.find('\n'); at != std::string::npos; at = partial_.find('\n')) {
        // A line without its end: on Windows the tool's text output ends
        // each in a carriage return too, which named no source.
        lines.push_back(partial_.substr(0, at > 0 && partial_[at - 1] == '\r' ? at - 1 : at));
        partial_.erase(0, at + 1);
    }
    for (const std::string& kLine : lines) {
        if (std::optional<std::string> progress = progressOf(id_, kLine)) {
            // The source it reached, as `cooking <n>/<count> <source>` names
            // it.
            const std::size_t kSpace = kLine.find(' ', std::string_view{"cooking "}.size());
            if (kSpace != std::string::npos) {
                sources_[kLine.substr(kSpace + 1)] = SourceCooked{};
            }
            said.push_back(std::move(*progress));
        } else if (constexpr std::string_view kTool = "rawframe-cook: "; kLine.starts_with(kTool)) {
            // The first by its source's name: the tool tells them as they
            // come, which changes from cook to cook.
            const std::string kFailure = kLine.substr(kTool.size());
            firstFailure_ = failures_++ == 0 ? kFailure : std::min(firstFailure_, kFailure);
            // `rawframe-cook: <source>: <why>`: that source failed.
            const std::string_view kSaid = std::string_view{kLine}.substr(kTool.size());
            const std::size_t kColon = kSaid.find(": ");
            if (kColon != std::string_view::npos) {
                if (const auto kSource = sources_.find(kSaid.substr(0, kColon)); kSource != sources_.end()) {
                    kSource->second = SourceCooked{.state = SourceCooked::State::Failed,
                                                   .problem = std::string{kSaid.substr(kColon + 2)}};
                }
            }
        } else if (counted(kLine, "cooked ", cooked_, reused_)) {
            accounted_ = true;
        }
    }
    if (!kExit.has_value()) {
        return said;
    }
    // Its last words read; it has ended. Whatever it reached and did not
    // fail on cooked, unless it was stopped.
    child_.reset();
    const bool kStopped = !stopping_.empty() && *kExit != 0;
    for (auto at = sources_.begin(); at != sources_.end();) {
        if (at->second.state == SourceCooked::State::Cooking && kStopped) {
            at = sources_.erase(at);
            continue;
        }
        // 0: all cooked; 1: those it named failed. Past those, the tool
        // ended without its account, which says nothing of a source.
        if (at->second.state == SourceCooked::State::Cooking) {
            at->second = *kExit == 0 || *kExit == 1
                             ? SourceCooked{.state = SourceCooked::State::Cooked}
                             : SourceCooked{.state = SourceCooked::State::Failed,
                                            .problem = "the cook tool ended without its account"};
        }
        ++at;
    }
    if (!stopping_.empty() && *kExit != 0) {
        said.push_back(authoring::writeCancelled(id_, stopping_));
        return said;
    }
    if (*kExit == 0 && accounted_) {
        lastCooked_ = output_;
        std::error_code error;
        if (std::filesystem::path wrote = std::filesystem::weakly_canonical(output_, error);
            !error && std::ranges::find(wrote_, wrote) == wrote_.end()) {
            wrote_.push_back(std::move(wrote));
        }
        Value made = Value::object();
        made.add("kind", Value::string("authoring.cooked"));
        made.add("cooked", Value::integer(static_cast<std::int64_t>(cooked_)));
        made.add("reused", Value::integer(static_cast<std::int64_t>(reused_)));
        said.push_back(authoring::writeReply(id_, std::move(made)));
        return said;
    }
    failed = true;
    // 1: sources that did not cook; 2: a request the tool refused.
    const bool kRefused = *kExit == 1 || *kExit == 2;
    result::Error error =
        kRefused ? failure(authoring::AuthoringError::ValidationFailed,
                           result::ErrorClass::InvalidArgument,
                           *kExit == 1 ? "the game's sources did not cook" : "the cook tool refused the request")
                 : failure(authoring::AuthoringError::Internal,
                           result::ErrorClass::Internal,
                           "the cook tool ended without its account");
    error = std::move(error).withContext("exit", std::to_string(*kExit));
    if (failures_ > 0) {
        error = std::move(error).withContext("failures", std::to_string(failures_)).withContext("first", firstFailure_);
    }
    said.push_back(authoring::writeRefusal(id_, error));
    return said;
}

std::vector<std::string> Cooking::end() {
    if (!child_.has_value()) {
        return {};
    }
    stopping_ = "ended";
    static_cast<void>(child_->requestStop());
    // A source cooks in well under this; past it, it is killed.
    constexpr auto kWaited = std::chrono::seconds{10};
    const auto kUntil = std::chrono::steady_clock::now() + kWaited;
    while (child_->exited() == std::nullopt && std::chrono::steady_clock::now() < kUntil) {
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    child_->kill();
    bool failed = false;
    return poll(failed);
}

} // namespace rawframe::authoring_session
