#include "rawframe/sound_analysis/analysis.h"

#include "rawframe/sound_analysis/errors.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <string_view>

namespace rawframe::sound_analysis {

namespace {

constexpr std::array<std::byte, 4> kMagic = {std::byte{'R'}, std::byte{'F'}, std::byte{'S'}, std::byte{'A'}};
constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kLowestRate = 8'000;
constexpr std::uint32_t kHighestRate = 384'000;
constexpr float kLoudest = 30;

void put(std::vector<std::byte>& bytes, std::uint32_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFU));
    }
}

void put(std::vector<std::byte>& bytes, float value) {
    put(bytes, std::bit_cast<std::uint32_t>(value));
}

std::unexpected<result::Error> refuse(std::string_view why) {
    return result::fail(
        result::ErrorClass::InvalidArgument, kSoundAnalysisDomain, code(SoundAnalysisError::BadAnalysis), why);
}

/// Reads the bytes in order, each read refused past their end.
class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) noexcept : bytes_(bytes) {
    }

    [[nodiscard]] result::Result<std::uint32_t> word() {
        if (bytes_.size() - at_ < 4) {
            return refuse("an analysis ends early");
        }
        std::uint32_t value = 0;
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            value |= static_cast<std::uint32_t>(bytes_[at_++]) << shift;
        }
        return value;
    }

    [[nodiscard]] result::Result<float> real() {
        RAWFRAME_TRY_ASSIGN(const std::uint32_t kBits, word());
        const auto kValue = std::bit_cast<float>(kBits);
        if (!std::isfinite(kValue)) {
            return refuse("an analysis holds a value that is not finite");
        }
        return kValue;
    }

    /// A count of at most `most` items of `size` bytes each, all there.
    [[nodiscard]] result::Result<std::uint32_t> count(std::uint32_t most, std::size_t size) {
        RAWFRAME_TRY_ASSIGN(const std::uint32_t kCount, word());
        if (kCount > most || (bytes_.size() - at_) / size < kCount) {
            return refuse("an analysis holds more than it has room or bytes for");
        }
        return kCount;
    }

    [[nodiscard]] bool done() const noexcept {
        return at_ == bytes_.size();
    }

    [[nodiscard]] bool magic() {
        if (bytes_.size() < kMagic.size() || !std::equal(kMagic.begin(), kMagic.end(), bytes_.begin())) {
            return false;
        }
        at_ = kMagic.size();
        return true;
    }

private:
    std::span<const std::byte> bytes_;
    std::size_t at_ = 0;
};

bool loudnessIn(float value) noexcept {
    return value >= kSilentLoudness && value <= kLoudest;
}

/// Frames that rise strictly, each within the sound.
bool rising(std::uint32_t frame, const std::uint32_t* before, std::uint32_t frames) noexcept {
    return frame < frames && (before == nullptr || frame > *before);
}

} // namespace

std::vector<std::byte> write(const SoundAnalysis& analysis) {
    std::vector<std::byte> bytes(kMagic.begin(), kMagic.end());
    put(bytes, kVersion);
    put(bytes, analysis.rate);
    put(bytes, analysis.frames);
    put(bytes, analysis.tempo);
    put(bytes, analysis.tempoConfidence);
    put(bytes, analysis.loudness);
    put(bytes, static_cast<std::uint32_t>(analysis.beats.size()));
    for (const std::uint32_t kBeat : analysis.beats) {
        put(bytes, kBeat);
    }
    put(bytes, static_cast<std::uint32_t>(analysis.onsets.size()));
    for (const Onset& onset : analysis.onsets) {
        put(bytes, onset.frame);
        put(bytes, onset.strength);
    }
    put(bytes, static_cast<std::uint32_t>(analysis.curve.size()));
    for (const float kPoint : analysis.curve) {
        put(bytes, kPoint);
    }
    return bytes;
}

result::Result<SoundAnalysis> read(std::span<const std::byte> bytes) {
    Reader reader{bytes};
    if (!reader.magic()) {
        return refuse("an analysis begins RFSA");
    }
    RAWFRAME_TRY_ASSIGN(const std::uint32_t kRead, reader.word());
    if (kRead != kVersion) {
        return refuse("an analysis of another version");
    }
    SoundAnalysis analysis;
    RAWFRAME_TRY_ASSIGN(analysis.rate, reader.word());
    RAWFRAME_TRY_ASSIGN(analysis.frames, reader.word());
    if (analysis.rate < kLowestRate || analysis.rate > kHighestRate || analysis.frames == 0 ||
        analysis.frames > kMostFrames) {
        return refuse("an analysis is of 8 to 384 kHz and 1 to 268,435,456 frames");
    }
    RAWFRAME_TRY_ASSIGN(analysis.tempo, reader.real());
    RAWFRAME_TRY_ASSIGN(analysis.tempoConfidence, reader.real());
    RAWFRAME_TRY_ASSIGN(analysis.loudness, reader.real());
    if ((analysis.tempo != 0 && (analysis.tempo < 30 || analysis.tempo > 300)) || analysis.tempoConfidence < 0 ||
        analysis.tempoConfidence > 1 || !loudnessIn(analysis.loudness)) {
        return refuse("a tempo is nought or 30 to 300, its confidence nought to one, a loudness -200 to +30");
    }
    RAWFRAME_TRY_ASSIGN(const std::uint32_t kBeats, reader.count(kMostMarks, 4));
    analysis.beats.reserve(kBeats);
    for (std::uint32_t index = 0; index < kBeats; ++index) {
        RAWFRAME_TRY_ASSIGN(const std::uint32_t kFrame, reader.word());
        if (!rising(kFrame, analysis.beats.empty() ? nullptr : &analysis.beats.back(), analysis.frames)) {
            return refuse("beats rise strictly within the sound");
        }
        analysis.beats.push_back(kFrame);
    }
    RAWFRAME_TRY_ASSIGN(const std::uint32_t kOnsets, reader.count(kMostMarks, 8));
    analysis.onsets.reserve(kOnsets);
    for (std::uint32_t index = 0; index < kOnsets; ++index) {
        Onset onset;
        RAWFRAME_TRY_ASSIGN(onset.frame, reader.word());
        RAWFRAME_TRY_ASSIGN(onset.strength, reader.real());
        if (!rising(onset.frame, analysis.onsets.empty() ? nullptr : &analysis.onsets.back().frame, analysis.frames) ||
            onset.strength < 0) {
            return refuse("onsets rise strictly within the sound, of a strength nought or more");
        }
        analysis.onsets.push_back(onset);
    }
    // A point a tenth of a second, the last for the tenth the sound ends in.
    const std::uint64_t kStep = std::uint64_t{analysis.rate} * kCurveStepMilliseconds / 1000;
    const auto kMostPoints = static_cast<std::uint32_t>((analysis.frames + kStep - 1) / kStep);
    RAWFRAME_TRY_ASSIGN(const std::uint32_t kPoints, reader.count(kMostPoints, 4));
    analysis.curve.reserve(kPoints);
    for (std::uint32_t index = 0; index < kPoints; ++index) {
        RAWFRAME_TRY_ASSIGN(const float kPoint, reader.real());
        if (!loudnessIn(kPoint)) {
            return refuse("a loudness is -200 to +30");
        }
        analysis.curve.push_back(kPoint);
    }
    if (!reader.done()) {
        return refuse("an analysis has bytes after its curve");
    }
    return analysis;
}

float loudnessAt(const SoundAnalysis& analysis, double seconds) noexcept {
    if (!std::isfinite(seconds) || seconds < 0) {
        return kSilentLoudness;
    }
    const double kPoint = std::floor(seconds * 1000.0 / kCurveStepMilliseconds);
    if (kPoint >= static_cast<double>(analysis.curve.size())) {
        return kSilentLoudness;
    }
    return analysis.curve[static_cast<std::size_t>(kPoint)];
}

} // namespace rawframe::sound_analysis
