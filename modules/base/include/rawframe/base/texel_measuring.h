#pragma once
// MEASURING, never committed to a pull request: the casters' levels as they were and by the map's texel, by turns.
#include <array>
#include <cstdlib>
namespace rawframe::base {
struct TexelMeasuring {
    bool on = std::getenv("RF_TEXEL") != nullptr;
    int pictures = 0;
    std::array<std::array<double, 2>, 2> triangles{};
    std::array<std::array<double, 2>, 2> draws{};
    std::array<int, 2> counted{};
};
inline TexelMeasuring texel;
constexpr int kTexelLong = 48;
/// Nought as it was, one by the texel.
inline int texelTurn() { return texel.on ? (texel.pictures / kTexelLong) % 2 : 1; }
} // namespace rawframe::base
