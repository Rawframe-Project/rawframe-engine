#pragma once
// MEASURING, never committed to a pull request: what each of the sun's cascades draws, and what is seen of it.
#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

namespace rawframe::base {
struct SunChunk {
    std::uint32_t view = 0;
    std::array<float, 3> least{};
    std::array<float, 3> most{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> drawn;
};
struct SunMeasuring {
    const char* into = std::getenv("RF_SUN_DUMP");
    const char* turns = std::getenv("RF_SUN");
    int pictures = 0;
    int captures = 0;
    std::vector<SunChunk> chunks;
    std::vector<double> rangeTriangles;
    /// Center, then the three half sides, for each caster of the frame's.
    std::vector<std::array<float, 12>> boxes;
    /// Triangles, whether it moved, whether its material moves it, whether it is cut.
    std::vector<std::array<double, 4>> casters;
};
inline SunMeasuring sun;
/// Which part is left out: nought none, 1 to 4 a cascade, 5 the plants, 6 solid models, 7 cut models, 8 all.
constexpr int kSunTurns = 9;
constexpr int kSunLong = 48;
inline int sunLeft() {
    return sun.turns == nullptr ? 0 : (sun.pictures / kSunLong) % kSunTurns;
}
} // namespace rawframe::base
