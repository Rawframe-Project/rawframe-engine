#pragma once

// A cooked clip changed by hand or by a fuzzer, whose samples say again what they hash to:
// their hash is there for a torn file, and whoever means harm writes it too.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <maul-anim/base.h>
#include <span>

namespace rawframe::animation {

template <class Number> Number numberIn(std::span<const std::byte> bytes, std::size_t at) {
    Number made{};
    std::memcpy(&made, bytes.data() + at, sizeof made);
    return made;
}

/// The two hashes of one file of Maul Anim's: of its sections, one after the other, and of
/// all behind its header of 48 bytes.
inline void sealFile(std::span<std::byte> file) {
    constexpr std::size_t kHeader = 48;
    constexpr std::size_t kEntry = 24;
    if (file.size() < kHeader) {
        return;
    }
    const auto kSections = numberIn<std::uint32_t>(file, 12);
    if (kSections > (file.size() - kHeader) / kEntry) {
        return;
    }
    std::uint64_t identity = MANI_HASH_INIT;
    for (std::size_t each = 0; each < kSections; ++each) {
        const auto kAt = numberIn<std::uint64_t>(file, kHeader + (each * kEntry) + 8);
        const auto kSize = numberIn<std::uint64_t>(file, kHeader + (each * kEntry) + 16);
        if (kAt > file.size() || kSize > file.size() - kAt) {
            return;
        }
        identity = maniHash64(identity, file.data() + kAt, static_cast<std::int64_t>(kSize));
    }
    std::memcpy(file.data() + 40, &identity, sizeof identity);
    const std::uint64_t kWhole =
        maniHash64(MANI_HASH_INIT, file.data() + kHeader, static_cast<std::int64_t>(file.size() - kHeader));
    std::memcpy(file.data() + 32, &kWhole, sizeof kWhole);
}

/// Both samples of a cooked clip (`packed.h`), where its lengths are right.
inline void sealSamples(std::span<std::byte> packed) {
    constexpr std::size_t kHeader = 20;
    if (packed.size() < kHeader) {
        return;
    }
    const std::uint64_t kText = numberIn<std::uint32_t>(packed, 8);
    const std::uint64_t kOwn = numberIn<std::uint32_t>(packed, 12);
    const std::uint64_t kOther = numberIn<std::uint32_t>(packed, 16);
    if (kHeader + kText + kOwn + kOther != packed.size()) {
        return;
    }
    sealFile(packed.subspan(kHeader + kText, kOwn));
    sealFile(packed.subspan(kHeader + kText + kOwn));
}

} // namespace rawframe::animation
