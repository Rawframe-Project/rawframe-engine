// The game played in the viewport: the reader of the textures its client
// shares belongs to one Play's launch, so a Play after it opens its own;
// and each Play counts its own pictures, which the shared textures and the
// start screen's tile wait for.

#include "../src/viewing.h"
#include "rawframe/base/files.h"
#include "rawframe/process/errors.h"
#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>

using namespace rawframe;

namespace {

bool required() {
    return std::getenv("RAWFRAME_REQUIRE_GPU") != nullptr;
}

std::unique_ptr<render::Device> opened() {
    auto device = render::Device::request({.adapters = render::Adapters::Any});
    if (!device.has_value()) {
        return nullptr;
    }
    for (int poll = 0; poll < 1000; ++poll) {
        const auto kOpen = (*device)->open();
        if (!kOpen.has_value()) {
            RAWFRAME_EXPECT(!required());
            std::puts("skip: no adapter");
            return nullptr;
        }
        if (*kOpen) {
            return std::move(*device);
        }
    }
    return nullptr;
}

} // namespace

// A Play after one that streamed its twelve pictures starts from none:
// its shared textures and its tile wait for twelve of its own, while the
// viewport's record still counts every picture.
RAWFRAME_TEST(EachPlayCountsItsOwnPictures) {
    studio::PlayedViewport viewport;
    for (std::uint64_t at = 0; at < studio::kSharedAfter; ++at) {
        viewport.shownOf(1);
    }
    RAWFRAME_EXPECT(viewport.picturesOf(1) == studio::kSharedAfter);
    RAWFRAME_EXPECT(viewport.picturesOf(2) == 0);
    viewport.shownOf(2);
    RAWFRAME_EXPECT(viewport.picturesOf(2) == 1 && viewport.picturesOf(1) == 0);
    RAWFRAME_EXPECT(viewport.picturesShown == studio::kSharedAfter + 1);
}

// Two Plays in a row, each one launch, as Studio counts them: each client
// describes its first generation, and the handles it names cannot be taken
// here. The second Play's launch is the first again, and still its reader
// is its own: it asks for the handles anew rather than keep the first
// Play's refusal (or, where they opened, show the first client's texture).
RAWFRAME_TEST(ASecondPlayOpensItsClientsTexturesWithAReaderOfItsOwn) {
    const auto kDevice = opened();
    if (kDevice == nullptr) {
        return;
    }
    const std::filesystem::path kDirectory = test::scratchDirectory("viewing_shared");
    std::filesystem::create_directories(kDirectory);
    const std::filesystem::path kPath = kDirectory / "shared";
    const render::SharedTexture kTexture{.driver = 1, .format = 9, .width = 64, .height = 32, .memory = 7, .id = 5};
    RAWFRAME_EXPECT(base::replaceFile(
        kPath.string(), render::bytesOf(render::SharedPictures{.generation = 1, .textures = {kTexture, kTexture}})));
    int takes = 0;
    const auto kRefusing = [&takes](std::uint64_t) -> result::Result<std::uint64_t> {
        ++takes;
        return result::fail(result::ErrorClass::FailedPrecondition,
                            process::kProcessDomain,
                            process::code(process::ProcessError::TakeFailed),
                            "not taken");
    };
    studio::PlayedViewport viewport;
    for (const std::uint64_t kPlay : {1U, 2U}) {
        viewport.keepSharedFor(kPlay, 1);
        if (!viewport.shared.has_value()) {
            viewport.shared.emplace(kPath, *kDevice, kRefusing);
        }
        viewport.shared->follow();
        RAWFRAME_EXPECT(takes == static_cast<int>(kPlay));
        RAWFRAME_EXPECT(!viewport.shared->refused().empty() && !viewport.shared->shown().has_value());
        // The same Play's launch keeps its reader, which does not ask again
        // for a generation it could not open.
        viewport.keepSharedFor(kPlay, 1);
        RAWFRAME_EXPECT(viewport.shared.has_value());
        for (int frame = 0; frame < 120; ++frame) {
            viewport.shared->follow();
        }
        RAWFRAME_EXPECT(takes == static_cast<int>(kPlay));
    }
    RAWFRAME_EXPECT(!std::filesystem::exists(kPath.string() + ".taken"));
    std::error_code ignored;
    std::filesystem::remove_all(kDirectory, ignored);
}
