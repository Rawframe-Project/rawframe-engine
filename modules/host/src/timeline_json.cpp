#include "timeline_json.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rawframe::host {

namespace {

using execution::MonotonicInstant;
using execution::SpanKind;
using execution::Timeline;
using execution::TimelineSpan;

/// `text` within a JSON string. All past ASCII and all that does not print goes
/// out as its bytes' numbers: a name may come from a game or a mod, and a
/// stranger's program reads the file.
std::string escaped(std::string_view text) {
    std::string made;
    for (const char kEach : text) {
        const auto kByte = static_cast<unsigned char>(kEach);
        if (kEach == '"' || kEach == '\\') {
            made += '\\';
            made += kEach;
        } else if (kByte < 0x20 || kByte >= 0x7F) {
            std::format_to(std::back_inserter(made), "\\u{:04x}", kByte);
        } else {
            made += kEach;
        }
    }
    return made;
}

/// Leaves of `threads` the `kMostSpansWritten` spans that ended last.
void keepNewest(std::vector<Timeline::ThreadSpans>& threads) {
    std::vector<std::int64_t> ends;
    for (const Timeline::ThreadSpans& kThread : threads) {
        for (const TimelineSpan& kSpan : kThread.spans) {
            ends.push_back(kSpan.ended.nanoseconds);
        }
    }
    if (ends.size() <= kMostSpansWritten) {
        return;
    }
    const auto kFirst = ends.end() - static_cast<std::ptrdiff_t>(kMostSpansWritten);
    std::ranges::nth_element(ends, kFirst);
    const std::int64_t kSince = *kFirst;
    for (Timeline::ThreadSpans& thread : threads) {
        std::erase_if(thread.spans, [kSince](const TimelineSpan& span) {
            return span.ended.nanoseconds < kSince;
        });
    }
}

class Writer {
public:
    explicit Writer(MonotonicInstant first) : first_(first) {
    }

    template <typename... Values> void event(std::format_string<Values...> form, Values&&... values) {
        text_ += text_.empty() ? "[\n" : ",\n";
        std::format_to(std::back_inserter(text_), form, std::forward<Values>(values)...);
    }
    /// Microseconds since the first span, to the nanosecond.
    [[nodiscard]] std::string at(MonotonicInstant instant) const {
        return micros((instant - first_).nanoseconds);
    }
    [[nodiscard]] static std::string micros(std::int64_t nanoseconds) {
        return std::format("{}.{:03}", nanoseconds / 1000, nanoseconds % 1000);
    }
    [[nodiscard]] std::string take() {
        return (text_.empty() ? std::string{"["} : std::move(text_)) + "\n]\n";
    }

private:
    MonotonicInstant first_;
    std::string text_;
};

} // namespace

TimelineText timelineJson(const Timeline& timeline, execution::MonotonicDuration reach, std::string_view process) {
    std::vector<Timeline::ThreadSpans> threads = timeline.read(reach);
    keepNewest(threads);
    MonotonicInstant first{INT64_MAX};
    MonotonicInstant last{};
    // An arrow is drawn from what is there to what is there.
    std::unordered_set<std::uint64_t> asked;
    std::unordered_set<std::uint64_t> done;
    std::unordered_set<std::uint64_t> awaited;
    std::map<std::uint32_t, std::string> names;
    TimelineText made;
    for (const Timeline::ThreadSpans& kThread : threads) {
        for (const TimelineSpan& kSpan : kThread.spans) {
            first = std::min(first, kSpan.began);
            last = std::max(last, kSpan.ended);
            if (kSpan.work != 0) {
                (kSpan.kind == SpanKind::Ask    ? asked
                 : kSpan.kind == SpanKind::Work ? done
                                                : awaited)
                    .insert(kSpan.work);
            }
            if (!names.contains(kSpan.name.index)) {
                names.emplace(kSpan.name.index, escaped(timeline.textOf(kSpan.name)));
            }
        }
        made.spans += kThread.spans.size();
    }
    Writer writer{first};
    writer.event(R"({{"ph":"M","name":"process_name","pid":1,"tid":0,"args":{{"name":"{}"}}}})", escaped(process));
    // Within the span that ends there, not past it.
    const auto kJustBefore = [](const TimelineSpan& span) {
        return std::max(span.began, MonotonicInstant{span.ended.nanoseconds - 1});
    };
    int id = 0;
    for (const Timeline::ThreadSpans& kThread : threads) {
        ++id;
        if (kThread.spans.empty()) {
            continue;
        }
        writer.event(R"({{"ph":"M","name":"thread_name","pid":1,"tid":{},"args":{{"name":"{}"}}}})",
                     id,
                     escaped(kThread.thread));
        for (const TimelineSpan& kSpan : kThread.spans) {
            if (kSpan.kind == SpanKind::Ask) {
                if (done.contains(kSpan.work)) {
                    writer.event(R"({{"ph":"s","name":"asks for","cat":"ask","id":{},"pid":1,"tid":{},"ts":{}}})",
                                 kSpan.work,
                                 id,
                                 writer.at(kSpan.began));
                }
                continue;
            }
            const bool kWaits = kSpan.kind == SpanKind::Wait;
            writer.event(
                R"({{"ph":"X","name":"{}","cat":"{}","pid":1,"tid":{},"ts":{},"dur":{},"args":{{"work":{}}}}})",
                names[kSpan.name.index],
                kWaits ? "wait" : "work",
                id,
                writer.at(kSpan.began),
                Writer::micros((kSpan.ended - kSpan.began).nanoseconds),
                kSpan.work);
            if (kWaits && done.contains(kSpan.work)) {
                writer.event(R"({{"ph":"f","bp":"e","name":"ends","cat":"end","id":{},"pid":1,"tid":{},"ts":{}}})",
                             kSpan.work,
                             id,
                             writer.at(kJustBefore(kSpan)));
            }
            if (!kWaits && asked.contains(kSpan.work)) {
                writer.event(R"({{"ph":"f","bp":"e","name":"asks for","cat":"ask","id":{},"pid":1,"tid":{},"ts":{}}})",
                             kSpan.work,
                             id,
                             writer.at(kSpan.began));
            }
            if (!kWaits && awaited.contains(kSpan.work)) {
                writer.event(R"({{"ph":"s","name":"ends","cat":"end","id":{},"pid":1,"tid":{},"ts":{}}})",
                             kSpan.work,
                             id,
                             writer.at(kJustBefore(kSpan)));
            }
        }
    }
    made.reach = made.spans == 0 ? execution::MonotonicDuration{} : last - first;
    made.json = writer.take();
    return made;
}

} // namespace rawframe::host
