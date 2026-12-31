#pragma once

// A sound's analysis, made once when it is cooked and read the same by
// every process, the server's among them: its tempo, the frames its beats
// fall on, where its sounds start (onsets) and how strongly, and its
// short-term loudness every tenth of a second. Gameplay reads it as data,
// so the beat a server acts on is the one each client hears, and no process
// but the cook analyzes anything.
//
// Its bytes, every number little-endian, in this order:
//
//     "RFSA", version (u32, 1), rate (u32), frames (u32),
//     tempo (f32), tempo confidence (f32), integrated loudness (f32),
//     beats (u32 count, then each beat's frame as u32),
//     onsets (u32 count, then each onset's frame as u32 and strength as f32),
//     loudness curve (u32 count, then each point as f32)
//
// and nothing after. Beats and onsets rise strictly and lie within the
// sound; point i of the curve is the loudness over the 3 s that end
// (i + 1) tenths of a second after the sound starts.

#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace rawframe::sound_analysis {

/// The resource type of a sound's analysis, and its one representation.
inline constexpr base::Bits128 kSoundAnalysisType = base::parseBits128Hex("b6cf88ef34671ec4ecb3a5bc318e2ec6").value;
inline constexpr std::string_view kSoundAnalysisRepresentation = "rawframe.audio.analysis";
/// The subasset key a sound's sidecar maps its analysis by.
inline constexpr std::string_view kSoundAnalysisSubasset = "analysis/sound";

/// What a loudness reads with nothing to measure, in LUFS.
inline constexpr float kSilentLoudness = -200;
/// The curve's step.
inline constexpr std::uint32_t kCurveStepMilliseconds = 100;

/// The bounds a read holds to: 93 minutes at 48 kHz, and a beat or onset
/// every 21 ms of it.
inline constexpr std::uint32_t kMostFrames = 268'435'456;
inline constexpr std::uint32_t kMostMarks = 262'144;

/// Where a sound starts, by its frame, and how strongly: how far the
/// spectrum's rise stood above its local mean, in multiples of its mean
/// over the whole sound.
struct Onset {
    std::uint32_t frame = 0;
    float strength = 0;

    friend bool operator==(const Onset&, const Onset&) = default;
};

struct SoundAnalysis {
    /// Frames a second, from 8,000 to 384,000, and the sound's length in
    /// them, at least one.
    std::uint32_t rate = 48'000;
    std::uint32_t frames = 1;
    /// Beats a minute, 30 to 300, or nought for a sound with no onsets; how
    /// sure, nought to one.
    float tempo = 0;
    float tempoConfidence = 0;
    /// Its loudness over all of it, in LUFS, -200 to +30.
    float loudness = kSilentLoudness;
    std::vector<std::uint32_t> beats;
    std::vector<Onset> onsets;
    /// In LUFS, -200 to +30, one every kCurveStepMilliseconds.
    std::vector<float> curve;

    friend bool operator==(const SoundAnalysis&, const SoundAnalysis&) = default;
};

/// Its bytes. An analysis `read` refuses is written all the same; the cook
/// writes only what it made.
[[nodiscard]] std::vector<std::byte> write(const SoundAnalysis& analysis);

/// Reads bytes `write` wrote. Refuses (`BadAnalysis`) any other: another
/// magic or version, too few or too many bytes, a value out of its range or
/// not finite, more than kMostMarks beats or onsets, ones that do not rise
/// or lie past the sound, and a curve longer than the sound.
[[nodiscard]] result::Result<SoundAnalysis> read(std::span<const std::byte> bytes);

/// The short-term loudness `seconds` into the sound: the point of the
/// curve whose tenth of a second holds it; kSilentLoudness before the
/// start, past the curve, and for a time not finite.
[[nodiscard]] float loudnessAt(const SoundAnalysis& analysis, double seconds) noexcept;

} // namespace rawframe::sound_analysis
