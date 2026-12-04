#pragma once

// A frame's pixels as a file an image tool opens: what a drawing
// participant writes when asked to capture what it drew, for eyes and
// tools, never on a frame's path.

#include "rawframe/base/platform.h"
#include "rawframe/render/device.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include "rawframe/base/mapped.h"
#include "rawframe/result/result.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#endif

namespace rawframe::render {

/// Pixels, RGBA8 rows top first, as an uncompressed TGA image: the simplest
/// file every image tool opens.
[[nodiscard]] std::vector<std::byte>
tgaOf(std::span<const std::byte> pixels, std::uint32_t width, std::uint32_t height);

/// A picture streamed to another process: what `render.stream`
/// writes each picture read back as, and an editor reads to show it.
struct StreamedPicture {
    /// Counts up from one with each picture written.
    std::uint64_t sequence = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    /// RGBA8, rows top first.
    std::vector<std::byte> pixels;
};

/// `picture` as a stream file: `rfpic1`, two bytes of nought, then the
/// sequence, width, and height little-endian, then the pixels.
[[nodiscard]] std::vector<std::byte> streamedOf(const StreamedPicture& picture);

/// The picture a stream file holds; none for bytes that are not one whole
/// (a header that does not read, a size past 8192 pixels a side, or pixels
/// of another count), as a reader that came while it was written may find.
[[nodiscard]] std::optional<StreamedPicture> streamedFrom(std::span<const std::byte> bytes);

/// The textures a client shares its pictures through (`render.share`), as
/// it describes them to the editor that shows them: a generation, new each
/// time the textures are made anew (at another size), and each texture,
/// which the client places a picture into in its turn and hands over.
struct SharedPictures {
    std::uint64_t generation = 0;
    std::vector<SharedTexture> textures;
    friend bool operator==(const SharedPictures&, const SharedPictures&) noexcept = default;
};
/// The most textures one generation holds.
inline constexpr std::size_t kSharedPicturesMost = 4;
/// `pictures` as their file: `rfring1`, a byte of nought, the generation,
/// the count of textures and four bytes of nought, little-endian, then each
/// texture as `bytesOf` writes it.
[[nodiscard]] std::vector<std::byte> bytesOf(const SharedPictures& pictures);
/// The pictures a file describes; none for bytes that are not one whole,
/// or a count of none or past `kSharedPicturesMost`.
[[nodiscard]] std::optional<SharedPictures> sharedPicturesOf(std::span<const std::byte> bytes) noexcept;
/// What the editor writes beside them (`render.share` with `.taken`
/// after it) once it has opened every texture of a generation, and only
/// then: `rftake1`, a byte of nought, and the generation; the client then
/// closes its handles and streams no more, so a generation the editor
/// could not open keeps the stream.
[[nodiscard]] std::vector<std::byte> takenBytesOf(std::uint64_t generation);
/// The generation such bytes name; none for bytes that are not one whole.
[[nodiscard]] std::optional<std::uint64_t> takenOf(std::span<const std::byte> bytes) noexcept;

#if RAWFRAME_FILE_SYSTEM

/// Pictures streamed through one file written in place, as
/// `render.stream` streams them: made once at a capacity and mapped by its
/// writer and its reader, so a picture costs neither a file made, moved, and
/// closed nor one read, which Windows' real-time protection scanned each
/// time (0.8 ms a 4 MB picture written in place against 4.8 ms, and its
/// scan's 6 ms gone). Its header is streamedOf's, but the two bytes after
/// the mark: the first set while a picture is written, the second once the
/// file is given up for a larger one in its place; then the sequence,
/// width, and height, and the pixels, with room past them.
class PictureStreamWriter {
public:
    explicit PictureStreamWriter(std::filesystem::path path) noexcept : path_{std::move(path)} {
    }

    /// `pixels`, `width` by `height`, written as the stream's next picture;
    /// whether it was. A picture past the file's room is written into a
    /// file made larger, put in its place, and the old one given up.
    [[nodiscard]] bool write(std::uint32_t width, std::uint32_t height, std::span<const std::byte> pixels);

    /// The pictures written, the last one's sequence.
    [[nodiscard]] std::uint64_t written() const noexcept {
        return sequence_;
    }

private:
    std::filesystem::path path_;
    std::optional<base::MappedFile> file_;
    std::uint64_t sequence_ = 0;
};

/// The reader's side: each picture once, whole, never one being written.
class PictureStreamReader {
public:
    explicit PictureStreamReader(std::filesystem::path path) noexcept : path_{std::move(path)} {
    }

    /// The newest picture since the last one taken, none while there is no
    /// newer whole one. A file given up, or one unchanged for a second (its
    /// writer may have started again), is opened again from its path.
    [[nodiscard]] std::optional<StreamedPicture> next();

private:
    std::filesystem::path path_;
    std::optional<base::MappedFile> file_;
    std::uint64_t taken_ = 0;
    std::chrono::steady_clock::time_point changed_{};
};

/// The editor's side of a client's shared pictures (`render.share`): the
/// file followed, each new generation opened on the editor's device, and
/// the newest picture given shown, the one shown before given back.
/// Everything the file says is the client's word: each handle it names is
/// taken into this process through `take` and the texture opened only from
/// what that returns, never from the numbers written, as Maul RHI checks a
/// handle's kind and not whose it is. A generation refused anywhere is left
/// for good, its pictures shown through the stream instead.
class SharedPicturesReader {
public:
    /// Takes a handle the client holds, numbered as it numbers it, into this
    /// process as a new one of its own: `process::Child::takeHandle` on the
    /// client the editor started.
    using Take = std::function<result::Result<std::uint64_t>(std::uint64_t)>;

    /// Follows the file at `path` on `device`, which must outlive it; the
    /// note that a generation was taken is written beside it, `.taken`
    /// after it, and means this side opened both its textures: it is
    /// written only once every texture of the generation has opened.
    SharedPicturesReader(std::filesystem::path path, Device& device, Take take) noexcept;
    SharedPicturesReader(const SharedPicturesReader&) = delete;
    SharedPicturesReader& operator=(const SharedPicturesReader&) = delete;
    /// Abandons the textures opened.
    ~SharedPicturesReader();

    /// Once an iteration, never waiting: the file read every 60th time, a
    /// new generation opened and noted, and a texture newly given made the
    /// one shown, the one shown before handed back by the next frame.
    void follow();

    /// The texture shown, by its key on the device and its size; none
    /// before one is given.
    struct Shown {
        std::uint64_t texture = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };
    [[nodiscard]] std::optional<Shown> shown() const noexcept;
    /// The generation open, 0 for none; the pictures shown; and why the
    /// last generation refused was, empty for none.
    [[nodiscard]] std::uint64_t generation() const noexcept {
        return generation_;
    }
    [[nodiscard]] std::uint64_t given() const noexcept {
        return given_;
    }
    [[nodiscard]] const std::string& refused() const noexcept {
        return refused_;
    }

private:
    void open(const SharedPictures& pictures);
    void close() noexcept;

    std::filesystem::path path_;
    Device* device_ = nullptr;
    Take take_;
    std::vector<std::uint64_t> keys_;
    std::optional<std::uint64_t> shown_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::uint64_t generation_ = 0;
    std::uint64_t refusedGeneration_ = 0;
    std::uint64_t given_ = 0;
    std::uint64_t asked_ = 0;
    std::string refused_;
};

#endif

} // namespace rawframe::render
