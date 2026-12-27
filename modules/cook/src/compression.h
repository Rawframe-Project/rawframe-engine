#pragma once

// The block form a picture takes for what the cook is for, one that is a source
// of its own and one inside a model alike.

#include "rawframe/texture_import/import.h"

#include <string_view>

namespace rawframe::cook {

/// The form for `target`: ASTC 4x4 on a phone, ETC2 with EAC alpha on a phone
/// without ASTC, BC7 elsewhere.
[[nodiscard]] constexpr texture_import::Compression compressionFor(std::string_view target) noexcept {
    if (target == "android" || target == "ios") {
        return texture_import::Compression::Astc4x4;
    }
    if (target == "android-etc2") {
        return texture_import::Compression::Etc2Rgba8;
    }
    return texture_import::Compression::Bc7;
}

} // namespace rawframe::cook
