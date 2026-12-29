#pragma once

#include "rawframe/base/bits128.h"
#include "rawframe/result/error.h"

#include <cstdint>

namespace rawframe::sound_analysis {

/// The domain of every Error the sound analysis format creates.
inline constexpr result::ErrorDomain kSoundAnalysisDomain{
    base::parseBits128Hex("4a0e414c40f58aece7418431e2f330fa").value};

/// Codes within kSoundAnalysisDomain.
enum class SoundAnalysisError : std::uint32_t {
    /// Bytes that are not an analysis of this form, or one past its limits.
    BadAnalysis = 1,
};

[[nodiscard]] constexpr result::ErrorCode code(SoundAnalysisError error) noexcept {
    return result::ErrorCode{static_cast<std::uint32_t>(error)};
}

} // namespace rawframe::sound_analysis
