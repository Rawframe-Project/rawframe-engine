#pragma once

// Who of a view's lit effects hides the light from its own particles, how
// finely, and whose body casts a shadow: given out within what a frame may
// spend.

#include <cstddef>
#include <cstdint>
#include <span>

namespace rawframe::particles {

/// How finely a lit effect's particles hide the light from one another: not
/// at all, by the coarser cover of the sun, or by the finer.
enum class Shading : std::uint8_t {
    None,
    Coarse,
    Fine
};

/// What an effect has of a view's shade, kept from frame to frame.
struct Shade {
    Shading shading = Shading::None;
    /// Whether its body casts a shadow.
    bool casts = false;
    /// Whether it was never given out to: no one saw it otherwise yet.
    bool fresh = true;
    /// The seconds a finer cover has had room that it does not have yet.
    float waited = 0;

    friend bool operator==(const Shade&, const Shade&) = default;
};

/// An effect that asks: how far it is over how large it is, both of what does
/// not move with its particles; what a cover of each kind costs a frame, the
/// fine one no less; and what it has.
struct ShadeAsk {
    double away = 0;
    std::uint64_t coarse = 0;
    std::uint64_t fine = 0;
    Shade shade;
};

/// The seconds of room after which one that was drawn coarse is fine.
inline constexpr float kFinerAfter = 2;

/// Gives a frame's shade out anew, `elapsed` seconds after the last. First a
/// coarse cover for all, the largest as seen first, each that fits in `cells`;
/// then a fine one with what is left; then `shadows` shadows, to those with a
/// cover. So one is without only where the coarse ones of larger ones leave
/// too little. What one has counts it a tenth nearer when that is given, so
/// an eye that sways changes nothing.
///
/// What is lost goes at once, and a coarse cover comes back at once; a fine
/// one only after `kFinerAfter`, its room held meanwhile. One that is fresh
/// gets all that fits. The answer is how many are without a cover.
std::size_t giveShades(std::span<ShadeAsk> asks, std::uint64_t cells, std::size_t shadows, float elapsed);

} // namespace rawframe::particles
