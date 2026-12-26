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
/// The form of the lamps' light: 0 as before, 1 with the soft shades that know the light, 2 with the bound once a pixel too. RF_FORMS=02: the even blocks' and the odd blocks'.
inline int texelForm() {
    static const char* const kForms = std::getenv("RF_FORMS");
    return (kForms != nullptr ? kForms : "02")[texelTurn()] - '0';
}
} // namespace rawframe::base
