// Textures held on the device: a new revision of a texture that the
// frame's budget cannot take yet leaves the one held drawn, of its shape,
// until a later frame uploads it, into the texture held; one of another
// shape is made anew; and one larger than any frame's budget is uploaded
// over several. A machine with no adapter skips, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/render/device.h"
#include "rawframe/render/errors.h"
#include "rawframe/render/textures.h"
#include "rawframe/test/test.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

using namespace rawframe;

namespace {

std::unique_ptr<render::Device> opened() {
    auto device = render::Device::request({.adapters = render::Adapters::Any});
    RAWFRAME_EXPECT(device.has_value());
    if (!device.has_value()) {
        return nullptr;
    }
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value()) {
            const char* kRequired = std::getenv("RAWFRAME_REQUIRE_GPU");
            const bool kNoAdapter = kOpen.error().domain() == render::kRenderDomain &&
                                    kOpen.error().code() == render::code(render::RenderError::NoAdapter);
            RAWFRAME_EXPECT(kNoAdapter && (kRequired == nullptr || kRequired[0] == '\0'));
            if (kNoAdapter) {
                std::puts("skip: no adapter");
            }
            return nullptr;
        }
        if (*kOpen) {
            return std::move(*device);
        }
    }
    RAWFRAME_EXPECT(false);
    return nullptr;
}

std::shared_ptr<const texture::Texture> picture(std::uint32_t side, std::byte value) {
    texture::Texture made{.format = texture::Format::Rgba8Srgb};
    made.levels.push_back(texture::Level{
        .width = side, .height = side, .bytes = std::vector<std::byte>(std::size_t{side} * side * 4, value)});
    return std::make_shared<const texture::Texture>(std::move(made));
}

} // namespace

RAWFRAME_TEST(ANewRevisionPastTheBudgetLeavesTheOneHeldDrawn) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto textures = render::DeviceTextures::create(*kDevice);
    RAWFRAME_EXPECT(textures.has_value());
    if (!textures.has_value()) {
        return;
    }
    render::DeviceTextures& held = **textures;
    constexpr std::uint64_t kPicture = 7;
    // A picture streamed a frame: the first uploaded.
    held.begin(std::uint64_t{1} << 20U);
    RAWFRAME_EXPECT(held.choose(kPicture, picture(64, std::byte{1})));
    held.ended(true);
    // The next one comes in a frame whose uploads went elsewhere: the one
    // held is drawn, not nothing, and the new one waits.
    const auto kNext = picture(64, std::byte{2});
    held.begin(1000);
    RAWFRAME_EXPECT(held.choose(kPicture, kNext));
    RAWFRAME_EXPECT(held.statistics().uploadsDeferred == 1 && held.statistics().texturesReplaced == 0);
    held.ended(true);
    // With room again it is written into the texture held, not a new one.
    held.begin(std::uint64_t{1} << 20U);
    RAWFRAME_EXPECT(held.choose(kPicture, kNext));
    RAWFRAME_EXPECT(held.statistics().texturesRewritten == 1 && held.statistics().texturesReplaced == 0);
    held.ended(true);
    // One of another size with room is a texture made anew.
    held.begin(std::uint64_t{1} << 20U);
    RAWFRAME_EXPECT(held.choose(kPicture, picture(32, std::byte{4})));
    RAWFRAME_EXPECT(held.statistics().texturesReplaced == 1);
    held.ended(true);
    // One of another size cannot be drawn from the one held: it waits.
    held.begin(1000);
    RAWFRAME_EXPECT(!held.choose(kPicture, picture(16, std::byte{3})));
}

RAWFRAME_TEST(ATextureLargerThanAnyFramesBudgetIsUploadedOverSeveral) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto textures = render::DeviceTextures::create(*kDevice);
    RAWFRAME_EXPECT(textures.has_value());
    if (!textures.has_value()) {
        return;
    }
    render::DeviceTextures& held = **textures;
    constexpr std::uint64_t kPicture = 7;
    // Sixty-four rows of 256 bytes, nineteen of them a frame.
    constexpr std::uint64_t kBudget = 5000;
    const auto kFramesUntil = [&held](const auto& image, const auto& done) {
        int frames = 0;
        while (frames < 20 && !done()) {
            held.begin(kBudget);
            static_cast<void>(held.choose(kPicture, image(frames)));
            held.ended(true);
            ++frames;
        }
        return frames;
    };
    const auto kFirst = picture(64, std::byte{1});
    // A frame not submitted uploaded nothing.
    held.begin(kBudget);
    RAWFRAME_EXPECT(!held.choose(kPicture, kFirst) && !held.choose(kPicture, kFirst));
    held.ended(false);
    RAWFRAME_EXPECT(held.statistics().uploadBytes == 0);
    RAWFRAME_EXPECT(kFramesUntil(
                        [&](int) {
                            return kFirst;
                        },
                        [&] {
                            return held.statistics().texturesUploaded == 1;
                        }) == 4);
    RAWFRAME_EXPECT(held.statistics().uploadBytes == std::uint64_t{64} * 64 * 4);
    held.begin(kBudget);
    RAWFRAME_EXPECT(held.choose(kPicture, kFirst) && held.uploading().empty());
    held.ended(true);
    // A new revision each frame: the one held stays drawn, and one of them
    // is uploaded whole beside it, then takes its place.
    bool drawn = true;
    const int kFrames = kFramesUntil(
        [&](int frame) {
            const auto kNew = picture(64, static_cast<std::byte>(2 + frame));
            drawn = drawn && held.choose(kPicture, kNew);
            return kNew;
        },
        [&] {
            return held.statistics().texturesReplaced == 1;
        });
    RAWFRAME_EXPECT(drawn && kFrames == 4 && held.statistics().texturesUploaded == 2);
    RAWFRAME_EXPECT(held.statistics().texturesRewritten == 0);
}

RAWFRAME_TEST(AFormatIsSampledWhereTheAdapterTakesIt) {
    using texture::Format;
    const render::AdapterDescription kDesktop{.blockCompression = true};
    const render::AdapterDescription kPhone{.astc = true, .etc2 = true};
    const render::AdapterDescription kOldPhone{.etc2 = true};
    for (const Format kAlways : {Format::Rgba8, Format::Rgba8Srgb, Format::Rgba16Float, Format::R8}) {
        RAWFRAME_EXPECT(render::samples(render::AdapterDescription{}, kAlways));
    }
    RAWFRAME_EXPECT(render::samples(kDesktop, Format::Bc7Srgb) && !render::samples(kDesktop, Format::Astc4x4) &&
                    !render::samples(kDesktop, Format::Etc2Rgba8Srgb));
    RAWFRAME_EXPECT(!render::samples(kPhone, Format::Bc7) && render::samples(kPhone, Format::Astc4x4Srgb) &&
                    render::samples(kPhone, Format::Etc2Rgba8));
    RAWFRAME_EXPECT(!render::samples(kOldPhone, Format::Astc4x4) && render::samples(kOldPhone, Format::Etc2Rgba8Srgb));
}

// A texture past those held is not drawn, and is said once.
RAWFRAME_TEST(ATextureThereIsNoRoomForIsRefusedOnce) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto textures = render::DeviceTextures::create(*kDevice, {.maximumTextures = 1});
    RAWFRAME_EXPECT(textures.has_value());
    if (!textures.has_value()) {
        return;
    }
    render::DeviceTextures& held = **textures;
    texture::Texture made{.format = texture::Format::Rgba8};
    made.levels.push_back(texture::Level{.width = 1, .height = 1, .bytes = std::vector<std::byte>(4)});
    const auto kImage = std::make_shared<const texture::Texture>(std::move(made));
    for (int frame = 0; frame < 2; ++frame) {
        held.begin(std::uint64_t{1} << 20U);
        RAWFRAME_EXPECT(held.choose(1, kImage) && !held.choose(2, kImage));
        const std::vector<render::RefusedTexture> kSaid = held.refused();
        RAWFRAME_EXPECT(frame > 0 ? kSaid.empty()
                                  : (kSaid.size() == 1 && kSaid[0] == render::RefusedTexture{.id = 2, .noRoom = true}));
        held.ended(true);
    }
    RAWFRAME_EXPECT(held.statistics().formatsRefused == 0);
}

// A texture of each block-compressed format is drawn where the device
// samples it, and otherwise refused, drawn as nothing and said once.
RAWFRAME_TEST(ATextureInAFormatTheDeviceCannotSampleIsRefusedOnce) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto textures = render::DeviceTextures::create(*kDevice);
    RAWFRAME_EXPECT(textures.has_value() && kDevice->adapter().has_value());
    if (!textures.has_value() || !kDevice->adapter().has_value()) {
        return;
    }
    render::DeviceTextures& held = **textures;
    std::uint64_t id = 100;
    std::uint64_t refused = 0;
    for (const texture::Format kFormat : {texture::Format::Bc7,
                                          texture::Format::Astc4x4,
                                          texture::Format::Astc4x4Srgb,
                                          texture::Format::Etc2Rgba8,
                                          texture::Format::Etc2Rgba8Srgb}) {
        texture::Texture made{.format = kFormat};
        made.levels.push_back(texture::Level{.width = 8, .height = 8, .bytes = std::vector<std::byte>(4 * 16)});
        const auto kImage = std::make_shared<const texture::Texture>(std::move(made));
        const bool kSampled = render::samples(*kDevice->adapter(), kFormat);
        held.begin(std::uint64_t{1} << 20U);
        RAWFRAME_EXPECT(held.choose(id, kImage) == kSampled);
        // Asked again, it is not said again.
        RAWFRAME_EXPECT(held.choose(id, kImage) == kSampled);
        const std::vector<render::RefusedTexture> kSaid = held.refused();
        const render::RefusedTexture kExpected{.id = id, .format = kFormat};
        RAWFRAME_EXPECT(kSampled ? kSaid.empty() : (kSaid.size() == 1 && kSaid[0] == kExpected));
        refused += kSampled ? 0 : 1;
        held.ended(true);
        ++id;
    }
    RAWFRAME_EXPECT(held.statistics().formatsRefused == refused && held.refused().empty());
    std::printf("adapter %s: bc %d, astc %d, etc2 %d, shared %d\n",
                kDevice->adapter()->name.c_str(),
                static_cast<int>(kDevice->adapter()->blockCompression),
                static_cast<int>(kDevice->adapter()->astc),
                static_cast<int>(kDevice->adapter()->etc2),
                static_cast<int>(kDevice->adapter()->sharedTextures));
}
