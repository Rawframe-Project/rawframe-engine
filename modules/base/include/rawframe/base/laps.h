#pragma once
// For measuring, not for main. RAWFRAME_LAPS names a file: for each 300 pictures, what each
// part took a picture in microseconds and how often it came. One thread alone may use it.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace rawframe::base {
struct Laps {
    struct Part {
        const char* name = nullptr;
        double us = 0;
        double count = 0;
    };
    Part parts[96]{};
    std::size_t used = 0;
    int pictures = 0;
    std::FILE* file = nullptr;
    Laps() {
        const char* const path = std::getenv("RAWFRAME_LAPS");
        file = path != nullptr ? std::fopen(path, "w") : nullptr;
    }
    void add(const char* name, double us, double count) {
        for (std::size_t at = 0; at < used; ++at) {
            if (std::strcmp(parts[at].name, name) == 0) {
                parts[at].us += us;
                parts[at].count += count;
                return;
            }
        }
        if (used < 96) {
            parts[used++] = {name, us, count};
        }
    }
    void picture() {
        if (file == nullptr || ++pictures < 300) {
            return;
        }
        for (std::size_t at = 0; at < used; ++at) {
            std::fprintf(
                file, "%-34s %9.1f us x %9.1f\n", parts[at].name, parts[at].us / pictures, parts[at].count / pictures);
            parts[at].us = parts[at].count = 0;
        }
        std::fputs("--\n", file);
        std::fflush(file);
        pictures = 0;
    }
};
inline Laps& laps() {
    static Laps all;
    return all;
}
/// `to(name)` names the part that ENDS there.
struct Lap {
    std::chrono::steady_clock::time_point from = std::chrono::steady_clock::now();
    void to(const char* name, double count = 1) {
        if (laps().file == nullptr) {
            return;
        }
        laps().add(
            name, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count(), count);
        from = std::chrono::steady_clock::now();
    }
};
} // namespace rawframe::base
