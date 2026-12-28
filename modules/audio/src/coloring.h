#pragma once

// The mixer document's effects that color a sound: chorus, flanger,
// phaser, tremolo, distortion, waveshaper, bitcrusher, and pitch shift.

#include "rawframe/audio/layout.h"
#include "rawframe/document/json.h"
#include "rawframe/result/result.h"

#include <optional>
#include <string>
#include <string_view>

namespace rawframe::audio {

/// The effect `value` at `path` is, when `type` is one of these; none for
/// another type.
[[nodiscard]] result::Result<std::optional<Effect>>
readColoring(std::string_view type, const document::Value& value, const std::string& path);

} // namespace rawframe::audio
