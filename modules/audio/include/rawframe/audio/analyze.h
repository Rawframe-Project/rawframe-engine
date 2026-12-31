#pragma once

// A clip's analysis, for the cook: its tempo, beats, onsets and short-term
// loudness, measured by Maul Audio's signal analyzer and kept as a
// `sound_analysis::SoundAnalysis`, which every process reads without this
// module.

#include "rawframe/audio/mixer.h"
#include "rawframe/result/result.h"
#include "rawframe/sound_analysis/analysis.h"

#include <optional>

namespace rawframe::audio {

/// The tempo a sound's maker may state, in beats a minute.
inline constexpr float kLowestStatedTempo = 30;
inline constexpr float kHighestStatedTempo = 300;

/// Analyzes `clip`, one or two channels at 8 to 192 kHz, considering tempos
/// of 60 to 180 beats a minute; or, where `tempo` states one, those within
/// 3 % of it. Refuses (`BadSound`) a clip of no frames,
/// more than two channels, a rate out of range, or more frames than an
/// analysis holds (sound_analysis::kMostFrames); `BadSettings` when the
/// analyzer cannot be made, as for a stated tempo out of range.
[[nodiscard]] result::Result<sound_analysis::SoundAnalysis> analyzeClip(const Clip& clip,
                                                                        std::optional<float> tempo = std::nullopt);

} // namespace rawframe::audio
