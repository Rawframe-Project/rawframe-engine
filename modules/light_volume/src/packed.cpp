#include "rawframe/light_volume/packed.h"

#include "rawframe/light_volume/errors.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>

namespace rawframe::light_volume {

namespace {

constexpr std::uint32_t kMagic = 0x564C4652; // RFLV
constexpr std::uint32_t kGeneration = 1;
constexpr std::size_t kHeadBytes = 32;
constexpr std::size_t kPlaceBytes = (3 * kWays) + 1;

std::unexpected<result::Error> refused(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kLightVolumeDomain, code(LightVolumeError::BadPacked), why);
}

void put(std::vector<std::byte>& into, std::uint32_t word) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        into.push_back(static_cast<std::byte>(word >> shift));
    }
}

std::uint32_t wordAt(std::span<const std::byte> bytes, std::size_t at) noexcept {
    std::uint32_t word = 0;
    for (std::size_t each = 0; each < 4; ++each) {
        word |= std::to_integer<std::uint32_t>(bytes[at + each]) << (8 * each);
    }
    return word;
}

} // namespace

std::vector<std::byte> bytesOf(const Volume& volume) {
    std::vector<std::byte> bytes;
    bytes.reserve(kHeadBytes + (volume.seen.size() * kPlaceBytes));
    put(bytes, kMagic);
    put(bytes, kGeneration);
    for (const float kHalf : volume.half) {
        put(bytes, std::bit_cast<std::uint32_t>(kHalf));
    }
    for (const std::uint32_t kCount : volume.count) {
        put(bytes, kCount);
    }
    for (const Seen& seen : volume.seen) {
        for (const auto* each : {&seen.outside, &seen.from, &seen.distance}) {
            std::ranges::transform(*each, std::back_inserter(bytes), [](std::uint8_t byte) {
                return std::byte{byte};
            });
        }
        bytes.push_back(std::byte{seen.backs});
    }
    return bytes;
}

result::Result<Volume> volumeFrom(std::span<const std::byte> bytes, const Limits& limits) {
    if (bytes.size() < kHeadBytes || wordAt(bytes, 0) != kMagic || wordAt(bytes, 4) != kGeneration) {
        return refused("the bytes are not a cooked light volume of this generation");
    }
    Volume made;
    std::uint64_t places = 1;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made.half.at(axis) = std::bit_cast<float>(wordAt(bytes, 8 + (4 * axis)));
        made.count.at(axis) = wordAt(bytes, 20 + (4 * axis));
        if (!(made.half.at(axis) > 0 && made.half.at(axis) <= static_cast<float>(limits.mostMeters)) ||
            made.count.at(axis) < 2 || made.count.at(axis) > limits.mostPlaces) {
            return refused("a cooked light volume's box is not one a volume can have");
        }
        // Three counts of at most the limit each: no overflow.
        places *= made.count.at(axis);
    }
    if (places > limits.mostPlaces || bytes.size() != kHeadBytes + (places * kPlaceBytes)) {
        return refused("a cooked light volume is not as long as its places make it");
    }
    made.seen.resize(static_cast<std::size_t>(places));
    std::size_t at = kHeadBytes;
    for (Seen& seen : made.seen) {
        for (auto* each : {&seen.outside, &seen.from, &seen.distance}) {
            for (std::uint8_t& byte : *each) {
                byte = std::to_integer<std::uint8_t>(bytes[at++]);
            }
        }
        seen.backs = std::to_integer<std::uint8_t>(bytes[at++]);
    }
    return made;
}

} // namespace rawframe::light_volume
