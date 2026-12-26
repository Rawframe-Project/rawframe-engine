#include "one_start.h"

#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file.
#include <array>
#include <system_error>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace rawframe::play {

#if defined(_WIN32)

OneStart::OneStart(const std::filesystem::path& configuration) noexcept {
    const HANDLE kFile = ::CreateFileW(configuration.c_str(),
                                       GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr,
                                       OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL,
                                       nullptr);
    file_ = kFile == INVALID_HANDLE_VALUE ? nullptr : kFile;
}

OneStart::~OneStart() {
    release();
}

bool OneStart::held() noexcept {
    if (file_ == nullptr || locked_) {
        return true;
    }
    // A byte far past the file's end: a locked one could be read by nobody else.
    OVERLAPPED where{};
    where.OffsetHigh = 0x7FFFFFFF;
    locked_ = ::LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &where) != FALSE;
    return locked_ || ::GetLastError() != ERROR_LOCK_VIOLATION;
}

void OneStart::release() noexcept {
    if (file_ != nullptr) {
        ::CloseHandle(file_);
        file_ = nullptr;
    }
}

namespace {

struct Sought {
    const std::filesystem::path* client = nullptr;
    HWND window = nullptr;
};

/// Stops at the first window with a title that the client's program has: Windows
/// puts some of its own, which have none, into a program that takes text.
BOOL CALLBACK look(HWND window, LPARAM given) {
    auto& sought = *reinterpret_cast<Sought*>(given);
    if (::IsWindowVisible(window) == FALSE || ::GetWindow(window, GW_OWNER) != nullptr ||
        ::GetWindowTextLengthW(window) == 0) {
        return TRUE;
    }
    DWORD process = 0;
    ::GetWindowThreadProcessId(window, &process);
    const HANDLE kProcess = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (kProcess == nullptr) {
        return TRUE;
    }
    std::array<wchar_t, 1024> name{};
    DWORD size = static_cast<DWORD>(name.size());
    const BOOL kNamed = ::QueryFullProcessImageNameW(kProcess, 0, name.data(), &size);
    ::CloseHandle(kProcess);
    std::error_code error;
    if (kNamed == FALSE || !std::filesystem::equivalent(*sought.client, name.data(), error)) {
        return TRUE;
    }
    sought.window = window;
    return FALSE;
}

} // namespace

bool bringForward(const std::filesystem::path& client) noexcept {
    Sought sought{.client = &client};
    ::EnumWindows(&look, reinterpret_cast<LPARAM>(&sought));
    if (sought.window == nullptr) {
        return false;
    }
    if (::IsIconic(sought.window) != FALSE) {
        ::ShowWindow(sought.window, SW_RESTORE);
    }
    ::SetForegroundWindow(sought.window);
    return true;
}

#else

OneStart::OneStart(const std::filesystem::path& configuration) noexcept
    : file_(::open(configuration.c_str(), O_RDONLY | O_CLOEXEC)) {
}

OneStart::~OneStart() {
    release();
}

bool OneStart::held() noexcept {
    return file_ < 0 || ::flock(file_, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK;
}

void OneStart::release() noexcept {
    if (file_ >= 0) {
        ::close(file_);
        file_ = -1;
    }
}

bool bringForward(const std::filesystem::path& /*client*/) noexcept {
    return false;
}

#endif

} // namespace rawframe::play
