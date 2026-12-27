#include "film.h"

#if RAWFRAME_FILE_SYSTEM

#include "rawframe/composition/errors.h"
#include "rawframe/render/capture.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <system_error>
#include <utility>

namespace rawframe::render {

result::Result<Film> Film::into(std::filesystem::path folder, std::uint64_t skipped) {
    std::error_code failed;
    std::filesystem::create_directories(folder, failed);
    if (failed || !std::filesystem::is_empty(folder, failed) || failed) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            composition::kCompositionDomain,
                            code(composition::CompositionError::BadConfiguration),
                            "render.film names a folder that is empty, or one that can be made");
    }
    return Film{std::move(folder), skipped};
}

result::Status Film::begin(execution::MonotonicInstant now, bool begun) {
    const bool kBegins = !std::exchange(begun_, begun) && begun;
    if (begun && !kBegins && !holds_ && !picture_.has_value()) {
        return result::fail(result::ErrorClass::Unavailable,
                            composition::kCompositionDomain,
                            code(composition::CompositionError::BadConfiguration),
                            "nothing draws the pictures of the film");
    }
    const bool kTaken = !holds_ && begun_ && picture_.has_value();
    if (said_.making || (said_.things > 0 && said_.come != come_) || !holds_ || kBegins) {
        since_ = now;
    }
    come_ = said_.come;
    const bool kLacked = std::exchange(said_, {}).things > 0;
    const std::optional<Picture> kPicture = std::exchange(picture_, std::nullopt);
    if (!kTaken) {
        return {};
    }
    if (skipped_ > 0) {
        --skipped_;
        return {};
    }
    std::array<char, 24> name{};
    std::snprintf(name.data(), name.size(), "%06llu.tga", static_cast<unsigned long long>(written_));
    const std::vector<std::byte> kImage = tgaOf(kPicture->pixels, kPicture->width, kPicture->height);
    std::ofstream file{folder_ / name.data(), std::ios::binary};
    file.write(reinterpret_cast<const char*>(kImage.data()), static_cast<std::streamsize>(kImage.size()));
    file.close();
    if (!file) {
        return result::fail(result::ErrorClass::ResourceExhausted,
                            composition::kCompositionDomain,
                            code(composition::CompositionError::BadConfiguration),
                            "a picture of the film could not be written");
    }
    ++written_;
    lacking_ += kLacked ? 1 : 0;
    return {};
}

void Film::lacks(const Lacking& lacking) noexcept {
    said_.come += lacking.come;
    if (lacking.worlds) {
        return;
    }
    said_.things += lacking.things;
    said_.making = said_.making || (lacking.making && lacking.things > 0);
}

void Film::take(std::uint32_t width, std::uint32_t height, std::vector<std::byte> pixels) noexcept {
    picture_ = Picture{.width = width, .height = height, .pixels = std::move(pixels)};
}

bool Film::holds(execution::MonotonicInstant now) noexcept {
    // What came may be drawn from the next picture on alone.
    const bool kWhole = said_.things == 0 && said_.come == come_ && picture_.has_value();
    // How long the loading waits is its own to say.
    holds_ = begun_ ? !kWhole && now - since_.value_or(now) < Loading::kLongestForNothing : said_.things > 0;
    return holds_;
}

} // namespace rawframe::render

#endif
