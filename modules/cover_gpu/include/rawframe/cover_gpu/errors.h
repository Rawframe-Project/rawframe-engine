#pragma once

#include "rawframe/base/bits128.h"
#include "rawframe/result/error.h"

#include <cstdint>

namespace rawframe::cover_gpu {

/// The domain of every Error this module creates.
inline constexpr result::ErrorDomain kCoverGpuDomain{base::parseBits128Hex("fa79da514c924923b4dc2120222a9165").value};

enum class CoverGpuError : std::uint32_t {
    /// The device refused or failed work: a buffer, a pass, a pipeline.
    Device = 1,
};

[[nodiscard]] constexpr result::ErrorCode code(CoverGpuError error) noexcept {
    return result::ErrorCode{static_cast<std::uint32_t>(error)};
}

} // namespace rawframe::cover_gpu
