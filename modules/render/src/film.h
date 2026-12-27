#pragma once

// A game's film (`render.film`): which pictures it takes, and when the time of a
// stepped Host waits for one.

#include "rawframe/base/platform.h"

#if RAWFRAME_FILE_SYSTEM

#include "rawframe/execution/time.h"
#include "rawframe/render/loading.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace rawframe::render {

/// The pictures of one film, one for each step of the Host's time once the
/// loading is over. One that lacks something, or for which more came as it was
/// made, is made again while the time stands, until it is whole or nothing has come
/// for `Loading::kLongestForNothing` of the machine's time: it is taken as it is
/// then, and counted.
class Film {
public:
    /// Into `folder`, made if it is not there; one with anything in it is
    /// refused, as an older, longer film would go on after this one's end. The
    /// first `skipped` pictures are waited for as the others and not written.
    [[nodiscard]] static result::Result<Film> into(std::filesystem::path folder, std::uint64_t skipped);

    /// Begins an iteration at `now` on the machine's clock: writes the picture
    /// of the one before, unless the time stood for it or the film had not
    /// begun, as `begun` says. Fails where a picture could not be written, and where
    /// none was made for as long as is waited for one.
    [[nodiscard]] result::Status begin(execution::MonotonicInstant now, bool begun);
    /// Something this iteration's picture lacks.
    void lacks(const Lacking& lacking) noexcept;
    /// This iteration's picture, RGBA8 rows top first.
    void take(std::uint32_t width, std::uint32_t height, std::vector<std::byte> pixels) noexcept;
    /// Whether the time is to stand after this iteration.
    [[nodiscard]] bool holds(execution::MonotonicInstant now) noexcept;

    /// The pictures written, and those of them that lacked something.
    [[nodiscard]] std::uint64_t written() const noexcept {
        return written_;
    }
    [[nodiscard]] std::uint64_t lacking() const noexcept {
        return lacking_;
    }

private:
    Film(std::filesystem::path folder, std::uint64_t skipped) noexcept : folder_(std::move(folder)), skipped_(skipped) {
    }

    struct Picture {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::vector<std::byte> pixels;
    };

    std::filesystem::path folder_;
    std::uint64_t skipped_ = 0;
    bool begun_ = false;
    std::optional<Picture> picture_;
    /// What this iteration's picture lacks, but for what the World brings, and
    /// what had come by the one before.
    Lacking said_;
    std::uint64_t come_ = 0;
    /// Whether the time stands, and since when nothing came.
    bool holds_ = false;
    std::optional<execution::MonotonicInstant> since_;
    std::uint64_t written_ = 0;
    std::uint64_t lacking_ = 0;
};

} // namespace rawframe::render

#endif
