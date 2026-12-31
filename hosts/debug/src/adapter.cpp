#include "adapter.h"

#include "rawframe/content/named_path.h"

#include <filesystem>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace rawframe::debug_adapter {

using document::Value;

namespace {

/// A member's text, or empty.
std::string textOf(const Value& object, std::string_view name) {
    const Value* kMember = object.kind() == Value::Kind::Object ? object.find(name) : nullptr;
    return kMember != nullptr && kMember->text() != nullptr ? *kMember->text() : std::string{};
}

/// The one thread a game shows: its tick.
constexpr std::int64_t kGameThread = 1;

} // namespace

Value Adapter::response(const Value& request, bool success, Value body, const std::string& message) {
    Value made = Value::object();
    made.add("seq", Value::integer(++seq_));
    made.add("type", Value::string("response"));
    const Value* kSeq = request.find("seq");
    made.add("request_seq", kSeq != nullptr ? *kSeq : Value::integer(0));
    made.add("success", Value::boolean(success));
    made.add("command", Value::string(textOf(request, "command")));
    if (!message.empty()) {
        made.add("message", Value::string(message));
    }
    if (!body.isNull()) {
        made.add("body", std::move(body));
    }
    return made;
}

Value Adapter::event(std::string name, Value body) {
    Value made = Value::object();
    made.add("seq", Value::integer(++seq_));
    made.add("type", Value::string("event"));
    made.add("event", Value::string(std::move(name)));
    if (!body.isNull()) {
        made.add("body", std::move(body));
    }
    return made;
}

std::optional<Value> Adapter::ask(Value record, std::string& why) {
    if (link_ == nullptr) {
        why = "not attached to a game";
        return std::nullopt;
    }
    record.add("id", Value::integer(++asked_));
    const std::optional<std::string> kReply = link_->ask(document::writeCompact(record));
    if (!kReply.has_value()) {
        // Which way it went, for the editor: a game held by a long step or
        // a native debugger keeps silent, and has not closed.
        why = link_->overran()  ? "the game's tooling endpoint sent a line past 4 MiB"
              : link_->silent() ? "the game's tooling endpoint kept silent"
              : link_->closed() ? "the game's tooling endpoint closed"
                                : "the record could not be sent to the game's tooling endpoint";
        ended_ = why;
        link_.reset();
        done_ = true;
        return std::nullopt;
    }
    auto parsed = document::parse(*kReply);
    const Value* kAnswer = parsed.has_value() ? parsed->find("answer") : nullptr;
    if (kAnswer == nullptr) {
        const Value* kError = parsed.has_value() ? parsed->find("error") : nullptr;
        why = kError != nullptr ? textOf(*kError, "message") : std::string{"the game did not answer"};
        return std::nullopt;
    }
    return *kAnswer;
}

std::optional<Value> Adapter::breakAll(std::string& why) {
    Value record = Value::object();
    record.add("kind", Value::string("debug.break"));
    Value functions = Value::array();
    for (const std::string& kName : functions_) {
        functions.push(Value::string(kName));
    }
    record.add("functions", std::move(functions));
    Value lines = Value::array();
    for (const auto& [kFile, kLines] : lines_) {
        for (const std::int64_t kLine : kLines) {
            Value line = Value::object();
            line.add("file", Value::string(kFile));
            line.add("line", Value::integer(kLine));
            lines.push(std::move(line));
        }
    }
    record.add("lines", std::move(lines));
    return ask(std::move(record), why);
}

std::string Adapter::builtName(const std::string& path) const {
    const std::filesystem::path kPath{path};
    if (!gameDirectory_.empty()) {
        const std::filesystem::path kRelative = kPath.lexically_normal().lexically_relative(gameDirectory_);
        if (!kRelative.empty() && *kRelative.begin() != "..") {
            return kRelative.generic_string();
        }
    }
    return kPath.filename().generic_string();
}

std::optional<std::filesystem::path> Adapter::editorPath(const std::string& built) const {
    // The build reads a game's files under `game/` (world_kest's GameFiles).
    constexpr std::string_view kGameRoot = "game/";
    if (gameDirectory_.empty() || !built.starts_with(kGameRoot)) {
        return std::nullopt;
    }
    const std::string kNamed = built.substr(kGameRoot.size());
    if (!content::fileWithin(gameDirectory_, kNamed)) {
        return std::nullopt;
    }
    // As the editor names it, and not where a link of its own leads.
    return (gameDirectory_ / kNamed).lexically_normal();
}

std::vector<Value> Adapter::handle(const Value& request) {
    std::vector<Value> out;
    const std::string kCommand = textOf(request, "command");
    const Value* kArguments = request.find("arguments");
    const Value kNone = Value::object();
    const Value& arguments = kArguments != nullptr && kArguments->kind() == Value::Kind::Object ? *kArguments : kNone;
    std::string why;
    if (kCommand == "initialize") {
        Value body = Value::object();
        body.add("supportsConfigurationDoneRequest", Value::boolean(true));
        body.add("supportsFunctionBreakpoints", Value::boolean(true));
        out.push_back(response(request, true, std::move(body)));
    } else if (kCommand == "attach") {
        // The game's tooling endpoint, the certificate to trust, and the
        // token: as its settings name them, or as Studio's Play recorded
        // them for the game named.
        authoring_session::AttachRecord record{.endpoint = textOf(arguments, "endpoint"),
                                               .pinFile = textOf(arguments, "pinFile"),
                                               .tokenFile = textOf(arguments, "tokenFile")};
        const std::string kGame = textOf(arguments, "game");
        std::string refusal;
        if (!kGame.empty()) {
            const auto kRecorded = authoring_session::attachIn(authoring_session::playDirectoryOf(kGame), refusal);
            if (kRecorded.has_value()) {
                record = *kRecorded;
            }
            // Where its scripts are, so a line's file is named as the
            // build names it, and a frame's opened where it is.
            std::error_code absolute;
            gameDirectory_ = std::filesystem::absolute(kGame, absolute).lexically_normal().parent_path();
        } else if (record.endpoint.empty() || record.pinFile.empty() || record.tokenFile.empty()) {
            refusal = "attach names the game, or its endpoint, pinFile, and tokenFile";
        }
        // A token goes only to this machine: a configuration a cloned
        // workspace brings could name another's endpoint, and any file as
        // the token, which would leave with the hello.
        const std::optional<std::string> kLoopback =
            refusal.empty() ? authoring_session::loopbackEndpoint(record.endpoint) : std::nullopt;
        if (refusal.empty() && !kLoopback.has_value()) {
            refusal = "the game's endpoint is a loopback address literal, on this machine";
        }
        std::string said;
        if (refusal.empty()) {
            link_ = authoring_session::ToolingLink::open(
                *kLoopback, record.pinFile.c_str(), record.tokenFile.c_str(), said);
            if (link_ == nullptr) {
                refusal = "the game's tooling endpoint could not be reached: " + said;
            } else if (said.find("\"debug\"") == std::string::npos) {
                link_.reset();
                refusal = "the game's tooling endpoint does not grant debug";
            }
        }
        if (!refusal.empty()) {
            out.push_back(response(request, false, {}, refusal));
        } else {
            out.push_back(response(request, true));
            out.push_back(event("initialized", {}));
        }
    } else if (kCommand == "setFunctionBreakpoints") {
        // Each name asked alone, to say which are functions.
        std::vector<std::string> names;
        const Value* kBreakpoints = arguments.find("breakpoints");
        for (const Value& each : kBreakpoints != nullptr && kBreakpoints->kind() == Value::Kind::Array
                                     ? kBreakpoints->items()
                                     : std::span<const Value>{}) {
            names.push_back(textOf(each, "name"));
        }
        Value verified = Value::array();
        bool reached = true;
        for (const std::string& kName : names) {
            Value alone = Value::object();
            alone.add("kind", Value::string("debug.break"));
            alone.add("functions", Value::array({Value::string(kName)}));
            const std::optional<Value> kFound = reached ? ask(std::move(alone), why) : std::nullopt;
            reached = kFound.has_value();
            const Value* kCount = kFound.has_value() ? kFound->find("found") : nullptr;
            Value breakpoint = Value::object();
            const bool kFunction = kCount != nullptr && kCount->integer().value_or(0) > 0;
            breakpoint.add("verified", Value::boolean(kFunction));
            if (!kFunction) {
                breakpoint.add("message", Value::string(reached ? "no function of the game is named so" : why));
            }
            verified.push(std::move(breakpoint));
        }
        // Then all of them, with every source's lines.
        functions_ = names;
        if (reached && !breakAll(why).has_value()) {
            reached = false;
        }
        Value body = Value::object();
        body.add("breakpoints", std::move(verified));
        out.push_back(response(request, reached, std::move(body), reached ? std::string{} : why));
    } else if (kCommand == "setBreakpoints") {
        // A source's lines, in place of those it had; every
        // breakpoint written again, and each of this source's verified
        // where code comes from its line.
        const Value* kSource = arguments.find("source");
        const std::string kFile = builtName(kSource != nullptr ? textOf(*kSource, "path") : std::string{});
        const Value* kBreakpoints = arguments.find("breakpoints");
        std::vector<std::int64_t> asked;
        for (const Value& each : kBreakpoints != nullptr && kBreakpoints->kind() == Value::Kind::Array
                                     ? kBreakpoints->items()
                                     : std::span<const Value>{}) {
            const Value* kLine = each.kind() == Value::Kind::Object ? each.find("line") : nullptr;
            asked.push_back(kLine != nullptr ? kLine->integer().value_or(0) : 0);
        }
        if (asked.empty()) {
            lines_.erase(kFile);
        } else {
            lines_[kFile] = asked;
        }
        // Where this source's lines are among all the game is sent.
        std::size_t first = 0;
        for (const auto& [kOther, kLines] : lines_) {
            if (kOther == kFile) {
                break;
            }
            first += kLines.size();
        }
        const std::optional<Value> kBroken = kFile.empty() ? std::nullopt : breakAll(why);
        const Value* kPlaced = kBroken.has_value() ? kBroken->find("lines") : nullptr;
        Value verified = Value::array();
        for (std::size_t each = 0; each < asked.size(); ++each) {
            const bool kVerified = kPlaced != nullptr && kPlaced->kind() == Value::Kind::Array &&
                                   first + each < kPlaced->items().size() &&
                                   kPlaced->items()[first + each].truth().value_or(false);
            Value breakpoint = Value::object();
            breakpoint.add("verified", Value::boolean(kVerified));
            breakpoint.add("line", Value::integer(asked[each]));
            if (!kVerified) {
                breakpoint.add("message",
                               Value::string(kBroken.has_value() ? "no code of the game comes from this line" : why));
            }
            verified.push(std::move(breakpoint));
        }
        Value body = Value::object();
        body.add("breakpoints", std::move(verified));
        out.push_back(response(request, true, std::move(body)));
    } else if (kCommand == "setExceptionBreakpoints" || kCommand == "configurationDone") {
        out.push_back(response(request, true));
    } else if (kCommand == "threads") {
        Value thread = Value::object();
        thread.add("id", Value::integer(kGameThread));
        thread.add("name", Value::string("game"));
        Value body = Value::object();
        body.add("threads", Value::array({std::move(thread)}));
        out.push_back(response(request, true, std::move(body)));
    } else if (kCommand == "stackTrace") {
        Value status = Value::object();
        status.add("kind", Value::string("debug.status"));
        const std::optional<Value> kStatus = ask(std::move(status), why);
        const Value* kFrames = kStatus.has_value() ? kStatus->find("frames") : nullptr;
        frames_.clear();
        Value stack = Value::array();
        for (const Value& each : kFrames != nullptr && kFrames->kind() == Value::Kind::Array
                                     ? kFrames->items()
                                     : std::span<const Value>{}) {
            frames_.push_back(each);
            Value frame = Value::object();
            frame.add("id", Value::integer(static_cast<std::int64_t>(frames_.size())));
            frame.add("name", Value::string(textOf(each, "function")));
            // Where it stands, its file opened where the game's is.
            const std::string kBuilt = textOf(each, "file");
            const Value* kLine = each.find("line");
            if (!kBuilt.empty()) {
                Value source = Value::object();
                source.add("name", Value::string(std::filesystem::path{kBuilt}.filename().generic_string()));
                if (const std::optional<std::filesystem::path> kPath = editorPath(kBuilt); kPath.has_value()) {
                    source.add("path", Value::string(kPath->string()));
                }
                frame.add("source", std::move(source));
            }
            frame.add("line", Value::integer(kLine != nullptr ? kLine->integer().value_or(0) : 0));
            frame.add("column", Value::integer(kLine != nullptr ? 1 : 0));
            stack.push(std::move(frame));
        }
        Value body = Value::object();
        body.add("totalFrames", Value::integer(static_cast<std::int64_t>(frames_.size())));
        body.add("stackFrames", std::move(stack));
        out.push_back(response(request, kStatus.has_value(), std::move(body), why));
    } else if (kCommand == "scopes") {
        // One scope a frame, its locals, each said as Kest's proof allows.
        const Value* kFrame = arguments.find("frameId");
        const std::int64_t kId = kFrame != nullptr ? kFrame->integer().value_or(0) : 0;
        Value scope = Value::object();
        scope.add("name", Value::string("Locals"));
        scope.add("variablesReference", Value::integer(kId));
        scope.add("expensive", Value::boolean(false));
        Value body = Value::object();
        body.add("scopes", Value::array({std::move(scope)}));
        out.push_back(response(request, kId >= 1 && static_cast<std::size_t>(kId) <= frames_.size(), std::move(body)));
    } else if (kCommand == "variables") {
        const Value* kReference = arguments.find("variablesReference");
        const std::int64_t kId = kReference != nullptr ? kReference->integer().value_or(0) : 0;
        Value variables = Value::array();
        const Value* kLocals = kId >= 1 && static_cast<std::size_t>(kId) <= frames_.size()
                                   ? frames_[static_cast<std::size_t>(kId - 1)].find("locals")
                                   : nullptr;
        for (const Value& each : kLocals != nullptr && kLocals->kind() == Value::Kind::Array
                                     ? kLocals->items()
                                     : std::span<const Value>{}) {
            Value variable = Value::object();
            variable.add("name", Value::string(textOf(each, "name")));
            variable.add("value", Value::string(textOf(each, "value")));
            variable.add("variablesReference", Value::integer(0));
            variables.push(std::move(variable));
        }
        Value body = Value::object();
        body.add("variables", std::move(variables));
        out.push_back(response(request, true, std::move(body)));
    } else if (kCommand == "continue") {
        Value carry = Value::object();
        carry.add("kind", Value::string("debug.continue"));
        const bool kCarried = ask(std::move(carry), why).has_value();
        told_ = false;
        frames_.clear();
        Value body = Value::object();
        body.add("allThreadsContinued", Value::boolean(true));
        out.push_back(response(request, kCarried, std::move(body), kCarried ? std::string{} : why));
    } else if (kCommand == "disconnect") {
        // The game is left as it was before: no breakpoints, and running.
        if (link_ != nullptr) {
            Value none = Value::object();
            none.add("kind", Value::string("debug.break"));
            none.add("functions", Value::array());
            none.add("lines", Value::array());
            static_cast<void>(ask(std::move(none), why));
            Value carry = Value::object();
            carry.add("kind", Value::string("debug.continue"));
            static_cast<void>(ask(std::move(carry), why));
        }
        link_.reset();
        done_ = true;
        out.push_back(response(request, true));
    } else if (kCommand == "next" || kCommand == "stepIn" || kCommand == "stepOut") {
        // A line on, the game stopping there.
        Value step = Value::object();
        step.add("kind", Value::string("debug.step"));
        step.add("how", Value::string(kCommand == "next" ? "over" : kCommand == "stepIn" ? "into" : "out"));
        const bool kStepped = ask(std::move(step), why).has_value();
        stepped_ = kStepped;
        told_ = false;
        frames_.clear();
        out.push_back(response(request, kStepped, {}, kStepped ? std::string{} : why));
    } else if (kCommand == "pause") {
        out.push_back(response(request, false, {}, "a game stops at its breakpoints; pausing it is not offered"));
    } else {
        out.push_back(response(request, false, {}, "this adapter does not answer " + kCommand));
    }
    return out;
}

void Adapter::terminate(std::vector<Value>& out) {
    if (terminated_) {
        return;
    }
    terminated_ = true;
    // Why the game went, which a poll that found it gone tells no request.
    if (!ended_.empty()) {
        Value body = Value::object();
        body.add("category", Value::string("important"));
        body.add("output", Value::string(ended_ + "\n"));
        out.push_back(event("output", std::move(body)));
    }
    out.push_back(event("terminated", {}));
}

std::vector<Value> Adapter::poll() {
    std::vector<Value> out;
    if (link_ == nullptr) {
        if (done_) {
            terminate(out);
        }
        return out;
    }
    std::string why;
    Value status = Value::object();
    status.add("kind", Value::string("debug.status"));
    const std::optional<Value> kStatus = ask(std::move(status), why);
    if (!kStatus.has_value()) {
        if (link_ == nullptr) {
            terminate(out);
        }
        return out;
    }
    const Value* kStopped = kStatus->find("stopped");
    const bool kIsStopped = kStopped != nullptr && kStopped->truth().value_or(false);
    if (kIsStopped && !told_) {
        told_ = true;
        Value body = Value::object();
        body.add("reason", Value::string(stepped_ ? "step" : "breakpoint"));
        stepped_ = false;
        body.add("threadId", Value::integer(kGameThread));
        body.add("allThreadsStopped", Value::boolean(true));
        out.push_back(event("stopped", std::move(body)));
    } else if (!kIsStopped) {
        told_ = false;
    }
    return out;
}

} // namespace rawframe::debug_adapter
