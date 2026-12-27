#include "rawframe/base/file_lock.h"

#if RAWFRAME_FILE_SYSTEM

#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file.
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace rawframe::base {

FileLock::~FileLock() {
    release();
}

#if defined(_WIN32)

FileLock::FileLock(const std::filesystem::path& path, bool make) noexcept {
    const HANDLE kFile = ::CreateFileW(path.c_str(),
                                       GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr,
                                       make ? OPEN_ALWAYS : OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL,
                                       nullptr);
    file_ = kFile == INVALID_HANDLE_VALUE ? nullptr : kFile;
}

bool FileLock::held() noexcept {
    if (file_ == nullptr || locked_) {
        return true;
    }
    // A byte far past the file's end: a locked one could be read by nobody else.
    OVERLAPPED where{};
    where.OffsetHigh = 0x7FFFFFFF;
    locked_ = ::LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &where) != FALSE;
    return locked_ || ::GetLastError() != ERROR_LOCK_VIOLATION;
}

void FileLock::release() noexcept {
    if (file_ != nullptr) {
        ::CloseHandle(file_);
        file_ = nullptr;
    }
}

#else

FileLock::FileLock(const std::filesystem::path& path, bool make) noexcept
    : file_(::open(path.c_str(), O_RDONLY | O_CLOEXEC | (make ? O_CREAT : 0), 0644)) {
}

bool FileLock::held() noexcept {
    return file_ < 0 || ::flock(file_, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK;
}

void FileLock::release() noexcept {
    if (file_ >= 0) {
        ::close(file_);
        file_ = -1;
    }
}

#endif

} // namespace rawframe::base

#endif
