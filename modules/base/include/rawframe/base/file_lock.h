#pragma once

// One holder of a file at a time, of all the programs of this machine that ask
// this way. Where there are files (RAWFRAME_FILE_SYSTEM) only.

#include "rawframe/base/platform.h"

#if RAWFRAME_FILE_SYSTEM

#include <filesystem>

namespace rawframe::base {

/// Holds the file at `path` for as long as this lives; the system lets go of it
/// when the process ends, however it ends. The file is read, copied and written
/// meanwhile as ever.
class FileLock {
public:
    /// With `make`, the file is made where there is none, empty, and stays.
    explicit FileLock(const std::filesystem::path& path, bool make = false) noexcept;
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    /// Whether this one has it, asking again where another held it. Where the
    /// file cannot be opened or the file system has no locks nobody is known to
    /// have it, and this one is said to.
    [[nodiscard]] bool held() noexcept;
    /// Lets the next one have it.
    void release() noexcept;

private:
#if defined(_WIN32)
    void* file_ = nullptr;
    bool locked_ = false;
#else
    int file_ = -1;
#endif
};

} // namespace rawframe::base

#endif
