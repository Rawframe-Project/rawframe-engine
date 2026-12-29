#include "timeline_json.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <unordered_map>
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

/// The names of the spans of `threads`, as they are written.
std::map<std::uint32_t, std::string> namesOf(const Timeline& timeline,
                                             const std::vector<Timeline::ThreadSpans>& threads) {
    std::map<std::uint32_t, std::string> names;
    for (const Timeline::ThreadSpans& kThread : threads) {
        for (const TimelineSpan& kSpan : kThread.spans) {
            if (!names.contains(kSpan.name.index)) {
                names.emplace(kSpan.name.index, escaped(timeline.textOf(kSpan.name)));
            }
        }
    }
    return names;
}

/// Leaves of `threads` the spans that ended last, as many as one text holds.
void keepNewest(std::vector<Timeline::ThreadSpans>& threads, const std::map<std::uint32_t, std::string>& names) {
    // About what a span takes beside its name, and its arrows' ends.
    constexpr std::size_t kSpanBytes = 130;
    constexpr std::size_t kArrowBytes = 200;
    std::vector<std::pair<std::int64_t, std::size_t>> ends;
    for (const Timeline::ThreadSpans& kThread : threads) {
        for (const TimelineSpan& kSpan : kThread.spans) {
            ends.emplace_back(kSpan.ended.nanoseconds,
                              kSpanBytes + names.at(kSpan.name.index).size() + (kSpan.work != 0 ? kArrowBytes : 0));
        }
    }
    std::ranges::sort(ends, std::greater{});
    std::size_t bytes = 0;
    std::size_t kept = 0;
    while (kept < std::min(ends.size(), kMostSpansWritten) && bytes + ends[kept].second <= kMostTimelineBytes) {
        bytes += ends[kept++].second;
    }
    if (kept == ends.size()) {
        return;
    }
    const std::int64_t kBefore = ends[kept].first;
    for (Timeline::ThreadSpans& thread : threads) {
        std::erase_if(thread.spans, [kBefore](const TimelineSpan& span) {
            return span.ended.nanoseconds <= kBefore;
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

TimelineText timelineJson(const Timeline& timeline, MonotonicInstant since, std::string_view process) {
    std::vector<Timeline::ThreadSpans> threads = timeline.read(since);
    const std::map<std::uint32_t, std::string> kNames = namesOf(timeline, threads);
    keepNewest(threads, kNames);
    MonotonicInstant first{INT64_MAX};
    MonotonicInstant last{};
    // An arrow is drawn from what is there to what is there.
    std::unordered_set<std::uint64_t> asked;
    std::unordered_set<std::uint64_t> done;
    // When the first wait for each ended.
    std::unordered_map<std::uint64_t, MonotonicInstant> awaited;
    TimelineText made;
    for (const Timeline::ThreadSpans& kThread : threads) {
        for (const TimelineSpan& kSpan : kThread.spans) {
            first = std::min(first, kSpan.began);
            last = std::max(last, kSpan.ended);
            if (kSpan.work == 0) {
                continue;
            }
            if (kSpan.kind == SpanKind::Wait) {
                const auto kFound = awaited.try_emplace(kSpan.work, kSpan.ended).first;
                kFound->second = std::min(kFound->second, kSpan.ended);
            } else {
                (kSpan.kind == SpanKind::Ask ? asked : done).insert(kSpan.work);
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
                kNames.at(kSpan.name.index),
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
            // The arrow never leads back: a job says that it is over a moment
            // before its own span ends.
            if (const auto kWait = awaited.find(kSpan.work); !kWaits && kWait != awaited.end()) {
                const MonotonicInstant kLeaves{
                    std::max(kSpan.began.nanoseconds, std::min(kSpan.ended, kWait->second).nanoseconds - 1)};
                writer.event(R"({{"ph":"s","name":"ends","cat":"end","id":{},"pid":1,"tid":{},"ts":{}}})",
                             kSpan.work,
                             id,
                             writer.at(kLeaves));
            }
        }
    }
    made.reach = made.spans == 0 ? execution::MonotonicDuration{} : last - first;
    made.json = writer.take();
    return made;
}

} // namespace rawframe::host
