#pragma once
// A phone's block-compressed forms of an image level: ASTC 4x4 by Arm's
// encoder and ETC2 with EAC alpha by etcpak, each sixteen bytes a 4x4 block,
// a partial block at an edge repeating the edge's texels; and their texels
// decoded again, for what checks the encoding. The same image gives the
// same bytes on every machine: the encoders are built without SIMD that
// changes their results, and each runs on one thread.

#include "rawframe/result/result.h"
#include "rawframe/texture_import/import.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace rawframe::texture_import {

/// The ASTC 4x4 blocks of `image`, its color sRGB or linear.
[[nodiscard]] result::Result<std::vector<std::byte>> astcBlocks(const Image& image, bool srgb);
/// The ETC2 RGBA8 blocks of `image`.
[[nodiscard]] std::vector<std::byte> etc2Blocks(const Image& image);

/// The texels of a level of ASTC 4x4 blocks `width` by `height`.
[[nodiscard]] result::Result<Image>
astcTexels(std::span<const std::byte> blocks, std::uint32_t width, std::uint32_t height, bool srgb);
/// The texels of a level of ETC2 RGBA8 blocks `width` by `height`.
[[nodiscard]] Image etc2Texels(std::span<const std::byte> blocks, std::uint32_t width, std::uint32_t height);

} // namespace rawframe::texture_import
