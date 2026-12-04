#include "phone_blocks.h"

#include "rawframe/texture/errors.h"

#include <Decode.hpp>
#include <ProcessRGB.hpp>
#include <algorithm>
#include <astcenc.h>
#include <cstring>
#include <memory>

namespace rawframe::texture_import {

namespace {

/// ASTC's search effort: thorough. Measured on the test pictures, it keeps
/// within a few tenths of a decibel of exhaustive at a fraction of its time.
const float kAstcEffort = ASTCENC_PRE_THOROUGH;

std::unexpected<result::Error> failed(std::string_view why) {
    return result::fail(
        result::ErrorClass::Internal, texture::kTextureDomain, code(texture::TextureError::BadTexture), why);
}

/// `image` grown to whole 4x4 blocks, the texels past its edges repeating
/// the edge's.
std::vector<std::byte> padded(const Image& image, std::uint32_t width, std::uint32_t height) {
    std::vector<std::byte> out(std::size_t{width} * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint32_t kY = std::min(y, image.height - 1);
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t kX = std::min(x, image.width - 1);
            std::memcpy(
                &out[((std::size_t{y} * width) + x) * 4], &image.rgba[((std::size_t{kY} * image.width) + kX) * 4], 4);
        }
    }
    return out;
}

struct ContextFree {
    void operator()(astcenc_context* context) const noexcept {
        astcenc_context_free(context);
    }
};

result::Result<std::unique_ptr<astcenc_context, ContextFree>> astcContext(bool srgb, bool decompressing) {
    astcenc_config config{};
    const unsigned int kFlags = decompressing ? ASTCENC_FLG_DECOMPRESS_ONLY : 0U;
    if (astcenc_config_init(srgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR, 4, 4, 1, kAstcEffort, kFlags, &config) !=
        ASTCENC_SUCCESS) {
        return failed("the ASTC encoder refused its settings");
    }
    astcenc_context* context = nullptr;
    // One thread: its blocks come out in one order, the same each time.
    if (astcenc_context_alloc(&config, 1, &context, nullptr) != ASTCENC_SUCCESS) {
        return failed("the ASTC encoder could not be made");
    }
    return std::unique_ptr<astcenc_context, ContextFree>{context};
}

constexpr astcenc_swizzle kRgba{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};

} // namespace

result::Result<std::vector<std::byte>> astcBlocks(const Image& image, bool srgb) {
    RAWFRAME_TRY_ASSIGN(const auto kContext, astcContext(srgb, false));
    std::vector<std::byte> texels = image.rgba;
    void* slice = texels.data();
    astcenc_image source{
        .dim_x = image.width, .dim_y = image.height, .dim_z = 1, .data_type = ASTCENC_TYPE_U8, .data = &slice};
    std::vector<std::byte> blocks(std::size_t{(image.width + 3) / 4} * ((image.height + 3) / 4) * 16);
    if (astcenc_compress_image(
            kContext.get(), &source, &kRgba, reinterpret_cast<std::uint8_t*>(blocks.data()), blocks.size(), 0) !=
        ASTCENC_SUCCESS) {
        return failed("the ASTC encoder could not encode an image");
    }
    return blocks;
}

std::vector<std::byte> etc2Blocks(const Image& image) {
    // etcpak reads whole blocks, rows of them, each texel a little-endian
    // word of blue, green, red and alpha, lowest first, as its ETC codecs
    // take a picture.
    const std::uint32_t kWidth = (image.width + 3) / 4 * 4;
    const std::uint32_t kHeight = (image.height + 3) / 4 * 4;
    const std::vector<std::byte> kTexels = padded(image, kWidth, kHeight);
    std::vector<std::uint32_t> words(std::size_t{kWidth} * kHeight);
    for (std::size_t at = 0; at < words.size(); ++at) {
        words[at] = std::to_integer<std::uint32_t>(kTexels[(at * 4) + 2]) |
                    (std::to_integer<std::uint32_t>(kTexels[(at * 4) + 1]) << 8U) |
                    (std::to_integer<std::uint32_t>(kTexels[(at * 4) + 0]) << 16U) |
                    (std::to_integer<std::uint32_t>(kTexels[(at * 4) + 3]) << 24U);
    }
    const std::uint32_t kBlocks = (kWidth / 4) * (kHeight / 4);
    std::vector<std::uint64_t> halves(std::size_t{kBlocks} * 2);
    CompressEtc2Rgba(words.data(), halves.data(), kBlocks, kWidth, true);
    // Each half as etcpak leaves it is the block's bytes in their order.
    std::vector<std::byte> blocks(halves.size() * 8);
    for (std::size_t at = 0; at < halves.size(); ++at) {
        for (std::size_t part = 0; part < 8; ++part) {
            blocks[(at * 8) + part] = static_cast<std::byte>((halves[at] >> (8 * part)) & 0xFFU);
        }
    }
    return blocks;
}

result::Result<Image>
astcTexels(std::span<const std::byte> blocks, std::uint32_t width, std::uint32_t height, bool srgb) {
    RAWFRAME_TRY_ASSIGN(const auto kContext, astcContext(srgb, true));
    Image image{.width = width, .height = height};
    image.rgba.resize(std::size_t{width} * height * 4);
    void* slice = image.rgba.data();
    astcenc_image out{.dim_x = width, .dim_y = height, .dim_z = 1, .data_type = ASTCENC_TYPE_U8, .data = &slice};
    if (astcenc_decompress_image(
            kContext.get(), reinterpret_cast<const std::uint8_t*>(blocks.data()), blocks.size(), &out, &kRgba, 0) !=
        ASTCENC_SUCCESS) {
        return failed("ASTC blocks that do not decode");
    }
    return image;
}

Image etc2Texels(std::span<const std::byte> blocks, std::uint32_t width, std::uint32_t height) {
    const std::uint32_t kWidth = (width + 3) / 4 * 4;
    const std::uint32_t kHeight = (height + 3) / 4 * 4;
    std::vector<std::uint64_t> halves(blocks.size() / 8);
    for (std::size_t at = 0; at < halves.size(); ++at) {
        for (std::size_t part = 0; part < 8; ++part) {
            halves[at] |= std::to_integer<std::uint64_t>(blocks[(at * 8) + part]) << (8 * part);
        }
    }
    std::vector<std::uint32_t> words(std::size_t{kWidth} * kHeight);
    DecodeRGBA(halves.data(), words.data(), static_cast<std::int32_t>(kWidth), static_cast<std::int32_t>(kHeight));
    Image image{.width = width, .height = height};
    image.rgba.resize(std::size_t{width} * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t kWord = words[(std::size_t{y} * kWidth) + x];
            for (std::uint32_t channel = 0; channel < 4; ++channel) {
                image.rgba[((std::size_t{y} * width) + x) * 4 + channel] =
                    static_cast<std::byte>((kWord >> (8 * channel)) & 0xFFU);
            }
        }
    }
    return image;
}

} // namespace rawframe::texture_import
