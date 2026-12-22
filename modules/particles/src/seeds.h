#pragma once

// The random numbers of what a view simulates, the same on every client:
// cosmetic, and still the same each time a game is played over.

#include "rawframe/world/entity.h"

#include <cstdint>

namespace rawframe::particles {

/// The body an entity's component makes, one no other makes: an effect's
/// or an emitter's.
[[nodiscard]] inline std::uint64_t bodyOf(world::EntityHandle entity, std::uint32_t component, bool effect) noexcept {
    return (std::uint64_t{entity.slot} << 32U) | ((std::uint64_t{entity.generation} & 0x7FFFFFU) << 9U) |
           ((component & 0xFFU) << 1U) | (effect ? 1U : 0U);
}

/// An emitter's seed when it names none: its identity, mixed.
[[nodiscard]] inline std::uint32_t seedOf(world::EntityHandle entity, std::uint32_t component) noexcept {
    const std::uint64_t kKey = (std::uint64_t{entity.slot} << 32U) |
                               ((std::uint64_t{entity.generation} & 0xFFFFFFU) << 8U) | (component & 0xFFU);
    std::uint64_t mixed = kKey + 0x9e3779b97f4a7c15ULL;
    mixed = (mixed ^ (mixed >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94d049bb133111ebULL;
    return static_cast<std::uint32_t>(mixed ^ (mixed >> 31U)) | 1U;
}

/// O'Neill's PCG hash of one word.
[[nodiscard]] inline std::uint32_t hashed(std::uint32_t value) noexcept {
    const std::uint32_t kState = (value * 747796405U) + 2891336453U;
    const std::uint32_t kWord = ((kState >> ((kState >> 28U) + 4U)) ^ kState) * 277803737U;
    return (kWord >> 22U) ^ kWord;
}

} // namespace rawframe::particles
