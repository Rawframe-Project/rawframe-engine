#pragma once

// The pattern the gusts of the wind and the eddies of moved air are, the same
// numbers on every processor and device.

#include <cmath>
#include <cstdint>

namespace rawframe::render_scene {

/// A corner of the gusts' lattice: a number from minus one to one, of
/// nothing but its place, in whole numbers, so every device gives the same.
inline float corner(std::uint32_t x, std::uint32_t z) noexcept {
    // The number added keeps nought from mixing to nought, which would lay
    // the full lull at one place whatever the pattern.
    std::uint32_t mixed = ((x * 1597334677U) ^ (z * 3812015801U)) + 2654435769U;
    mixed = (mixed ^ (mixed >> 15U)) * 2246822519U;
    mixed ^= mixed >> 13U;
    return (static_cast<float>(mixed & 0xFFFFU) / 32767.5F) - 1.0F;
}

/// The pattern at `x` and `z`, in its own cells, repeating every `cells`:
/// its corners, blended with no crease between two cells.
inline float pattern(double x, double z, std::uint32_t cells) noexcept {
    const double kFloorX = std::floor(x);
    const double kFloorZ = std::floor(z);
    const auto kFractionX = static_cast<float>(x - kFloorX);
    const auto kFractionZ = static_cast<float>(z - kFloorZ);
    const auto kWithin = [cells](double floor) {
        const double kLeft = std::fmod(floor, cells);
        return static_cast<std::uint32_t>(kLeft < 0 ? kLeft + cells : kLeft);
    };
    const std::uint32_t kX = kWithin(kFloorX);
    const std::uint32_t kZ = kWithin(kFloorZ);
    const std::uint32_t kNextX = (kX + 1) % cells;
    const std::uint32_t kNextZ = (kZ + 1) % cells;
    const auto kEased = [](float at) {
        return at * at * at * ((at * ((at * 6.0F) - 15.0F)) + 10.0F);
    };
    const float kAcross = kEased(kFractionX);
    const float kAlong = kEased(kFractionZ);
    const float kNear = std::lerp(corner(kX, kZ), corner(kNextX, kZ), kAcross);
    const float kFar = std::lerp(corner(kX, kNextZ), corner(kNextX, kNextZ), kAcross);
    return std::lerp(kNear, kFar, kAlong);
}

} // namespace rawframe::render_scene
