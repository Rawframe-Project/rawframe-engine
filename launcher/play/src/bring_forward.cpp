#include "bring_forward.h"

#if defined(_WIN32)
// WIN32_LEAN_AND_MEAN and NOMINMAX come from the build, for every file.
#include <array>
#include <system_error>
#include <windows.h>
#endif

namespace rawframe::play {

#if defined(_WIN32)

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

bool bringForward(const std::filesystem::path& /*client*/) noexcept {
    return false;
}

#endif

} // namespace rawframe::play
