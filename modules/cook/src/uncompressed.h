#pragma once

// What a cook tells of a picture kept uncompressed for its sides alone.

#include "rawframe/cook/cook.h"
#include "rawframe/texture/texture.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rawframe::cook {

/// The counts it is reported by, each with the key of the source's picture
/// behind it where it has one.
inline constexpr std::string_view kUncompressedWidth = "uncompressedWidth";
inline constexpr std::string_view kUncompressedHeight = "uncompressedHeight";

/// Reports `cooked`, the picture `key` of a source or its own, where it takes a
/// megabyte or more for its sides: four times what its blocks would.
inline void tellUncompressed(const texture::Texture& cooked, std::string_view key, Artifact& made) {
    constexpr std::size_t kWorthSaying = std::size_t{1} << 20U;
    std::size_t bytes = 0;
    for (const texture::Level& kLevel : cooked.levels) {
        bytes += kLevel.bytes.size();
    }
    if (!cooked.smooth || bytes / 4 * 3 < kWorthSaying) {
        return;
    }
    made.report.emplace_back(std::string{kUncompressedWidth}.append(key), std::int64_t{cooked.levels[0].width});
    made.report.emplace_back(std::string{kUncompressedHeight}.append(key), std::int64_t{cooked.levels[0].height});
}

} // namespace rawframe::cook
