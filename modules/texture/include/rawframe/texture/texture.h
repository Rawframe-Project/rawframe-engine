#pragma once

// The cooked texture: an image's levels
// in a form the GPU takes as it is, written by import tooling and read by
// the runtime, which decodes no source format. Rows run top first;
// color is sRGB or linear, stated by the
// format, never guessed.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::texture {

/// The resource type of every cooked texture.
inline constexpr base::Bits128 kTextureType = base::parseBits128Hex("0fcaee71b10db20952a106ff4b94b46c").value;
inline constexpr std::string_view kTextureRepresentation = "rawframe.texture";

/// How a level's texels are stored. The block-compressed BC7 is the desktop
/// form, ASTC 4x4 the phone's, and ETC2 with EAC alpha (ETC2 RGBA8) the form
/// a phone without ASTC samples; RGBA8 is kept uncompressed, for what must
/// stay exact (pixel art, interface images); RGBA16F holds light past one,
/// in linear Rec. 709, for environments; R8 holds one linear channel,
/// a glyph atlas's coverage. R32Float holds one float, a ground's heights:
/// read texel by texel, since not every device filters it, and made as a
/// game loads, never cooked.
enum class Format : std::uint8_t {
    Rgba8,
    Rgba8Srgb,
    Bc7,
    Bc7Srgb,
    Rgba16Float,
    R8,
    Astc4x4,
    Astc4x4Srgb,
    Etc2Rgba8,
    Etc2Rgba8Srgb,
    R32Float
};

/// Whether a format is block-compressed: BC7, ASTC 4x4 or ETC2 RGBA8, each
/// sixteen bytes a 4x4 block.
[[nodiscard]] bool isBlockCompressed(Format format) noexcept;
/// The format's name in records and errors: `rgba8`, `bc7_srgb`,
/// `astc_4x4`, `etc2_rgba8_srgb` and the rest.
[[nodiscard]] std::string_view nameOf(Format format) noexcept;

/// Whether a format's color channels are sRGB-encoded (alpha never is).
[[nodiscard]] bool isSrgb(Format format) noexcept;
/// The bytes a face of a level of this size takes: one a texel for R8, four
/// for RGBA8 and R32F, eight for RGBA16F, sixteen a 4x4 block (partial blocks whole)
/// for a block-compressed format.
[[nodiscard]] std::size_t levelBytes(Format format, std::uint32_t width, std::uint32_t height) noexcept;

/// A level: its sides, and each face's texels in turn.
struct Level {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::byte> bytes;
    friend bool operator==(const Level&, const Level&) noexcept = default;
};

/// The irradiance over π a surface facing each way takes from a cube, per
/// unit of its light: nine coefficients a channel, over the real spherical
/// harmonics to the second band (y, z, x; xy, yz, 3z² - 1, xz, x² - y²),
/// each already times its band's share of the cosine lobe (Ramamoorthi and
/// Hanrahan). Last in each, the same of the cube's alpha: how much of what the
/// surface faces the cube has light for.
using Irradiance = std::array<std::array<float, 4>, 9>;

/// Level nought is the image; each next one halves both sides, rounding
/// down and never below one, and the last may be any of them. A cube
/// has six square faces, +X, -X, +Y, -Y, +Z, -Z, as Vulkan's layers
/// are; anything else has one. A volume has `depth` slices of its
/// one level, front first, each a face's texels: one face, one level, and
/// an uncompressed format; anything else has a depth of one.
struct Texture {
    Format format = Format::Rgba8;
    std::vector<Level> levels;
    std::uint32_t faces = 1;
    std::uint32_t depth = 1;
    /// An uncompressed RGBA8 picture that nobody asked to keep exact, only its
    /// sides end within a block: where nothing else says how it is sampled, it
    /// is filtered as a compressed one is, and an exact one is not.
    bool smooth = false;
    /// An environment's irradiance, where whoever read it took it
    /// (`irradianceOf`); not a part of the cooked form.
    std::optional<Irradiance> irradiance;
    friend bool operator==(const Texture&, const Texture&) noexcept = default;
};

/// The explicit limit profile of one texture.
struct TextureLimits {
    std::uint32_t maximumSide = 16384;
    std::size_t maximumBytes = std::size_t{1} << 30U;
};

/// Refuses (`BadTexture`) a texture without levels, with a side of nought,
/// with levels that do not halve, with bytes that do not fill a level's
/// faces (or a volume's slices) exactly, with faces neither one nor six of
/// square sides, a volume not as above, or `smooth` in another format; and (`OverLimit`) one past the
/// limits, its depth a side.
[[nodiscard]] result::Status validate(const Texture& texture, const TextureLimits& limits = {});

/// The cooked form is KTX 2.0 without supercompression: the Vulkan format,
/// the basic data format descriptor Khronos defines for it, its faces, the
/// key `rawframe.filter` with the value `linear` where it is smooth and no other
/// key and value data, and the levels smallest first, each aligned to its
/// block.
/// Refuses what `validate` refuses, and R32Float, which is no cooked form.
[[nodiscard]] result::Result<std::vector<std::byte>> encode(const Texture& texture, const TextureLimits& limits = {});

/// Refuses (`BadTexture`) anything but a texture exactly as `encode` writes
/// one of the formats above, and (`OverLimit`) sides or bytes past the
/// limits, before anything is allocated.
[[nodiscard]] result::Result<Texture> decode(std::span<const std::byte> bytes, const TextureLimits& limits = {});

} // namespace rawframe::texture
