#pragma once

// One start of a game at a time from one folder: its save, its settings, its
// logs and what the driver compiled for it lie there, and two would write over
// one another's. A second start brings the first one's window forward.

#include <filesystem>

namespace rawframe::play {

/// Holds the launcher's configuration file for one launcher of this machine, for
/// as long as this lives; the system lets go of it when the process ends,
/// however it ends. The file is read and copied meanwhile as ever.
class OneStart {
public:
    explicit OneStart(const std::filesystem::path& configuration) noexcept;
    ~OneStart();
    OneStart(const OneStart&) = delete;
    OneStart& operator=(const OneStart&) = delete;

    /// Whether this one has it, asking again where another launcher held it. Where
    /// the file system has no locks nobody is known to, and the game starts.
    [[nodiscard]] bool held() noexcept;
    /// Lets the next launcher have it.
    void release() noexcept;

private:
#if defined(_WIN32)
    void* file_ = nullptr;
    bool locked_ = false;
#else
    int file_ = -1;
#endif
};

/// Brings the window of the running program `client` forward; whether there was
/// one. On Windows alone: elsewhere the desktop decides which window is in front.
bool bringForward(const std::filesystem::path& client) noexcept;

} // namespace rawframe::play
