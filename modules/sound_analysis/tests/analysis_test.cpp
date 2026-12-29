// A sound's analysis as bytes: written field by field in one form and read
// back the same, every rule refused, and its loudness read by time.

#include "rawframe/sound_analysis/analysis.h"
#include "rawframe/sound_analysis/errors.h"
#include "rawframe/test/test.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::sound_analysis;

namespace {

/// Half a second at 8 kHz at 120 beats a minute: two beats, three onsets,
/// five tenths of loudness.
SoundAnalysis small() {
    return SoundAnalysis{.rate = 8'000,
                         .frames = 4'000,
                         .tempo = 120,
                         .tempoConfidence = 0.5F,
                         .loudness = -14,
                         .beats = {0, 4'000 - 1},
                         .onsets = {{0, 3}, {1'000, 2.5F}, {3'999, 2}},
                         .curve = {-200, -30, -20, -16, -14}};
}

bool refused(const std::vector<std::byte>& bytes) {
    const auto kRead = read(bytes);
    return !kRead.has_value() && kRead.error().code() == code(SoundAnalysisError::BadAnalysis);
}

/// The bytes with the 32-bit word at `at` set to `value`.
std::vector<std::byte> with(std::vector<std::byte> bytes, std::size_t at, std::uint32_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        bytes[at + (shift / 8)] = static_cast<std::byte>((value >> shift) & 0xFFU);
    }
    return bytes;
}

} // namespace

RAWFRAME_TEST(AnAnalysisIsWrittenFieldByFieldAndReadBack) {
    const std::vector<std::byte> kBytes = write(small());
    // Version 1's own bytes: the magic, the version, the rate, the frames, three
    // reals, the beats, the onsets, the curve.
    constexpr std::string_view kGolden =
        "5246534101000000401f0000a00f00000000f0420000003f000060c102000000000000009f0f00000300000000000000"
        "00004040e8030000000020409f0f00000000004005000000000048c30000f0c10000a0c1000080c1000060c1";
    std::string hex;
    for (const std::byte kByte : kBytes) {
        constexpr std::string_view kDigits = "0123456789abcdef";
        hex += kDigits[std::to_integer<std::size_t>(kByte >> 4)];
        hex += kDigits[std::to_integer<std::size_t>(kByte & std::byte{15})];
    }
    RAWFRAME_EXPECT(hex == kGolden);
    const auto kRead = read(kBytes);
    RAWFRAME_EXPECT(kRead.has_value() && *kRead == small());
    // A sound with nothing found reads back too.
    const SoundAnalysis kQuiet{.rate = 48'000, .frames = 1};
    RAWFRAME_EXPECT(read(write(kQuiet)).has_value() && *read(write(kQuiet)) == kQuiet);
}

RAWFRAME_TEST(EveryAnalysisRuleIsRefused) {
    const std::vector<std::byte> kBytes = write(small());
    std::vector<std::byte> other = kBytes;
    other[0] = std::byte{'X'};
    RAWFRAME_EXPECT(refused(other));
    RAWFRAME_EXPECT(refused(with(kBytes, 4, 2)));
    RAWFRAME_EXPECT(refused(with(kBytes, 8, 7'999)) && refused(with(kBytes, 8, 384'001)));
    RAWFRAME_EXPECT(refused(with(kBytes, 12, 0)) && refused(with(kBytes, 12, kMostFrames + 1)));
    // Fewer frames than the beats, onsets and curve reach.
    RAWFRAME_EXPECT(refused(with(kBytes, 12, 3'999)));
    // A tempo of 29, a confidence past one, a loudness past +30, not finite.
    RAWFRAME_EXPECT(refused(with(kBytes, 16, 0x41E80000)) && refused(with(kBytes, 20, 0x3F800001)) &&
                    refused(with(kBytes, 24, 0x41F80000)) && refused(with(kBytes, 24, 0x7FC00000)));
    // Beats that do not rise.
    RAWFRAME_EXPECT(refused(with(kBytes, 36, 0)));
    // More beats than bytes, and more than the most.
    RAWFRAME_EXPECT(refused(with(kBytes, 28, 3)) && refused(with(kBytes, 28, kMostMarks + 1)));
    // A negative strength.
    RAWFRAME_EXPECT(refused(with(kBytes, 48, 0xBF800000)));
    // A curve longer than the sound, and a point below -200.
    RAWFRAME_EXPECT(refused(with(kBytes, 68, 6)) && refused(with(kBytes, 72, 0xC3480001)));
    // Too few bytes, and one too many.
    RAWFRAME_EXPECT(refused(std::vector<std::byte>(kBytes.begin(), kBytes.end() - 1)));
    other = kBytes;
    other.push_back(std::byte{0});
    RAWFRAME_EXPECT(refused(other));
    RAWFRAME_EXPECT(refused({}));
}

RAWFRAME_TEST(LoudnessIsReadByTheTenthThatHoldsATime) {
    const SoundAnalysis kAnalysis = small();
    RAWFRAME_EXPECT(loudnessAt(kAnalysis, 0) == -200 && loudnessAt(kAnalysis, 0.15) == -30 &&
                    loudnessAt(kAnalysis, 0.49) == -14);
    RAWFRAME_EXPECT(loudnessAt(kAnalysis, 0.5) == kSilentLoudness && loudnessAt(kAnalysis, -0.01) == kSilentLoudness &&
                    loudnessAt(kAnalysis, std::numeric_limits<double>::quiet_NaN()) == kSilentLoudness);
}
