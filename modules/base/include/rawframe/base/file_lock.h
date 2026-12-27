#pragma once

// One holder of a file at a time, of all the programs of this machine that ask
// this way. Where there are files (RAWFRAME_FILE_SYSTEM) only.

#include "rawframe/base/platform.h"

#if RAWFRAME_FILE_SYSTEM

#include <filesystem>
#include <system_error>

namespace rawframe::base {

/// Who has a file, as far as the system tells.
enum class Holder {
    This,
    Another,
    /// The file could not be opened, or its file system has no such locks.
    Unknown
};

/// Holds the file at `path` for as long as this lives; the system lets go of it
/// when the process ends, however it ends. The file is read, copied and written
/// meanwhile as ever.
class FileLock {
public:
    /// With `make`, the file is made where there is none, empty, and stays. It is
    /// opened for writing then, where it may be: over NFS nothing else is locked.
    explicit FileLock(const std::filesystem::path& path, bool make = false) noexcept;
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    /// Who has it, asking again where this one has not.
    [[nodiscard]] Holder holder() noexcept;
    /// Why nobody can tell, after `holder` said Unknown.
    [[nodiscard]] std::error_code why() const noexcept {
        return why_;
    }
    /// Lets the next one have it.
    void release() noexcept;

private:
    std::error_code why_;
#if defined(_WIN32)
    void* file_ = nullptr;
    bool locked_ = false;
#else
    int file_ = -1;
#endif
};

} // namespace rawframe::base

#endif
