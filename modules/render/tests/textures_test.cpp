// Textures held on the device: a new revision of a texture that the
// frame's budget cannot take yet leaves the one held drawn, of its shape,
// until a later frame uploads it, into the texture held; one of another
// shape is made anew; and one larger than any frame's budget is uploaded
// over several. A machine with no adapter skips, unless
// RAWFRAME_REQUIRE_GPU is set.

#include "rawframe/render/device.h"
#include "rawframe/render/textures.h"
#include "rawframe/test/device.h"
#include "rawframe/test/test.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

using namespace rawframe;

namespace {

using test::opened;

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
    render::UploadShare share{0};
    constexpr std::uint64_t kPicture = 7;
    // A picture streamed a frame: the first uploaded.
    share = render::UploadShare{std::uint64_t{1} << 20U};
    held.begin(share);
    RAWFRAME_EXPECT(held.choose(kPicture, picture(64, std::byte{1})));
    held.ended(true);
    // The next one comes in a frame whose uploads went elsewhere: the one
    // held is drawn, not nothing, and the new one waits.
    const auto kNext = picture(64, std::byte{2});
    share = render::UploadShare{1000};
    held.begin(share);
    RAWFRAME_EXPECT(held.choose(kPicture, kNext));
    RAWFRAME_EXPECT(held.statistics().uploadsDeferred == 1 && held.statistics().texturesReplaced == 0);
    held.ended(true);
    // With room again it is written into the texture held, not a new one.
    share = render::UploadShare{std::uint64_t{1} << 20U};
    held.begin(share);
    RAWFRAME_EXPECT(held.choose(kPicture, kNext));
    RAWFRAME_EXPECT(held.statistics().texturesRewritten == 1 && held.statistics().texturesReplaced == 0);
    held.ended(true);
    // One of another size with room is a texture made anew.
    share = render::UploadShare{std::uint64_t{1} << 20U};
    held.begin(share);
    RAWFRAME_EXPECT(held.choose(kPicture, picture(32, std::byte{4})));
    RAWFRAME_EXPECT(held.statistics().texturesReplaced == 1);
    held.ended(true);
    // One of another size cannot be drawn from the one held: it waits.
    share = render::UploadShare{1000};
    held.begin(share);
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
    render::UploadShare share{0};
    constexpr std::uint64_t kPicture = 7;
    // Sixty-four rows of 256 bytes, eighteen of them a frame, since a write
    // takes whole pieces of 512.
    constexpr std::uint64_t kBudget = 5000;
    const auto kFramesUntil = [&](const auto& image, const auto& done) {
        int frames = 0;
        while (frames < 20 && !done()) {
            share = render::UploadShare{kBudget};
            held.begin(share);
            static_cast<void>(held.choose(kPicture, image(frames)));
            held.ended(true);
            ++frames;
        }
        return frames;
    };
    const auto kFirst = picture(64, std::byte{1});
    // A frame not submitted uploaded nothing.
    share = render::UploadShare{kBudget};
    held.begin(share);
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
    share = render::UploadShare{kBudget};
    held.begin(share);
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
    // Every frame that draws the one before says that it waits, the one
    // that uploads the last of the new one too.
    const auto kLast = picture(64, std::byte{9});
    const std::uint64_t kSaid = held.statistics().uploadsDeferred;
    const int kWaited = kFramesUntil(
        [&](int) {
            return kLast;
        },
        [&] {
            return held.image(kPicture) == kLast;
        });
    RAWFRAME_EXPECT(kWaited == 4 && held.statistics().uploadsDeferred == kSaid + 4);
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
    // One loaded ahead gives its place up to one that is drawn from, and takes
    // none of its.
    render::UploadShare share{std::uint64_t{1} << 20U};
    held.begin(share);
    RAWFRAME_EXPECT(held.prepare(3, kImage) > 0);
    held.ended(true);
    RAWFRAME_EXPECT(held.holds(3));
    for (int frame = 0; frame < 2; ++frame) {
        share = render::UploadShare{std::uint64_t{1} << 20U};
        held.begin(share);
        RAWFRAME_EXPECT(held.choose(1, kImage) && !held.choose(2, kImage) && held.prepare(3, kImage) == 0);
        const std::vector<render::RefusedTexture> kSaid = held.refused();
        RAWFRAME_EXPECT(frame > 0 ? kSaid.empty()
                                  : (kSaid.size() == 1 && kSaid[0] == render::RefusedTexture{.id = 2, .noRoom = true}));
        held.ended(true);
    }
    RAWFRAME_EXPECT(held.statistics().formatsRefused == 0);
}

// Two that share their textures: what one uploads the other draws from in the
// same frame, what either is to draw goes for none of the other's, and of a
// frame that is not submitted nothing counts for either.
RAWFRAME_TEST(WhatOneDrawerHoldsIsThereForAnother) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto textures = render::DeviceTextures::create(*kDevice, {.maximumTextures = 2, .beside = 1});
    RAWFRAME_EXPECT(textures.has_value());
    if (!textures.has_value()) {
        return;
    }
    render::DeviceTextures& one = **textures;
    const std::unique_ptr<render::DeviceTextures> kOther = one.sharing();
    render::DeviceTextures& other = *kOther;
    texture::Texture made{.format = texture::Format::Rgba8};
    made.levels.push_back(texture::Level{.width = 1, .height = 1, .bytes = std::vector<std::byte>(4)});
    const auto kImage = std::make_shared<const texture::Texture>(std::move(made));
    const auto kSquare = [](std::uint32_t side) {
        texture::Texture square{.format = texture::Format::Rgba8};
        square.levels.push_back(texture::Level{
            .width = side, .height = side, .bytes = std::vector<std::byte>(std::size_t{4} * side * side)});
        return std::make_shared<const texture::Texture>(std::move(square));
    };
    // What each of them asks for.
    std::array<std::shared_ptr<const texture::Texture>, 2> images = {kImage, kImage};
    render::UploadShare share{std::uint64_t{1} << 20U};
    render::UploadShare none{0};
    const render::TextureGiven kGiven = [&](std::uint64_t) {
        return images[0];
    };
    const auto kFrame = [&](std::uint64_t first, std::uint64_t second, bool submitted) {
        one.plan({{.id = first}}, {}, kGiven);
        other.plan({{.id = second}}, {}, kGiven);
        one.settle(share);
        one.begin(share);
        const bool kFirst = one.choose(first, images[0]);
        other.begin(none);
        const bool kSecond = other.choose(second, images[1]);
        one.ended(submitted);
        other.ended(submitted);
        return kFirst && kSecond;
    };
    RAWFRAME_EXPECT(kFrame(1, 1, false) && !one.holds(1) && !other.holds(1));
    RAWFRAME_EXPECT(kFrame(1, 1, true) && other.holds(1) && other.statistics().texturesUploaded == 0);
    RAWFRAME_EXPECT(kFrame(2, 1, true) && kFrame(3, 1, true));
    // The room is full, and the one that the other is to draw is the oldest but
    // for this frame's plan.
    RAWFRAME_EXPECT(kFrame(2, 3, true) && kFrame(4, 1, true) && other.holds(1));
    // What is loaded ahead takes the place of none drawn from lately, and later
    // that of one no longer named.
    const std::array<std::uint64_t, 2> kNamed = {1, 4};
    for (std::uint64_t frame = 0; frame < render::kFramesAtRest; ++frame) {
        RAWFRAME_EXPECT(one.places() == 0);
        one.begin(share);
        one.makeRoomAhead(1, kNamed);
        one.ended(true);
    }
    one.begin(share);
    RAWFRAME_EXPECT(one.prepare(6, kImage) > 0);
    one.ended(true);
    RAWFRAME_EXPECT(other.holds(6) && other.holds(1) && other.holds(4) && one.places() == 0);
    // A reload in another shape is there in the next frame, for both, though
    // both want it: one that asked sooner still draws the old one with it.
    const auto kWide = kSquare(2);
    images = {kImage, kWide};
    RAWFRAME_EXPECT(kFrame(1, 1, true) && one.image(1) == kImage && other.image(1) == kImage);
    images = {kWide, kWide};
    RAWFRAME_EXPECT(kFrame(1, 1, true) && one.image(1) == kWide && other.image(1) == kWide);
    one.plan({{.id = 1}}, {}, kGiven);
    one.settle(share);
    one.begin(share);
    RAWFRAME_EXPECT(one.choose(1, kImage) && one.image(1) == kImage);
    one.ended(true);
    // One that the first has only begun to write is not taken from it.
    images = {kSquare(64), kWide};
    share = render::UploadShare{std::uint64_t{1} << 12U};
    RAWFRAME_EXPECT(!kFrame(7, 7, true) && !one.holds(7));
    images = {kWide, kWide};
    share = render::UploadShare{std::uint64_t{1} << 20U};
    RAWFRAME_EXPECT(kFrame(7, 7, true) && other.image(7) == kWide);
    // Nor is a revision that the first writes over some frames, by one that
    // still asks for the old one: it takes the old one's place once whole.
    images = {kSquare(64), nullptr};
    images[1] = images[0];
    RAWFRAME_EXPECT(kFrame(8, 8, true));
    images[0] = kSquare(64);
    const std::uint64_t kReplaced = one.statistics().texturesReplaced;
    for (int frame = 0; frame < 4; ++frame) {
        share = render::UploadShare{std::uint64_t{1} << 12U};
        RAWFRAME_EXPECT(kFrame(8, 8, true));
    }
    RAWFRAME_EXPECT(one.statistics().texturesReplaced == kReplaced + 1);
}

// What gets none of a frame's uploads is not made in it, and keeps its place
// among those drawn from: a small one past the most is not drawn for a large
// one that waits.
RAWFRAME_TEST(ATextureIsMadeInTheFrameThatBeginsToUploadIt) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    auto textures = render::DeviceTextures::create(*kDevice, {.maximumTextures = 2, .beside = 1});
    RAWFRAME_EXPECT(textures.has_value());
    if (!textures.has_value()) {
        return;
    }
    const std::array kImages = {picture(256, std::byte{1}), picture(256, std::byte{2}), picture(1, std::byte{3})};
    const render::TextureGiven kGiven = [&](std::uint64_t id) {
        return kImages[id - 1];
    };
    // The small one, which finds no place, lies beside them with its four bytes.
    constexpr std::uint64_t kLarge = 256 * 256 * 4;
    // Room for the first, and past it for the small one but no row of the second.
    const std::uint64_t kOnce = render::textureUploadBytes(1024, 256) + render::textureUploadBytes(4, 1);
    const auto kFrame = [&] {
        render::UploadShare share{kOnce};
        (*textures)->plan({{.id = 1, .size = 3}, {.id = 2, .size = 2}, {.id = 3, .size = 1}}, {}, kGiven);
        (*textures)->settle(share);
        (*textures)->begin(share);
        const std::array kDrawn = {
            (*textures)->choose(3, kImages[2]), (*textures)->choose(1, kImages[0]), (*textures)->choose(2, kImages[1])};
        (*textures)->ended(true);
        return kDrawn;
    };
    RAWFRAME_EXPECT((kFrame() == std::array{false, true, false}) && (*textures)->bytes() == kLarge + 4);
    RAWFRAME_EXPECT((kFrame() == std::array{false, true, true}) && (*textures)->bytes() == (2 * kLarge) + 4);
}

// A texture of each block-compressed format is drawn where the device
// samples it, and otherwise refused and said once.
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
    render::UploadShare share{0};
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
        share = render::UploadShare{std::uint64_t{1} << 20U};
        held.begin(share);
        RAWFRAME_EXPECT(held.choose(id, kImage) == kSampled);
        // Asked again, it is not said again.
        RAWFRAME_EXPECT(held.choose(id, kImage) == kSampled);
        const std::vector<render::RefusedTexture> kSaid = held.refused();
        const render::RefusedTexture kExpected{.id = id, .format = kFormat};
        RAWFRAME_EXPECT(kSampled ? kSaid.empty() : (kSaid.size() == 1 && kSaid[0] == kExpected));
        refused += kSampled ? 0 : 1;
        // Sides that end within a block are refused where the format is not.
        texture::Texture odd{.format = kFormat};
        odd.levels.push_back({.width = 6, .height = 4, .bytes = std::vector<std::byte>(2 * 16)});
        const auto kEndsWithin = std::make_shared<const texture::Texture>(std::move(odd));
        RAWFRAME_EXPECT(!held.choose(id + 50, kEndsWithin) && held.refusedNow(id + 50) && !held.refusedNow(id + 60));
        // And no room is made for them ahead.
        RAWFRAME_EXPECT(!held.couldHold(id + 60, kEndsWithin) && held.prepare(id + 60, kEndsWithin) == 0);
        const std::vector<render::RefusedTexture> kOdd = held.refused();
        const render::RefusedTexture kNoBlocks{.id = id + 50, .format = kFormat, .notMade = kSampled};
        RAWFRAME_EXPECT(kOdd.size() == 1 && kOdd[0] == kNoBlocks);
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

RAWFRAME_TEST(AWriteIsCountedAsTheDeviceTakesIt) {
    // A buffer's at a boundary of 512 bytes, a texture's rows at a pitch of
    // 256: a small picture takes more than it holds.
    RAWFRAME_EXPECT(render::bufferUploadBytes(0) == 0 && render::bufferUploadBytes(1) == 512 &&
                    render::bufferUploadBytes(512) == 512 && render::bufferUploadBytes(513) == 1024);
    RAWFRAME_EXPECT(render::textureUploadBytes(256, 64) == std::uint64_t{64} * 256 &&
                    render::textureUploadBytes(4, 1) == 512 && render::textureUploadBytes(260, 3) == 1536);
    std::uint64_t taken = 0;
    for (std::uint32_t side = 64; side > 0; side /= 2) {
        taken += render::textureUploadBytes(std::uint64_t{side} * 4, side);
    }
    RAWFRAME_EXPECT(taken == 32768);
    // And as many rows as fit take no more than there is.
    for (const std::uint64_t kBytes :
         {std::uint64_t{0}, std::uint64_t{511}, std::uint64_t{5000}, std::uint64_t{70000}}) {
        for (const std::uint64_t kRow : {std::uint64_t{4}, std::uint64_t{256}, std::uint64_t{1000}}) {
            const std::uint64_t kRows = render::rowsUploadedIn(kBytes, kRow);
            RAWFRAME_EXPECT((kRows == 0 || render::textureUploadBytes(kRow, kRows) <= kBytes) &&
                            render::textureUploadBytes(kRow, kRows + 2) > kBytes);
        }
    }
}

RAWFRAME_TEST(ThoseWhoDrawInAFrameShareItsUploads) {
    constexpr std::uint64_t kTotal = 16000;
    render::UploadBudget budget;
    int first = 0;
    int second = 0;
    int third = 0;
    // An eighth is kept to spare; the first to ask has the rest, and one
    // that finds none waits.
    budget.begin(kTotal);
    render::UploadShare one = budget.share(&first);
    RAWFRAME_EXPECT(one.left() == 14000);
    one.take(14000);
    one.waits();
    render::UploadShare two = budget.share(&second);
    RAWFRAME_EXPECT(one.left() == 0 && two.left() == 0);
    two.waits();
    // In the next frame the two that wait have a half each, and what the
    // first leaves is the second's.
    budget.begin(kTotal);
    one = budget.share(&first);
    RAWFRAME_EXPECT(one.left() == 7000);
    one.take(1000);
    two = budget.share(&second);
    RAWFRAME_EXPECT(two.left() == 13000);
    // One with a limit of its own has no more than that.
    two.take(500);
    RAWFRAME_EXPECT(budget.share(&third, 2000).left() == 2000);
    // What was written and not taken from a share was not named, unless it
    // was said to be needed.
    RAWFRAME_EXPECT(budget.unnamed(9500) == 8000 && budget.unnamed(1500) == 0);
    budget.needs(5000);
    RAWFRAME_EXPECT(budget.unnamed(9500) == 3000 && budget.unnamed(6000) == 0);
    // What a frame must write is counted before the shares, and what can be
    // left out only up to half of the frame: of three who ask, the one with
    // little gets it, and the others the same, whoever comes first.
    budget.begin(kTotal);
    budget.needs(3000);
    budget.asks(9000);
    budget.asks(1000);
    budget.asks(3000);
    RAWFRAME_EXPECT(budget.eachMayWrite() == 2000);
    RAWFRAME_EXPECT(budget.share(&first).left() == kTotal - 8000 - (kTotal / 8));
    // Where all fits there is no end to a part, and only what is asked for
    // is taken from the shares.
    budget.begin(kTotal);
    budget.asks(1000);
    budget.asks(3000);
    RAWFRAME_EXPECT(budget.share(&first).left() == kTotal - 4000 - (kTotal / 8));
    RAWFRAME_EXPECT(budget.eachMayWrite() > kTotal);
    // Past everything there is nothing left, and no more is taken from it.
    budget.needs(kTotal);
    RAWFRAME_EXPECT(budget.share(&first).left() == 0);
}
