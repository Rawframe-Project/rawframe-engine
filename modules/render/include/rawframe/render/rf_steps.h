#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
namespace rawframe::render {
struct RfSteps {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start = Clock::now();
    Clock::time_point last;
    double steps[8]{};
    double textures = 0, buffers = 0;
    int texturesMade = 0, buffersMade = 0;
    std::FILE* file = nullptr;
    std::FILE* counts = nullptr;
    int draws[4]{};
    int calls[4]{};
    int alone[4]{};
    void draw(int kind, bool same, bool gathers) { ++draws[kind]; if (!same || !gathers) { ++calls[kind]; } if (!gathers) { ++alone[kind]; } }
    void begin() { last = Clock::now(); for (double& each : steps) { each = 0; } textures = buffers = 0; texturesMade = buffersMade = 0; }
    void mark(int at) { const auto kNow = Clock::now(); steps[at] += std::chrono::duration<double, std::milli>(kNow - last).count(); last = kNow; }
    void end() {
        if (const char* into = std::getenv("RF_COUNTS"); into != nullptr) { if (counts == nullptr) { counts = std::fopen(into, "w"); } for (int k = 0; k < 4; ++k) { std::fprintf(counts, "%d %d %d ", draws[k], calls[k], alone[k]); draws[k] = calls[k] = alone[k] = 0; } std::fprintf(counts, "\\n"); }
        if (file == nullptr) { const char* into = std::getenv("RF_STEPS"); if (into == nullptr) { return; } file = std::fopen(into, "w"); if (file == nullptr) { return; } }
        std::fprintf(file, "%.1f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %d %.3f %d\n", std::chrono::duration<double, std::milli>(Clock::now() - start).count(), steps[0], steps[1], steps[2], steps[3], steps[4], steps[5], textures, texturesMade, buffers, buffersMade);
    }
};
inline RfSteps rfSteps;
}
