#pragma once

#include "rawframe/base/bits128.h"
#include "rawframe/result/error.h"

#include <cstdint>

namespace rawframe::light_volume {

/// The domain of every Error the light volume's formats create.
inline constexpr result::ErrorDomain kLightVolumeDomain{
    base::parseBits128Hex("4be2f7139a0d46c58e61b3d7205cf8a9").value};

/// Codes within kLightVolumeDomain.
enum class LightVolumeError : std::uint32_t {
    /// Text that is not a volume of this form, or one past its limits.
    BadSource = 1,
    /// Bytes that are not a cooked volume of this form.
    BadPacked = 2,
};

[[nodiscard]] constexpr result::ErrorCode code(LightVolumeError error) noexcept {
    return result::ErrorCode{static_cast<std::uint32_t>(error)};
}

} // namespace rawframe::light_volume
