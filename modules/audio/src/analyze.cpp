#include "rawframe/audio/analyze.h"

#include "rawframe/audio/errors.h"

#include <algorithm>
#include <maul-audio/analysis.h>
#include <memory>
#include <vector>

namespace rawframe::audio {

namespace {

std::unexpected<result::Error> refuse(AudioError error, std::string_view why) {
    return result::fail(result::ErrorClass::InvalidArgument, kAudioDomain, code(error), why);
}

struct AnalyzerDeleter {
    void operator()(maudSignalAnalyzer* analyzer) const noexcept {
        maudDestroySignalAnalyzer(analyzer);
    }
};

struct AnalysisDeleter {
    void operator()(maudSignalAnalysis* analysis) const noexcept {
        maudDestroySignalAnalysis(analysis);
    }
};

} // namespace

result::Result<sound_analysis::SoundAnalysis> analyzeClip(const Clip& clip, std::optional<float> tempo) {
    const std::size_t kFrames = clip.frames();
    if (kFrames == 0 || clip.channels == 0 || clip.channels > 2 || clip.rate < 8'000 || clip.rate > 192'000 ||
        kFrames > sound_analysis::kMostFrames) {
        return refuse(AudioError::BadSound, "an analysis is of one or two channels at 8 to 192 kHz, and some frames");
    }
    maudSignalAnalyzerDef def = maudDefaultSignalAnalyzerDef();
    def.sampleRate = clip.rate;
    def.layout = clip.channels == 1 ? maud_layoutMono : maud_layoutStereo;
    def.maxFrames = static_cast<std::uint32_t>(kFrames);
    if (tempo.has_value()) {
        if (!(*tempo >= kLowestStatedTempo && *tempo <= kHighestStatedTempo)) {
            return refuse(AudioError::BadSettings, "a stated tempo is 30 to 300 beats a minute");
        }
        def.lowestTempo = std::max(*tempo * 0.97F, kLowestStatedTempo);
        def.highestTempo = std::min(*tempo * 1.03F, kHighestStatedTempo);
    }
    maudSignalAnalyzer* made = nullptr;
    if (maudCreateSignalAnalyzer(&def, &made) != maud_success) {
        return refuse(AudioError::BadSettings, "the signal analyzer could not be made");
    }
    const std::unique_ptr<maudSignalAnalyzer, AnalyzerDeleter> kAnalyzer{made};
    if (maudSignalAnalyzer_Feed(kAnalyzer.get(), clip.samples.data(), static_cast<std::uint32_t>(kFrames)) !=
        maud_success) {
        return refuse(AudioError::BadSound, "the clip could not be analyzed");
    }
    // Saved and loaded, as Maul Audio hands its findings out.
    std::size_t size = 0;
    static_cast<void>(maudSignalAnalyzer_Save(kAnalyzer.get(), nullptr, 0, &size));
    std::vector<std::byte> saved(size);
    if (maudSignalAnalyzer_Save(kAnalyzer.get(), saved.data(), saved.size(), &size) != maud_success) {
        return refuse(AudioError::BadSound, "the clip's analysis could not be saved");
    }
    maudSignalAnalysisDef loadDef = maudDefaultSignalAnalysisDef();
    loadDef.bytes = saved.data();
    loadDef.byteCount = saved.size();
    maudSignalAnalysis* loaded = nullptr;
    if (maudLoadSignalAnalysis(&loadDef, &loaded) != maud_success) {
        return refuse(AudioError::BadSound, "the clip's analysis could not be read");
    }
    const std::unique_ptr<maudSignalAnalysis, AnalysisDeleter> kAnalysis{loaded};
    maudSignalAnalysisInfo info{};
    if (maudSignalAnalysis_GetInfo(kAnalysis.get(), &info) != maud_success) {
        return refuse(AudioError::BadSound, "the clip's analysis could not be read");
    }
    sound_analysis::SoundAnalysis analysis{
        .rate = clip.rate,
        .frames = static_cast<std::uint32_t>(kFrames),
        .tempo = info.tempo,
        .tempoConfidence = std::clamp(info.tempoConfidence, 0.0F, 1.0F),
        .loudness = std::clamp(info.integratedLoudness, sound_analysis::kSilentLoudness, 30.0F),
        .beats = std::vector<std::uint32_t>(info.beatCount),
        .onsets = {},
        .curve = std::vector<float>(info.curvePointCount)};
    std::vector<maudOnset> onsets(info.onsetCount);
    if ((info.beatCount != 0 &&
         maudSignalAnalysis_GetBeats(kAnalysis.get(), 0, info.beatCount, analysis.beats.data()) != maud_success) ||
        (info.onsetCount != 0 &&
         maudSignalAnalysis_GetOnsets(kAnalysis.get(), 0, info.onsetCount, onsets.data()) != maud_success) ||
        (info.curvePointCount != 0 &&
         maudSignalAnalysis_GetLoudnessCurve(
             kAnalysis.get(), maud_loudnessShortTerm, 0, info.curvePointCount, analysis.curve.data()) !=
             maud_success)) {
        return refuse(AudioError::BadSound, "the clip's analysis could not be read");
    }
    analysis.onsets.reserve(onsets.size());
    for (const maudOnset& onset : onsets) {
        analysis.onsets.push_back(sound_analysis::Onset{.frame = onset.frame, .strength = onset.strength});
    }
    for (float& point : analysis.curve) {
        point = std::clamp(point, sound_analysis::kSilentLoudness, 30.0F);
    }
    // What the format refuses, the cook must never write.
    if (!sound_analysis::read(sound_analysis::write(analysis)).has_value()) {
        return refuse(AudioError::BadSound, "the clip's analysis is past what an analysis holds");
    }
    return analysis;
}

} // namespace rawframe::audio
