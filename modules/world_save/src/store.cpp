#include "rawframe/world_save/store.h"

#include "rawframe/base/files.h"
#include "rawframe/execution/executor.h"
#include "rawframe/world_save/errors.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <string>
#include <system_error>

#if RAWFRAME_FILE_SYSTEM

namespace rawframe::world_save {

namespace {

constexpr std::string_view kSuffix = ".rfsave";
constexpr std::size_t kMaximumSlot = 64;

std::unexpected<result::Error> failed(result::ErrorClass errorClass, SaveError error, std::string_view why) {
    return result::fail(errorClass, kSaveDomain, code(error), why);
}

result::Status checkSlot(std::string_view slot) {
    const bool kValid = !slot.empty() && slot.size() <= kMaximumSlot && std::ranges::all_of(slot, [](char character) {
        return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == '_' ||
               character == '-';
    });
    if (!kValid) {
        return failed(result::ErrorClass::InvalidArgument,
                      SaveError::InvalidSlot,
                      "a save slot is 1 to 64 of a-z, 0-9, _, and -");
    }
    return {};
}

std::unexpected<result::Error> gone(const std::filesystem::path& directory, std::error_code why) {
    return std::unexpected{failed(result::ErrorClass::Unavailable,
                                  SaveError::StorageFailed,
                                  "the directory of the saves is not there: nothing is read or kept until it is back")
                               .error()
                               .withContext("directory", directory.string())
                               .withContext("why", why ? why.message() : std::string{"not found"})};
}

/// Of the open that failed last: whether the directory was there and the file was
/// not. Windows alone tells that apart by itself.
bool fileAloneIsMissing() noexcept {
#if defined(_WIN32)
    constexpr unsigned long kFileNotFound = 2;
    unsigned long why = 0;
    return _get_doserrno(&why) == 0 && why == kFileNotFound;
#else
    return errno == ENOENT;
#endif
}

} // namespace

result::Result<std::error_code> DirectorySaveStore::hold(std::string_view slot) {
    RAWFRAME_TRY(execution::requireBlockingAllowed());
    RAWFRAME_TRY(checkSlot(slot));
    base::FileLock& lock = held_.emplace_back(directory_ / (std::string{slot} + ".lock"), true);
    const base::Holder kHolder = lock.holder();
    if (kHolder == base::Holder::This) {
        return std::error_code{};
    }
    const std::error_code kWhy = lock.why();
    held_.pop_back();
    if (kHolder == base::Holder::Another) {
        return failed(result::ErrorClass::Unavailable,
                      SaveError::InUse,
                      "another server has this save: stop it, or give this one a save.slot of its own");
    }
    return kWhy;
}

result::Result<bool> DirectorySaveStore::open(bool expected) {
    RAWFRAME_TRY(execution::requireBlockingAllowed());
    std::error_code made;
    if (!expected) {
        std::filesystem::create_directories(directory_, made);
    }
    std::error_code error;
    if (!std::filesystem::is_directory(directory_, error)) {
        return gone(directory_, made ? made : error);
    }
    bool any = false;
    for (std::filesystem::directory_iterator each{directory_, error};
         !any && !error && each != std::filesystem::directory_iterator{};
         each.increment(error)) {
        any = each->path().extension() == kSuffix;
    }
    if (expected && !any) {
        return std::unexpected{
            failed(result::ErrorClass::FailedPrecondition,
                   SaveError::Absent,
                   "save.expected is set and save.directory holds no save: its disk may not be there "
                   "yet")
                .error()
                .withContext("directory", directory_.string())};
    }
    return any;
}

result::Result<std::vector<std::byte>> DirectorySaveStore::load(std::string_view slot, std::size_t maximumBytes) {
    RAWFRAME_TRY(execution::requireBlockingAllowed());
    RAWFRAME_TRY(checkSlot(slot));
    const std::filesystem::path kPath = directory_ / (std::string{slot} + std::string{kSuffix});
    const auto kOpen = [&kPath]() -> std::FILE* {
        errno = 0;
        return std::fopen(kPath.string().c_str(), "rb");
    };
    std::FILE* file = kOpen();
    // None only where the system says so and the directory is there: of a share
    // or a drive that is gone for a while Windows says the same as of a file
    // that never was. Asked once more, as it may have come back in between.
    if (file == nullptr && errno == ENOENT) {
        std::error_code error;
        if (!std::filesystem::is_directory(directory_, error)) {
            return gone(directory_, error);
        }
        file = kOpen();
        if (file == nullptr && fileAloneIsMissing()) {
            return failed(result::ErrorClass::NotFound, SaveError::Absent, "no save is kept under this slot");
        }
    }
    if (file == nullptr) {
        // One that is there and shut, by its rights or by a program that holds
        // it, would be written over if it were taken for none.
        const int kWhy = errno;
        return std::unexpected{
            failed(result::ErrorClass::Unavailable, SaveError::StorageFailed, "a kept save cannot be opened")
                .error()
                .withContext("path", kPath.string())
                .withContext("why", std::generic_category().message(kWhy))};
    }
    std::vector<std::byte> bytes;
    std::array<std::byte, 65536> chunk{};
    std::size_t got = 0;
    while ((got = std::fread(chunk.data(), 1, chunk.size(), file)) != 0 && bytes.size() <= maximumBytes) {
        bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got));
    }
    const bool kFailed = std::ferror(file) != 0;
    std::fclose(file);
    if (kFailed) {
        return failed(result::ErrorClass::Unavailable, SaveError::StorageFailed, "a kept save cannot be read");
    }
    if (bytes.size() > maximumBytes) {
        return failed(
            result::ErrorClass::ResourceExhausted, SaveError::LimitExceeded, "a kept save is larger than its limit");
    }
    return bytes;
}

result::Status DirectorySaveStore::keep(std::string_view slot, std::span<const std::byte> bytes) {
    RAWFRAME_TRY(execution::requireBlockingAllowed());
    RAWFRAME_TRY(checkSlot(slot));
    std::error_code error;
    if (!std::filesystem::is_directory(directory_, error)) {
        return gone(directory_, error);
    }
    const std::filesystem::path kPath = directory_ / (std::string{slot} + std::string{kSuffix});
    if (!base::replaceFile(kPath, bytes)) {
        return failed(result::ErrorClass::Unavailable, SaveError::StorageFailed, "a save cannot be written");
    }
    return {};
}

} // namespace rawframe::world_save

#endif
