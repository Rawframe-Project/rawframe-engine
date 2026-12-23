#pragma once

// A light volume's cooked form: its box, and what each place sees.

#include "rawframe/base/bits128.h"
#include "rawframe/light_volume/document.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::light_volume {

/// The resource type of every cooked volume.
inline constexpr base::Bits128 kPackedType = base::parseBits128Hex("71c3ae5802f94d6bb7d05e9c4a18f236").value;
inline constexpr std::string_view kPackedRepresentation = "rawframe.light.volume";

[[nodiscard]] std::vector<std::byte> bytesOf(const Volume& volume);
/// Refuses (`BadPacked`) bytes that are not those of a volume within the
/// limits.
[[nodiscard]] result::Result<Volume> volumeFrom(std::span<const std::byte> bytes, const Limits& limits = {});

} // namespace rawframe::light_volume
