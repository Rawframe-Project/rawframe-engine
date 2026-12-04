#pragma once

// The textures a client shares its pictures through with the editor that
// shows them (`render.share`): two, which the client places a picture into
// in turn and hands over, the editor holding the newest it was given and
// handing the other back, so neither waits on the other.

#include "rawframe/base/platform.h"
#include "rawframe/render/capture.h"
#include "rawframe/render/device.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#if RAWFRAME_FILE_SYSTEM

#include <filesystem>

namespace rawframe::render {

class SharedRing {
public:
    /// The textures described at `path`; the editor's note that it took
    /// them beside it, `.taken` after it.
    explicit SharedRing(std::filesystem::path path) noexcept;

    SharedRing(const SharedRing&) = delete;
    SharedRing& operator=(const SharedRing&) = delete;
    ~SharedRing() = default;

    /// The ring `width` by `height` on `device`, made, or made anew at
    /// another size as a new generation, and described in its file; whether
    /// there is one. Where the device shares no textures, or making or
    /// describing one fails, there is none from then on, and `refused` says
    /// why: the pictures go on through the stream.
    [[nodiscard]] bool ensure(Device& device, std::uint32_t width, std::uint32_t height);
    /// A texture of the ring in this side's turn; none while the editor
    /// holds both.
    [[nodiscard]] std::optional<std::uint64_t> next(Device& device) const noexcept;
    /// Whether the editor has taken this generation's handles, asked of its
    /// note every 30th time until it has; once it has, this side's handles
    /// are closed.
    [[nodiscard]] bool taken();
    /// The ring's textures abandoned and its handles closed.
    void close(Device& device) noexcept;

    [[nodiscard]] std::uint64_t generation() const noexcept {
        return pictures_.generation;
    }
    /// Whether the editor took the last generation's handles.
    [[nodiscard]] bool wasTaken() const noexcept {
        return taken_;
    }
    [[nodiscard]] const std::string& refused() const noexcept {
        return refused_;
    }

private:
    void closeHandles() noexcept;

    std::filesystem::path path_;
    std::filesystem::path takenPath_;
    SharedPictures pictures_;
    std::vector<std::uint64_t> keys_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    bool handlesHeld_ = false;
    bool taken_ = false;
    std::uint32_t asked_ = 0;
    std::string refused_;
};

} // namespace rawframe::render

#endif
