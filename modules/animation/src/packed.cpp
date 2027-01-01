#include "rawframe/animation/packed.h"

#include "rawframe/animation/errors.h"
#include "rawframe/animation/instance.h"
#include "samples.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace rawframe::animation {

namespace {

constexpr std::array<char, 4> kMagic = {'R', 'F', 'C', 'L'};
constexpr std::uint32_t kGeneration = 1;
constexpr std::size_t kHeaderBytes = 20;
constexpr std::string_view kAnotherVersion = "a clip cooked by another version of Rawframe: cook the game again";

std::unexpected<result::Error> invalid(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kAnimationDomain, code(AnimationError::PackedInvalid), why);
}

void put(std::vector<std::byte>& out, std::size_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

void put(std::vector<std::byte>& out, const void* from, std::size_t size) {
    const auto* const kFrom = static_cast<const std::byte*>(from);
    out.insert(out.end(), kFrom, kFrom + size);
}

std::uint32_t numberAt(std::span<const std::byte> bytes, std::size_t at) {
    std::uint32_t made = 0;
    for (std::uint32_t each = 0; each < 4; ++each) {
        made |= std::to_integer<std::uint32_t>(bytes[at + each]) << (each * 8);
    }
    return made;
}

/// Null of no bytes. Refuses bytes that are no samples of `clip`.
result::Result<std::shared_ptr<const ClipSamples>> readSamples(std::span<const std::byte> bytes, const Clip& clip) {
    if (bytes.empty()) {
        return nullptr;
    }
    auto made = std::make_shared<ClipSamples>();
    made->file = Bytes{bytes.size()};
    std::memcpy(made->file.data(), bytes.data(), bytes.size());
    const maniResult kOpened = maniOpenClip(made->file.data(), made->file.size(), &made->clip).result;
    if (kOpened == mani_errorVersion) {
        return invalid(kAnotherVersion);
    }
    if (kOpened != mani_success || !matches(*made, clip)) {
        return invalid("a cooked clip's samples are whole, and as long as the clip");
    }
    return std::shared_ptr<const ClipSamples>{std::move(made)};
}

} // namespace

result::Result<std::vector<std::byte>> packClip(const Clip& clip, const Skeleton* skeleton, base::Bits128 skeletonId) {
    std::string text;
    std::shared_ptr<const ClipSamples> samples;
    std::shared_ptr<const ClipSamples> other;
    if (skeleton == nullptr || !clip.skeleton.has_value()) {
        RAWFRAME_TRY_ASSIGN(text, writeClip(clip));
    } else {
        RAWFRAME_TRY(validate(clip));
        RAWFRAME_TRY_ASSIGN(const Pose kRest, bindPose(*skeleton));
        RAWFRAME_TRY_ASSIGN(std::vector<BoneIndex> bones, bonesOf(clip, *skeleton, skeletonId));
        RAWFRAME_TRY_ASSIGN(samples, samplesOf(clip, bones, kRest));
        if (const auto kOther = otherLoop(clip); kOther.has_value()) {
            RAWFRAME_TRY_ASSIGN(other, samplesOf(**kOther, bones, kRest));
        }
        RAWFRAME_TRY_ASSIGN(text, writeClip(playedFromKeys(clip, bones)));
    }
    const std::size_t kSamples = samples != nullptr ? samples->file.size() : 0;
    const std::size_t kOther = other != nullptr ? other->file.size() : 0;
    constexpr std::size_t kMost = std::numeric_limits<std::uint32_t>::max();
    if (text.size() > kMost || kSamples > kMost || kOther > kMost) {
        return result::fail(result::ErrorClass::ResourceExhausted,
                            kAnimationDomain,
                            code(AnimationError::OverLimit),
                            "a clip is too long to be cooked");
    }
    std::vector<std::byte> made;
    made.reserve(kHeaderBytes + text.size() + kSamples + kOther);
    put(made, kMagic.data(), kMagic.size());
    for (const std::size_t kEach : {std::size_t{kGeneration}, text.size(), kSamples, kOther}) {
        put(made, kEach);
    }
    put(made, text.data(), text.size());
    for (const auto& kEach : {samples, other}) {
        if (kEach != nullptr) {
            put(made, kEach->file.data(), kEach->file.size());
        }
    }
    return made;
}

result::Result<PackedClip> readPackedClip(std::span<const std::byte> bytes) {
    if (!bytes.empty() && std::to_integer<char>(bytes[0]) == '{') {
        return invalid("a clip cooked by an earlier version of Rawframe: cook the game again");
    }
    if (bytes.size() < kHeaderBytes || std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) {
        return invalid("bytes that are no cooked clip");
    }
    if (numberAt(bytes, 4) != kGeneration) {
        return invalid(kAnotherVersion);
    }
    const std::size_t kText = numberAt(bytes, 8);
    const std::size_t kSamples = numberAt(bytes, 12);
    const std::size_t kOther = numberAt(bytes, 16);
    // In 64 bits, where the three cannot wrap: a std::size_t has 32 on the web.
    if (std::uint64_t{kHeaderBytes} + kText + kSamples + kOther != bytes.size()) {
        return invalid("a cooked clip is as long as it says");
    }
    const std::span<const std::byte> kBody = bytes.subspan(kHeaderBytes);
    RAWFRAME_TRY_ASSIGN(Clip clip, readClip({reinterpret_cast<const char*>(kBody.data()), kText}));
    PackedClip made{.clip = std::move(clip), .samples = {}, .other = {}};
    if (kSamples == 0) {
        return kOther == 0 ? result::Result<PackedClip>{std::move(made)}
                           : invalid("a cooked clip has samples by its own loop first");
    }
    if (!made.clip.skeleton.has_value()) {
        return invalid("a cooked clip with samples names its skeleton");
    }
    RAWFRAME_TRY_ASSIGN(made.samples, readSamples(kBody.subspan(kText, kSamples), made.clip));
    Clip turned{.duration = made.clip.duration,
                .loop = made.clip.loop == Loop::Loop ? Loop::Clamp : Loop::Loop,
                .additive = made.clip.additive};
    RAWFRAME_TRY_ASSIGN(made.other, readSamples(kBody.subspan(kText + kSamples), turned));
    return made;
}

} // namespace rawframe::animation
