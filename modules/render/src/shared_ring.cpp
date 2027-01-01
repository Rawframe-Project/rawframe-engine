#include "shared_ring.h"

#if RAWFRAME_FILE_SYSTEM

#include "rawframe/base/files.h"

#include <span>
#include <utility>

namespace rawframe::render {

namespace {

/// Two: one the editor shows, one this side draws the next picture into.
constexpr std::size_t kRing = 2;
/// How often the editor's note is asked for until it is there.
constexpr std::uint32_t kAskEvery = 30;

} // namespace

SharedRing::SharedRing(std::filesystem::path path) noexcept
    : path_(std::move(path)), takenPath_(path_.string() + ".taken") {
}

bool SharedRing::ensure(Device& device, std::uint32_t width, std::uint32_t height) {
    if (!refused_.empty()) {
        return false;
    }
    if (!keys_.empty() && width == width_ && height == height_) {
        return true;
    }
    close(device);
    if (!device.adapter().has_value() || !device.adapter()->sharedTextures) {
        refused_ = "the adapter shares no textures";
        return false;
    }
    SharedPictures made{.generation = pictures_.generation + 1, .textures = {}};
    for (std::size_t each = 0; each < kRing; ++each) {
        auto key = device.share(width, height);
        if (!key.has_value()) {
            refused_ = std::string{key.error().description()};
            break;
        }
        keys_.push_back(*key);
        auto described = device.describe(*key);
        if (!described.has_value()) {
            refused_ = std::string{described.error().description()};
            break;
        }
        made.textures.push_back(*described);
    }
    pictures_ = std::move(made);
    handlesHeld_ = true;
    if (refused_.empty()) {
        const std::vector<std::byte> kBytes = bytesOf(pictures_);
        if (!base::replaceFile(path_, kBytes)) {
            refused_ = "the shared pictures could not be described in their file";
        }
    }
    if (!refused_.empty()) {
        close(device);
        return false;
    }
    width_ = width;
    height_ = height;
    taken_ = false;
    asked_ = 0;
    return true;
}

std::optional<std::uint64_t> SharedRing::next(Device& device) const noexcept {
    for (const std::uint64_t kKey : keys_) {
        if (device.sharedReady(kKey)) {
            return kKey;
        }
    }
    return std::nullopt;
}

bool SharedRing::taken() {
    if (taken_ || keys_.empty() || asked_++ % kAskEvery != 0) {
        return taken_;
    }
    const std::optional<std::string> kNote = base::readWholeFile(takenPath_, std::size_t{1} << 20U);
    if (kNote.has_value() && takenOf(std::as_bytes(std::span{kNote->data(), kNote->size()})) == pictures_.generation) {
        taken_ = true;
        closeHandles();
    }
    return taken_;
}

void SharedRing::close(Device& device) noexcept {
    for (const std::uint64_t kKey : keys_) {
        device.abandon(kKey);
    }
    keys_.clear();
    closeHandles();
    width_ = 0;
    height_ = 0;
}

void SharedRing::closeHandles() noexcept {
    if (!handlesHeld_) {
        return;
    }
    handlesHeld_ = false;
    for (const SharedTexture& kEach : pictures_.textures) {
        render::closeHandles(kEach);
    }
}

} // namespace rawframe::render

#endif
