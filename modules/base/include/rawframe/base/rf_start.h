#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
namespace rawframe::base {
inline std::chrono::steady_clock::time_point rfBegan = std::chrono::steady_clock::now();
struct RfStart {
    std::string what;
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    explicit RfStart(std::string name) : what(std::move(name)) {
        ++depth();
    }
    RfStart(const RfStart&) = delete;
    static int& depth() {
        thread_local int at = 0;
        return at;
    }
    ~RfStart() {
        static std::FILE* const kFile = [] {
            const char* into = std::getenv("RF_START");
            return into != nullptr ? std::fopen(into, "w") : nullptr;
        }();
        --depth();
        const auto kNow = std::chrono::steady_clock::now();
        const auto kMs = [](auto span) {
            return std::chrono::duration<double, std::milli>(span).count();
        };
        if (kFile != nullptr && kMs(kNow - from) >= 1) {
            std::fprintf(kFile, "%.1f %.1f %d %s\n", kMs(from - rfBegan), kMs(kNow - from), depth(), what.c_str());
            std::fflush(kFile);
        }
    }
};
} // namespace rawframe::base
