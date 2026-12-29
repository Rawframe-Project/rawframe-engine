#include "analyses.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace rawframe::world_kest {

namespace {

/// Frame `frame` of a sound of `rate`, in seconds.
double secondsOf(std::uint32_t frame, std::uint32_t rate) noexcept {
    return static_cast<double>(frame) / static_cast<double>(rate);
}

/// The index of the first of `frames` (rising) at `seconds` or after it.
template <typename Mark, typename Frame>
std::uint32_t firstAfter(const std::vector<Mark>& marks, std::uint32_t rate, double seconds, Frame frameOf) noexcept {
    if (std::isnan(seconds)) {
        return static_cast<std::uint32_t>(marks.size());
    }
    const auto kFound = std::ranges::partition_point(marks, [&](const Mark& mark) {
        return secondsOf(frameOf(mark), rate) < seconds;
    });
    return static_cast<std::uint32_t>(kFound - marks.begin());
}

const GameAnalyses* analysesOf(void* context) noexcept {
    return static_cast<const GameAnalyses*>(context);
}

std::uint64_t analysisOf(const kest::DoorCall& call) noexcept {
    return static_cast<std::uint64_t>(call.integer(0));
}

std::uint32_t indexOf(const kest::DoorCall& call) noexcept {
    return static_cast<std::uint32_t>(call.integer(1));
}

constexpr std::array<kest::Parameter, 1> kTakesAnalysis = {kest::Parameter{kest::Slot::U64}};
constexpr std::array<kest::Parameter, 2> kTakesIndex = {kest::Parameter{kest::Slot::U64},
                                                        kest::Parameter{kest::Slot::U32}};
constexpr std::array<kest::Parameter, 2> kTakesTime = {kest::Parameter{kest::Slot::U64},
                                                       kest::Parameter{kest::Slot::F64}};
constexpr std::array<kest::Parameter, 1> kGivesF32 = {kest::Parameter{kest::Slot::F32}};
constexpr std::array<kest::Parameter, 1> kGivesF64 = {kest::Parameter{kest::Slot::F64}};
constexpr std::array<kest::Parameter, 1> kGivesU32 = {kest::Parameter{kest::Slot::U32}};

/// What `read` finds in the doors' analyses, or `none` where there are
/// none (a null context).
template <typename Answer, typename Read> Answer readOr(void* context, Answer none, const Read& read) noexcept {
    const GameAnalyses* const kAnalyses = analysesOf(context);
    return kAnalyses != nullptr ? read(*kAnalyses) : none;
}

} // namespace

GameAnalyses::GameAnalyses(std::span<const GameAnalysisResource> analyses) {
    for (const GameAnalysisResource& each : analyses) {
        if (each.analysis != nullptr) {
            analyses_.emplace(each.id, each.analysis);
        }
    }
}

const sound_analysis::SoundAnalysis* GameAnalyses::find(std::uint64_t analysis) const noexcept {
    const auto kFound = analyses_.find(analysis);
    return kFound == analyses_.end() ? nullptr : kFound->second.get();
}

float GameAnalyses::tempo(std::uint64_t analysis) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? kFound->tempo : 0;
}

float GameAnalyses::confidence(std::uint64_t analysis) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? kFound->tempoConfidence : 0;
}

double GameAnalyses::length(std::uint64_t analysis) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? secondsOf(kFound->frames, kFound->rate) : 0;
}

std::uint32_t GameAnalyses::beats(std::uint64_t analysis) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? static_cast<std::uint32_t>(kFound->beats.size()) : 0;
}

double GameAnalyses::beat(std::uint64_t analysis, std::uint32_t index) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr && index < kFound->beats.size() ? secondsOf(kFound->beats[index], kFound->rate) : -1;
}

std::uint32_t GameAnalyses::beatAfter(std::uint64_t analysis, double seconds) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? firstAfter(kFound->beats,
                                          kFound->rate,
                                          seconds,
                                          [](std::uint32_t frame) {
                                              return frame;
                                          })
                             : 0;
}

std::uint32_t GameAnalyses::onsets(std::uint64_t analysis) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? static_cast<std::uint32_t>(kFound->onsets.size()) : 0;
}

double GameAnalyses::onset(std::uint64_t analysis, std::uint32_t index) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr && index < kFound->onsets.size() ? secondsOf(kFound->onsets[index].frame, kFound->rate)
                                                              : -1;
}

std::uint32_t GameAnalyses::onsetAfter(std::uint64_t analysis, double seconds) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? firstAfter(kFound->onsets,
                                          kFound->rate,
                                          seconds,
                                          [](const sound_analysis::Onset& onset) {
                                              return onset.frame;
                                          })
                             : 0;
}

float GameAnalyses::strength(std::uint64_t analysis, std::uint32_t index) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr && index < kFound->onsets.size() ? kFound->onsets[index].strength : 0;
}

float GameAnalyses::loudness(std::uint64_t analysis, double seconds) const noexcept {
    const sound_analysis::SoundAnalysis* const kFound = find(analysis);
    return kFound != nullptr ? sound_analysis::loudnessAt(*kFound, seconds) : sound_analysis::kSilentLoudness;
}

result::Status addAnalysisDoors(kest::DoorTable& doors, const GameAnalyses* analyses) {
    void* const kContext = const_cast<GameAnalyses*>(analyses);
    const std::array<kest::Door, 11> kDoors = {
        kest::Door{.name = "Analyses.tempo",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(readOr(context, 0.0F, [&call](const GameAnalyses& held) {
                               return held.tempo(analysisOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesAnalysis,
                   .gives = kGivesF32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.confidence",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(readOr(context, 0.0F, [&call](const GameAnalyses& held) {
                               return held.confidence(analysisOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesAnalysis,
                   .gives = kGivesF32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.length",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(readOr(context, 0.0, [&call](const GameAnalyses& held) {
                               return held.length(analysisOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesAnalysis,
                   .gives = kGivesF64,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.beats",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerInteger(readOr(context, std::uint32_t{0}, [&call](const GameAnalyses& held) {
                               return held.beats(analysisOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesAnalysis,
                   .gives = kGivesU32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.beat",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(readOr(context, -1.0, [&call](const GameAnalyses& held) {
                               return held.beat(analysisOf(call), indexOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesIndex,
                   .gives = kGivesF64,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.beatAfter",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerInteger(readOr(context, std::uint32_t{0}, [&call](const GameAnalyses& held) {
                               return held.beatAfter(analysisOf(call), call.real(1));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesTime,
                   .gives = kGivesU32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.onsets",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerInteger(readOr(context, std::uint32_t{0}, [&call](const GameAnalyses& held) {
                               return held.onsets(analysisOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesAnalysis,
                   .gives = kGivesU32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.onset",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(readOr(context, -1.0, [&call](const GameAnalyses& held) {
                               return held.onset(analysisOf(call), indexOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesIndex,
                   .gives = kGivesF64,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.onsetAfter",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerInteger(readOr(context, std::uint32_t{0}, [&call](const GameAnalyses& held) {
                               return held.onsetAfter(analysisOf(call), call.real(1));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesTime,
                   .gives = kGivesU32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.strength",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(readOr(context, 0.0F, [&call](const GameAnalyses& held) {
                               return held.strength(analysisOf(call), indexOf(call));
                           }));
                       },
                   .context = kContext,
                   .takes = kTakesIndex,
                   .gives = kGivesF32,
                   .safeForUntrusted = true},
        kest::Door{.name = "Analyses.loudness",
                   .function =
                       [](kest::DoorCall& call, void* context) noexcept {
                           call.answerReal(
                               readOr(context, sound_analysis::kSilentLoudness, [&call](const GameAnalyses& held) {
                                   return held.loudness(analysisOf(call), call.real(1));
                               }));
                       },
                   .context = kContext,
                   .takes = kTakesTime,
                   .gives = kGivesF32,
                   .safeForUntrusted = true}};
    for (const kest::Door& door : kDoors) {
        RAWFRAME_TRY(doors.add(door));
    }
    return {};
}

} // namespace rawframe::world_kest
