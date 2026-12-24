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
    void begin() {
        last = Clock::now();
        for (double& each : steps) {
            each = 0;
        }
        textures = buffers = 0;
        texturesMade = buffersMade = 0;
    }
    void mark(int at) {
        const auto kNow = Clock::now();
        steps[at] += std::chrono::duration<double, std::milli>(kNow - last).count();
        last = kNow;
    }
    void end() {
        if (file == nullptr) {
            const char* into = std::getenv("RF_STEPS");
            if (into == nullptr) {
                return;
            }
            file = std::fopen(into, "w");
            if (file == nullptr) {
                return;
            }
        }
        std::fprintf(file,
                     "%.1f %.3f %.3f %.3f %.3f %.3f %.3f %.3f %d %.3f %d\n",
                     std::chrono::duration<double, std::milli>(Clock::now() - start).count(),
                     steps[0],
                     steps[1],
                     steps[2],
                     steps[3],
                     steps[4],
                     steps[5],
                     textures,
                     texturesMade,
                     buffers,
                     buffersMade);
    }
};
inline RfSteps rfSteps;
} // namespace rawframe::render
