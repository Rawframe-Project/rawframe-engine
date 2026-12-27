// SPDX-FileCopyrightText: 2026 Sirac Ozmen
// SPDX-FileCopyrightText: 2014-2019 Melissa O'Neill and the PCG Project contributors
// SPDX-License-Identifier: LicenseRef-Rawframe-Source-Available AND MIT
//
// `pcg` takes the steps of pcg-c's 32-bit generator (RXS-M-XS).

#pragma once

// One number mixed into another that shows nothing of it, for what is placed or
// drawn by lot without a stream of its own: the engine's one such mixer of 32 bits.
// `pcg.slang` has the same for a shader.

#include <cstdint>

namespace rawframe::base {

/// O'Neill's PCG of one word. A place of several numbers takes one after the
/// other: `pcg(x + pcg(y))`.
[[nodiscard]] constexpr std::uint32_t pcg(std::uint32_t value) noexcept {
    const std::uint32_t kState = (value * 747796405U) + 2891336453U;
    const std::uint32_t kWord = ((kState >> ((kState >> 28U) + 4U)) ^ kState) * 277803737U;
    return (kWord >> 22U) ^ kWord;
}

} // namespace rawframe::base
