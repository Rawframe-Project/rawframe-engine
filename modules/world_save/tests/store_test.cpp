// The directory store: what is kept comes back, absence and bad slots are
// typed, a save over its limit is refused, and keeping again replaces
// whole.

#include "rawframe/test/scratch.h"
#include "rawframe/test/test.h"
#include "rawframe/world_save/errors.h"
#include "rawframe/world_save/store.h"

#include <filesystem>
#include <string>

using namespace rawframe;
using namespace rawframe::world_save;

namespace {

bool refusedWith(const auto& outcome, SaveError error) {
    return !outcome.has_value() && outcome.error().domain() == kSaveDomain && outcome.error().code() == code(error);
}

} // namespace

RAWFRAME_TEST(ADirectoryKeepsSavesBySlot) {
    const std::filesystem::path kDirectory = test::scratchDirectory("saves") / "slots";
    DirectorySaveStore store{kDirectory};
    // Where saves should be there already, none is an error and nothing is made.
    RAWFRAME_EXPECT(refusedWith(store.open(true), SaveError::StorageFailed) && !std::filesystem::exists(kDirectory));
    RAWFRAME_EXPECT(store.open() == false && refusedWith(store.open(true), SaveError::Absent));
    RAWFRAME_EXPECT(refusedWith(store.load("world", 1024), SaveError::Absent));
    const std::vector<std::byte> kFirst(100, std::byte{1});
    const std::vector<std::byte> kSecond(40, std::byte{2});
    RAWFRAME_EXPECT(store.keep("world", kFirst).has_value());
    RAWFRAME_EXPECT(store.load("world", 1024) == kFirst);
    RAWFRAME_EXPECT(store.open(true) == true);
    // Kept again: the new save whole, and nothing left beside it.
    RAWFRAME_EXPECT(store.keep("world", kSecond).has_value());
    RAWFRAME_EXPECT(store.load("world", 1024) == kSecond);
    RAWFRAME_EXPECT(std::distance(std::filesystem::directory_iterator{kDirectory}, {}) == 1);
    RAWFRAME_EXPECT(refusedWith(store.load("world", 39), SaveError::LimitExceeded));
    // One store at a time holds a slot, until it goes; another slot is free.
    {
        DirectorySaveStore first{kDirectory};
        RAWFRAME_EXPECT(first.hold("world") == std::error_code{} && refusedWith(store.hold("world"), SaveError::InUse));
        RAWFRAME_EXPECT(store.hold("other").has_value() && first.keep("world", kSecond).has_value());
    }
    RAWFRAME_EXPECT(store.hold("world") == std::error_code{});
    // Where nothing can be held, that is said, and no other store blamed.
    const auto kNowhere = DirectorySaveStore{kDirectory / "world.rfsave"}.hold("world");
    RAWFRAME_EXPECT(kNowhere.has_value() && *kNowhere);
    RAWFRAME_EXPECT(refusedWith(DirectorySaveStore{kDirectory / "world.rfsave"}.open(), SaveError::StorageFailed));
    // One that is there and cannot be opened, as a link to itself, or on
    // Windows a folder, is not taken for none: whoever is told of none writes
    // over it.
    std::error_code unlinked;
    std::filesystem::create_symlink("shut.rfsave", kDirectory / "shut.rfsave", unlinked);
    if (unlinked) {
        std::filesystem::create_directory(kDirectory / "shut.rfsave");
    }
    RAWFRAME_EXPECT(refusedWith(store.load("shut", 1024), SaveError::StorageFailed));
    // Slots are plain names, so none reaches outside the directory.
    for (const std::string_view kSlot : {"", "../world", "World", "a/b", "a.b"}) {
        RAWFRAME_EXPECT(refusedWith(store.keep(kSlot, kFirst), SaveError::InvalidSlot));
        RAWFRAME_EXPECT(refusedWith(store.load(kSlot, 1024), SaveError::InvalidSlot));
        RAWFRAME_EXPECT(refusedWith(store.hold(kSlot), SaveError::InvalidSlot));
    }
    // Nor is anything told of a directory that was there and is gone, as a share
    // is for a while: it may come back with every save in it.
    std::filesystem::remove_all(kDirectory.parent_path());
    RAWFRAME_EXPECT(refusedWith(store.load("world", 1024), SaveError::StorageFailed));
    RAWFRAME_EXPECT(refusedWith(store.keep("world", kFirst), SaveError::StorageFailed));
    RAWFRAME_EXPECT(!std::filesystem::exists(kDirectory));
}
