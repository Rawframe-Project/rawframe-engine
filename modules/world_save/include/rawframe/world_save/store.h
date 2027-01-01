#pragma once

// Where saves are kept: a store keeps a
// save's bytes under a slot name and gives them back, and knows nothing of
// what they hold. Absence and failure are typed; a store never truncates,
// and a save being kept never destroys the one kept before it until it is
// whole. Calls block, so they belong on a blocking-I/O worker or the Host
// thread, never a CPU worker.

#include "rawframe/base/file_lock.h"
#include "rawframe/base/platform.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include <deque>
#include <filesystem>
#endif

namespace rawframe::world_save {

class SaveStore {
public:
    SaveStore() = default;
    SaveStore(const SaveStore&) = delete;
    SaveStore& operator=(const SaveStore&) = delete;
    virtual ~SaveStore() = default;

    /// Holds `slot` for this store alone for as long as it lives: `in_use` where
    /// another has it. Who reads a save and writes it again later holds it first,
    /// or writes over what another kept meanwhile. Where the place it keeps saves
    /// in cannot tell, the slot is not held, and the answer is the system's error.
    [[nodiscard]] virtual result::Result<std::error_code> hold(std::string_view slot) = 0;
    /// The bytes kept under `slot`: `absent` if none are, and never where that
    /// cannot be told, `limit_exceeded` past `maximumBytes`.
    [[nodiscard]] virtual result::Result<std::vector<std::byte>> load(std::string_view slot,
                                                                      std::size_t maximumBytes) = 0;
    /// Keeps `bytes` under `slot`, replacing what was there only once they
    /// are whole.
    [[nodiscard]] virtual result::Status keep(std::string_view slot, std::span<const std::byte> bytes) = 0;
};

#if RAWFRAME_FILE_SYSTEM
/// The first-party store: one file per slot in a directory the operator
/// names, `<slot>.rfsave`. A save is written beside its file, flushed to
/// the disk, and renamed over it, so a crash leaves the old save or the new
/// one, never part of either. A slot held has a file `<slot>.lock` beside it,
/// which is empty and stays: the system lets go of it when the program ends,
/// however it ends.
class DirectorySaveStore final : public SaveStore {
public:
    explicit DirectorySaveStore(std::filesystem::path directory) noexcept : directory_(std::move(directory)) {
    }

    /// Makes the directory where there is none, once, before the store is used,
    /// and says whether it holds a save. Nothing makes it later: one that goes
    /// while the store lives is a share or a disk that is away, and one made in
    /// its place would hide what it holds. Where a save is `expected`, one that
    /// holds none is an error, and none is made.
    [[nodiscard]] result::Result<bool> open(bool expected = false);
    [[nodiscard]] result::Result<std::error_code> hold(std::string_view slot) override;
    [[nodiscard]] result::Result<std::vector<std::byte>> load(std::string_view slot, std::size_t maximumBytes) override;
    [[nodiscard]] result::Status keep(std::string_view slot, std::span<const std::byte> bytes) override;

private:
    std::filesystem::path directory_;
    std::deque<base::FileLock> held_;
};
#endif

} // namespace rawframe::world_save
