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
    if (file_ == nullptr) {
        why_ = {static_cast<int>(::GetLastError()), std::system_category()};
    }
}

Holder FileLock::holder() noexcept {
    if (file_ == nullptr || locked_) {
        return locked_ ? Holder::This : Holder::Unknown;
    }
    // A byte far past the file's end: a locked one could be read by nobody else.
    OVERLAPPED where{};
    where.OffsetHigh = 0x7FFFFFFF;
    locked_ = ::LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &where) != FALSE;
    if (locked_) {
        return Holder::This;
    }
    const DWORD kFailed = ::GetLastError();
    if (kFailed == ERROR_LOCK_VIOLATION) {
        return Holder::Another;
    }
    why_ = {static_cast<int>(kFailed), std::system_category()};
    return Holder::Unknown;
}

void FileLock::release() noexcept {
    if (file_ != nullptr) {
        ::CloseHandle(file_);
        file_ = nullptr;
        locked_ = false;
    }
}

#else

FileLock::FileLock(const std::filesystem::path& path, bool make) noexcept
    : file_(::open(path.c_str(), (make ? O_RDWR | O_CREAT : O_RDONLY) | O_CLOEXEC, 0644)) {
    if (file_ >= 0) {
        return;
    }
    why_ = {errno, std::generic_category()};
    // One that is there and another user's: why it cannot be made says more than
    // that it is not there.
    if (make) {
        file_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    }
}

Holder FileLock::holder() noexcept {
    if (file_ < 0) {
        return Holder::Unknown;
    }
    if (::flock(file_, LOCK_EX | LOCK_NB) == 0) {
        return Holder::This;
    }
    if (errno == EWOULDBLOCK) {
        return Holder::Another;
    }
    why_ = {errno, std::generic_category()};
    return Holder::Unknown;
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
