#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>

/// Writes which effects a frame went without.
inline void noteMissing(bool made, std::uint64_t waiting, std::uint64_t frames, int effect) {
    if (const char* into = std::getenv("RF_EFFECTS"); into != nullptr && !made) {
        static std::FILE* const kInto = std::fopen(into, "w");
        std::fprintf(kInto,
                     "%llu %llu %d\n",
                     static_cast<unsigned long long>(waiting),
                     static_cast<unsigned long long>(frames),
                     effect);
        std::fflush(kInto);
    }
}
