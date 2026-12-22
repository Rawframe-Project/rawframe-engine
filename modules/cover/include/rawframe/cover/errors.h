#pragma once

#include "rawframe/base/bits128.h"
#include "rawframe/result/error.h"

#include <cstdint>

namespace rawframe::cover {

/// The domain of every Error the cover format creates.
inline constexpr result::ErrorDomain kCoverDomain{base::parseBits128Hex("2b62338c0153c692364a62f1302712dd").value};

/// Codes within kCoverDomain.
enum class CoverError : std::uint32_t {
    /// Text that is not a cover of this form, or one past its limits.
    BadSource = 1,
};

[[nodiscard]] constexpr result::ErrorCode code(CoverError error) noexcept {
    return result::ErrorCode{static_cast<std::uint32_t>(error)};
}

} // namespace rawframe::cover
