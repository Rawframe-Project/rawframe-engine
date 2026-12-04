// A shared texture's description as it crosses between processes, and the
// handles it holds closed.

#include "rawframe/render/capture.h"
#include "rawframe/render/device.h"

#include <algorithm>
#include <array>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__unix__)
#include <unistd.h>
#endif

namespace rawframe::render {

namespace {

constexpr std::array<char, 8> kMark{'r', 'f', 's', 'h', 'r', '1', '\0', '\0'};
constexpr std::array<char, 8> kRingMark{'r', 'f', 'r', 'i', 'n', 'g', '1', '\0'};
constexpr std::array<char, 8> kTakenMark{'r', 'f', 't', 'a', 'k', 'e', '1', '\0'};
/// The mark, the driver, the adapter, format, width, height and usage, then
/// the five 64-bit fields.
constexpr std::size_t kSharedBytes = kMark.size() + 4 + 32 + 4 * 4 + 5 * 8;

void put(std::vector<std::byte>& into, std::uint64_t value, int bytes) {
    for (int at = 0; at < bytes; ++at) {
        into.push_back(static_cast<std::byte>(value >> (8U * static_cast<unsigned>(at))));
    }
}

std::uint64_t got(std::span<const std::byte> bytes, std::size_t& at, int count) noexcept {
    std::uint64_t value = 0;
    for (int each = 0; each < count; ++each) {
        value |= std::to_integer<std::uint64_t>(bytes[at++]) << (8U * static_cast<unsigned>(each));
    }
    return value;
}

bool marked(std::span<const std::byte> bytes, const std::array<char, 8>& mark) noexcept {
    return bytes.size() >= mark.size() &&
           std::ranges::equal(bytes.first(mark.size()), mark, [](std::byte held, char wanted) {
               return held == static_cast<std::byte>(wanted);
           });
}

void putMark(std::vector<std::byte>& into, const std::array<char, 8>& mark) {
    for (const char kEach : mark) {
        into.push_back(static_cast<std::byte>(kEach));
    }
}

} // namespace

std::vector<std::byte> bytesOf(const SharedPictures& pictures) {
    std::vector<std::byte> made;
    putMark(made, kRingMark);
    put(made, pictures.generation, 8);
    put(made, pictures.textures.size(), 4);
    put(made, 0, 4);
    for (const SharedTexture& kEach : pictures.textures) {
        const std::vector<std::byte> kTexture = bytesOf(kEach);
        made.insert(made.end(), kTexture.begin(), kTexture.end());
    }
    return made;
}

std::optional<SharedPictures> sharedPicturesOf(std::span<const std::byte> bytes) noexcept {
    constexpr std::size_t kHead = kRingMark.size() + 16;
    if (!marked(bytes, kRingMark) || bytes.size() < kHead) {
        return std::nullopt;
    }
    std::size_t at = kRingMark.size();
    SharedPictures made;
    made.generation = got(bytes, at, 8);
    const std::uint64_t kCount = got(bytes, at, 4);
    if (got(bytes, at, 4) != 0 || kCount == 0 || kCount > kSharedPicturesMost ||
        bytes.size() != kHead + kCount * kSharedBytes) {
        return std::nullopt;
    }
    for (std::uint64_t each = 0; each < kCount; ++each) {
        const std::optional<SharedTexture> kTexture = sharedOf(bytes.subspan(at, kSharedBytes));
        if (!kTexture.has_value()) {
            return std::nullopt;
        }
        made.textures.push_back(*kTexture);
        at += kSharedBytes;
    }
    return made;
}

std::vector<std::byte> takenBytesOf(std::uint64_t generation) {
    std::vector<std::byte> made;
    putMark(made, kTakenMark);
    put(made, generation, 8);
    return made;
}

std::optional<std::uint64_t> takenOf(std::span<const std::byte> bytes) noexcept {
    if (!marked(bytes, kTakenMark) || bytes.size() != kTakenMark.size() + 8) {
        return std::nullopt;
    }
    std::size_t at = kTakenMark.size();
    return got(bytes, at, 8);
}

std::vector<std::byte> bytesOf(const SharedTexture& shared) {
    std::vector<std::byte> made;
    made.reserve(kSharedBytes);
    for (const char kEach : kMark) {
        made.push_back(static_cast<std::byte>(kEach));
    }
    put(made, shared.driver, 4);
    for (const std::uint8_t kEach : shared.adapter) {
        made.push_back(static_cast<std::byte>(kEach));
    }
    put(made, shared.format, 4);
    put(made, shared.width, 4);
    put(made, shared.height, 4);
    put(made, shared.usage, 4);
    put(made, shared.bytes, 8);
    put(made, shared.memory, 8);
    put(made, shared.timeline, 8);
    put(made, shared.turn, 8);
    put(made, shared.id, 8);
    return made;
}

std::optional<SharedTexture> sharedOf(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() != kSharedBytes || !marked(bytes, kMark)) {
        return std::nullopt;
    }
    std::size_t at = kMark.size();
    SharedTexture made;
    made.driver = static_cast<std::uint32_t>(got(bytes, at, 4));
    for (std::uint8_t& each : made.adapter) {
        each = static_cast<std::uint8_t>(got(bytes, at, 1));
    }
    made.format = static_cast<std::uint32_t>(got(bytes, at, 4));
    made.width = static_cast<std::uint32_t>(got(bytes, at, 4));
    made.height = static_cast<std::uint32_t>(got(bytes, at, 4));
    made.usage = static_cast<std::uint32_t>(got(bytes, at, 4));
    made.bytes = got(bytes, at, 8);
    made.memory = got(bytes, at, 8);
    made.timeline = got(bytes, at, 8);
    made.turn = got(bytes, at, 8);
    made.id = got(bytes, at, 8);
    return made;
}

void closeHandles(const SharedTexture& shared) noexcept {
    for (const std::uint64_t kHandle : {shared.memory, shared.timeline}) {
#if defined(_WIN32)
        if (kHandle != 0) {
            static_cast<void>(CloseHandle(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(kHandle))));
        }
#elif defined(__APPLE__)
        if (kHandle != 0) {
            static_cast<void>(mach_port_deallocate(mach_task_self(), static_cast<mach_port_t>(kHandle)));
        }
#elif defined(__unix__) && !defined(__EMSCRIPTEN__)
        // A file descriptor: 0 is a valid one, so every value a platform
        // gives is closed; past an int's range none was given.
        if (kHandle <= static_cast<std::uint64_t>(INT32_MAX)) {
            static_cast<void>(close(static_cast<int>(kHandle)));
        }
#else
        static_cast<void>(kHandle);
#endif
    }
}

} // namespace rawframe::render
