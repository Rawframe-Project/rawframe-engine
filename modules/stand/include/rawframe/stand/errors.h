#pragma once

#include "rawframe/base/bits128.h"
#include "rawframe/result/error.h"

#include <cstdint>

namespace rawframe::stand {

/// The domain of every Error the stand format creates.
inline constexpr result::ErrorDomain kStandDomain{base::parseBits128Hex("9c41d07be5a84f3e8b12c60d7a95e3f4").value};

/// Codes within kStandDomain.
enum class StandError : std::uint32_t {
    /// Text that is not a stand of this form, or one past its limits.
    BadSource = 1,
    /// Bytes that are not a cooked stand of this form.
    BadPacked = 2,
};

[[nodiscard]] constexpr result::ErrorCode code(StandError error) noexcept {
    return result::ErrorCode{static_cast<std::uint32_t>(error)};
}

} // namespace rawframe::stand
