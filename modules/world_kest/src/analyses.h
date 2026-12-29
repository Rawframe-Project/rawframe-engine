#pragma once

// A game's sound analyses, by the identity each `analysis` line gives one,
// and the doors of `rawframe.analysis` its programs read them through: a
// sound's tempo and length, its beats and onsets in seconds from its start,
// and its short-term loudness. Each was made once, by the cook, so every
// process (the server, a client predicting, a client presenting) reads the
// same numbers, and a beat the server acts on is the one a player hears.

#include "rawframe/kest/doors.h"
#include "rawframe/result/result.h"
#include "rawframe/sound_analysis/analysis.h"
#include "rawframe/world_kest/game_files.h"

#include <cstdint>
#include <map>
#include <memory>
#include <span>

namespace rawframe::world_kest {

class GameAnalyses {
public:
    /// Those of `analyses` that were read; one not read is as one not named.
    explicit GameAnalyses(std::span<const GameAnalysisResource> analyses);

    /// Beats a minute, nought for an analysis not named or of no onsets.
    [[nodiscard]] float tempo(std::uint64_t analysis) const noexcept;
    /// How sure that tempo is, nought to one; nought for one not named.
    [[nodiscard]] float confidence(std::uint64_t analysis) const noexcept;
    /// The sound's length in seconds; nought for one not named.
    [[nodiscard]] double length(std::uint64_t analysis) const noexcept;
    /// How many beats it has, and beat `index`'s time in seconds, -1 past
    /// the last.
    [[nodiscard]] std::uint32_t beats(std::uint64_t analysis) const noexcept;
    [[nodiscard]] double beat(std::uint64_t analysis, std::uint32_t index) const noexcept;
    /// The index of the first beat at `seconds` or after it: the count of
    /// beats for none, and for a time not a number.
    [[nodiscard]] std::uint32_t beatAfter(std::uint64_t analysis, double seconds) const noexcept;
    /// The same of its onsets, and how strongly onset `index` stands out,
    /// nought past the last.
    [[nodiscard]] std::uint32_t onsets(std::uint64_t analysis) const noexcept;
    [[nodiscard]] double onset(std::uint64_t analysis, std::uint32_t index) const noexcept;
    [[nodiscard]] std::uint32_t onsetAfter(std::uint64_t analysis, double seconds) const noexcept;
    [[nodiscard]] float strength(std::uint64_t analysis, std::uint32_t index) const noexcept;
    /// Its short-term loudness `seconds` in, in LUFS: -200 for silence,
    /// outside the sound, and for an analysis not named.
    [[nodiscard]] float loudness(std::uint64_t analysis, double seconds) const noexcept;

private:
    [[nodiscard]] const sound_analysis::SoundAnalysis* find(std::uint64_t analysis) const noexcept;

    std::map<std::uint64_t, std::shared_ptr<const sound_analysis::SoundAnalysis>> analyses_;
};

/// Adds `Analyses.tempo`, `length`, `beats`, `beat`, `beatAfter`,
/// `onsets`, `onset`, `onsetAfter`, `strength`, and `loudness`, answered
/// from `analyses` (as for none named, for a null one). Each is safe for
/// untrusted code: it only reads what the cook made, and a search through
/// a sound's beats or onsets is bounded by how many it holds.
[[nodiscard]] result::Status addAnalysisDoors(kest::DoorTable& doors, const GameAnalyses* analyses);

} // namespace rawframe::world_kest
