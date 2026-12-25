#pragma once
// MEASURING, never committed to a pull request: how long each marked part of a Host iteration takes.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace rawframe::base {
struct Marks {
    std::map<std::string, double> now;
    std::map<std::string, std::vector<float>> kept;
    int frames = 0;
    const char* into = std::getenv("RF_PHASES");
    void next() {
        if (into == nullptr) {
            return;
        }
        // Every turn slower than 14 ms, whole: when, how long, and what took more than half a millisecond of it.
        static std::FILE* slow = std::fopen((std::string{into} + ".slow").c_str(), "w");
        static const auto kBegan = std::chrono::steady_clock::now();
        static auto turnBefore = kBegan;
        const auto kNow = std::chrono::steady_clock::now();
        const double kTurn = std::chrono::duration<double, std::milli>(kNow - turnBefore).count();
        turnBefore = kNow;
        if (slow != nullptr && kTurn > 14) {
            std::fprintf(slow,
                         "turn %d at %.3f s: %.1f ms\n",
                         frames,
                         std::chrono::duration<double>(kNow - kBegan).count(),
                         kTurn);
            for (const auto& [name, time] : now) {
                if (time > 0.5) {
                    std::fprintf(slow, "    %-66s %.2f\n", name.c_str(), time);
                }
            }
            std::fflush(slow);
        }
        for (auto& [name, time] : now) {
            kept[name].push_back(static_cast<float>(time));
            time = 0;
        }
        if (++frames % 200 != 0) {
            return;
        }
        if (std::FILE* file = std::fopen(into, "w"); file != nullptr) {
            for (const auto& [name, times] : kept) {
                std::vector<float> last(times.end() - std::min<std::ptrdiff_t>(400, std::ssize(times)), times.end());
                double sum = 0;
                for (const float each : last) {
                    sum += each;
                }
                std::ranges::sort(last);
                std::fprintf(file,
                             "%-70s mean %.3f median %.3f p99 %.3f\n",
                             name.c_str(),
                             sum / static_cast<double>(last.size()),
                             last[last.size() / 2],
                             last[last.size() * 99 / 100]);
            }
            std::fclose(file);
        }
    }
};
inline Marks marks;
struct Mark {
    std::string name;
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    explicit Mark(std::string named) : name(std::move(named)) {
    }
    Mark(const Mark&) = delete;
    Mark& operator=(const Mark&) = delete;
    ~Mark() {
        if (marks.into != nullptr) {
            marks.now[name] +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        }
    }
};
/// Called after each part of one long function: what it took since the call before.
struct Laps {
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    void operator()(const char* name) {
        const auto kNow = std::chrono::steady_clock::now();
        if (marks.into != nullptr) {
            marks.now[name] += std::chrono::duration<double, std::milli>(kNow - from).count();
        }
        from = std::chrono::steady_clock::now();
    }
};
} // namespace rawframe::base
