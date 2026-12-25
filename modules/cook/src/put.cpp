#include "put.h"

#include "rawframe/base/secure_random.h"

#include <chrono>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace rawframe::cook {

namespace {

constexpr std::string_view kPart = ".part";
constexpr std::chrono::hours kAbandoned{1};

} // namespace

bool put(const std::filesystem::path& path, std::initializer_list<std::span<const std::byte>> pieces) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    const std::filesystem::path kBeside =
        path.string() + "." + std::to_string(base::secureRandomWord()) + std::string{kPart};
    std::ofstream file{kBeside, std::ios::binary | std::ios::trunc};
    for (const std::span<const std::byte> kPiece : pieces) {
        file.write(reinterpret_cast<const char*>(kPiece.data()), static_cast<std::streamsize>(kPiece.size()));
    }
    // Closed before it is asked: a full disk may refuse only the last of it.
    file.close();
    if (file) {
        std::filesystem::rename(kBeside, path, error);
        if (!error) {
            return true;
        }
    }
    std::filesystem::remove(kBeside, error);
    return false;
}

void clearParts(const std::filesystem::path& directory) {
    std::error_code ended;
    for (std::filesystem::directory_iterator each{directory, ended};
         !ended && each != std::filesystem::directory_iterator{};
         each.increment(ended)) {
        if (each->path().extension() == kPart && abandoned(each->path())) {
            std::error_code ignored;
            std::filesystem::remove(each->path(), ignored);
        }
    }
}

void markUsed(const std::filesystem::path& path) noexcept {
    std::error_code ignored;
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), ignored);
}

bool abandoned(const std::filesystem::path& path) noexcept {
    std::error_code untimed;
    const auto kWritten = std::filesystem::last_write_time(path, untimed);
    return !untimed && std::filesystem::file_time_type::clock::now() - kWritten > kAbandoned;
}

} // namespace rawframe::cook
