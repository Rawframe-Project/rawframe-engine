// The editor's side of a client's shared pictures: see capture.h.

#include "rawframe/render/capture.h"

#if RAWFRAME_FILE_SYSTEM

#include "rawframe/base/files.h"

#include <algorithm>

namespace rawframe::render {

namespace {

/// How often the file is read: a new generation comes as the viewport is
/// resized, and is shown through the stream until it is opened.
constexpr std::uint64_t kReadEvery = 60;

} // namespace

SharedPicturesReader::SharedPicturesReader(std::filesystem::path path, Device& device, Take take) noexcept
    : path_(std::move(path)), device_(&device), take_(std::move(take)) {
}

SharedPicturesReader::~SharedPicturesReader() {
    close();
}

void SharedPicturesReader::follow() {
    if (asked_++ % kReadEvery == 0) {
        const std::optional<std::string> kText = base::readWholeFile(path_, std::size_t{1} << 20U);
        const std::optional<SharedPictures> kPictures =
            kText.has_value() ? sharedPicturesOf(std::as_bytes(std::span{kText->data(), kText->size()})) : std::nullopt;
        if (kPictures.has_value() && kPictures->generation != generation_ &&
            kPictures->generation != refusedGeneration_) {
            open(*kPictures);
        }
    }
    // A texture this side's that is neither shown nor on its way back is a
    // newer picture: the client places one only into a texture given back,
    // and the one given back leaves this side's turn as the frame that
    // hands it over is submitted.
    for (const std::uint64_t kKey : keys_) {
        if (kKey == shown_ || std::ranges::contains(device_->handingOver(), kKey) || !device_->sharedReady(kKey)) {
            continue;
        }
        if (shown_.has_value()) {
            device_->handOver(*shown_);
        }
        shown_ = kKey;
        ++given_;
        break;
    }
}

std::optional<SharedPicturesReader::Shown> SharedPicturesReader::shown() const noexcept {
    if (!shown_.has_value()) {
        return std::nullopt;
    }
    return Shown{.texture = *shown_, .width = width_, .height = height_};
}

void SharedPicturesReader::open(const SharedPictures& pictures) {
    close();
    refused_.clear();
    for (const SharedTexture& kTheirs : pictures.textures) {
        // Only handles of this process's own, taken from the client: the
        // numbers it wrote are its own and never opened.
        SharedTexture mine = kTheirs;
        mine.memory = 0;
        mine.timeline = 0;
        auto memory = take_(kTheirs.memory);
        std::optional<result::Result<std::uint64_t>> timeline;
        if (memory.has_value()) {
            timeline.emplace(take_(kTheirs.timeline));
        }
        if (!memory.has_value() || !timeline->has_value()) {
            if (memory.has_value()) {
                mine.memory = *memory;
                closeHandles(mine);
            }
            refused_ = "a handle the client named could not be taken";
            break;
        }
        mine.memory = *memory;
        mine.timeline = **timeline;
        auto opened = device_->openShared(mine);
        closeHandles(mine);
        if (!opened.has_value()) {
            refused_ = std::string{opened.error().description()};
            break;
        }
        keys_.push_back(*opened);
        width_ = kTheirs.width;
        height_ = kTheirs.height;
    }
    // The note means this side opened both textures, every one of the
    // generation, and nothing less: the client stops streaming on it, so a
    // note for a generation only partly opened would leave no picture.
    if (refused_.empty() && !base::replaceFile(path_.string() + ".taken", takenBytesOf(pictures.generation))) {
        refused_ = "the note that the shared pictures were taken could not be written";
    }
    if (!refused_.empty()) {
        close();
        refusedGeneration_ = pictures.generation;
        return;
    }
    generation_ = pictures.generation;
}

void SharedPicturesReader::close() noexcept {
    for (const std::uint64_t kKey : keys_) {
        device_->abandon(kKey);
    }
    keys_.clear();
    shown_.reset();
    width_ = 0;
    height_ = 0;
    generation_ = 0;
}

} // namespace rawframe::render

#endif
