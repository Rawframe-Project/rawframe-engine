#include "rawframe/cook/audio.h"

#include "game_sounds.h"
#include "rawframe/audio/analyze.h"
#include "rawframe/audio_import/import.h"
#include "rawframe/cook/errors.h"
#include "rawframe/document/record.h"
#include "rawframe/sound_analysis/analysis.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <optional>

namespace rawframe::cook {

namespace {

using document::Record;
using document::Value;

constexpr std::array<std::string_view, 4> kSettingsFields = {"tier", "bitrate", "analyze", "tempo"};
/// What normalized settings end with when the sound is also analyzed, then the
/// tempo its maker states where they do; a sound that is not keeps the key it had.
constexpr std::string_view kAnalyzed = ";analyze";
constexpr std::string_view kStatedTempo = ";tempo=";

std::unexpected<result::Error> refuse(std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kCookDomain, code(CookError::BadSidecar), why).error()};
}

/// `tier=wave`, or `tier=opus;bitrate=<bits a second, nought for the
/// encoder's choice>`.
result::Result<std::string> tierOf(const Record& kRecord) {
    RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kTier, kRecord.optionalText("tier"));
    if (kTier == "wave") {
        return document::notCanonical(kRecord.pathOf("tier"), "a field at its default is omitted");
    }
    if (kTier.has_value() && *kTier != "opus") {
        return refuse("a sound's tier is wave or opus");
    }
    RAWFRAME_TRY_ASSIGN(const std::int64_t kBitrate, kRecord.integer("bitrate", 0));
    if (!kTier.has_value()) {
        if (kBitrate != 0) {
            return refuse("only an opus tier takes a bitrate");
        }
        return std::string{"tier=wave"};
    }
    if (kBitrate != 0 && (kBitrate < 6'000 || kBitrate > 512'000)) {
        return refuse("an Opus bitrate is 6,000 to 512,000 bits a second");
    }
    return "tier=opus;bitrate=" + std::to_string(kBitrate);
}

/// The tier, then `;analyze` when the sound is analyzed too, then `;tempo=<beats a
/// minute>` when its tempo is stated.
result::Result<std::string> normalize(const Value* settings) {
    if (settings == nullptr) {
        return std::string{"tier=wave"};
    }
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(*settings, kSettingsFields, "$.settings"));
    RAWFRAME_TRY_ASSIGN(std::string normalized, tierOf(kRecord));
    RAWFRAME_TRY_ASSIGN(const Value* kAnalyze, kRecord.optional("analyze", Value::Kind::Bool));
    if (kAnalyze != nullptr) {
        if (kAnalyze->truth() != true) {
            return document::notCanonical(kRecord.pathOf("analyze"), "a field at its default is omitted");
        }
        normalized += kAnalyzed;
    }
    RAWFRAME_TRY_ASSIGN(const std::int64_t kTempo, kRecord.integer("tempo", 0));
    if (kTempo != 0) {
        if (kAnalyze == nullptr) {
            return refuse("only a sound that is analyzed takes a tempo");
        }
        if (kTempo < static_cast<std::int64_t>(audio::kLowestStatedTempo) ||
            kTempo > static_cast<std::int64_t>(audio::kHighestStatedTempo)) {
            return refuse("a sound's tempo is 30 to 300 beats a minute");
        }
        normalized += std::string{kStatedTempo} + std::to_string(kTempo);
    }
    return normalized;
}

/// The clip's analysis, as the subasset `analysis/sound`, by what follows `;analyze`
/// in its settings.
result::Result<Subasset> analysisOf(const audio::Clip& clip, std::string_view stated) {
    std::optional<float> tempo;
    if (stated.starts_with(kStatedTempo)) {
        std::uint32_t beats = 0;
        const std::string_view kNumber = stated.substr(kStatedTempo.size());
        std::from_chars(kNumber.data(), kNumber.data() + kNumber.size(), beats);
        tempo = static_cast<float>(beats);
    }
    RAWFRAME_TRY_ASSIGN(const sound_analysis::SoundAnalysis kAnalysis, audio::analyzeClip(clip, tempo));
    return Subasset{.key = std::string{sound_analysis::kSoundAnalysisSubasset},
                    .type = content::ResourceTypeId{sound_analysis::kSoundAnalysisType},
                    .representation = *content::RepresentationId::parse(sound_analysis::kSoundAnalysisRepresentation),
                    .bytes = sound_analysis::write(kAnalysis)};
}

result::Result<Artifact> cookSound(std::span<const std::byte> source, std::string_view settings, Reads& reads) {
    RAWFRAME_TRY_ASSIGN(const audio::Clip kClip, audio_import::importSound(source));
    if (const std::size_t kAt = settings.find(kAnalyzed); kAt != std::string_view::npos) {
        RAWFRAME_TRY_ASSIGN(Artifact made, cookSound(source, settings.substr(0, kAt), reads));
        RAWFRAME_TRY_ASSIGN(Subasset analysis, analysisOf(kClip, settings.substr(kAt + kAnalyzed.size())));
        made.subassets.push_back(std::move(analysis));
        return made;
    }
    // Opus is decoded at one rate whatever the clip's is.
    const auto kDecoded = [&kClip](std::uint32_t rate) {
        const auto kFrames = static_cast<std::int64_t>(static_cast<std::uint64_t>(kClip.frames()) * rate / kClip.rate);
        return std::vector<std::pair<std::string, std::int64_t>>{
            {std::string{kDecodedSoundBytes}, kFrames * kClip.channels * static_cast<std::int64_t>(sizeof(float))}};
    };
    if (settings == "tier=wave") {
        auto report = kDecoded(kClip.rate);
        report.emplace_back(kWaveSound, 1);
        return Artifact{.type = kSoundClipType,
                        .representation = *content::RepresentationId::parse("rawframe.audio.wave"),
                        .bytes = audio_import::cook(kClip),
                        .subassets = {},
                        .report = std::move(report)};
    }
    constexpr std::string_view kPrefix = "tier=opus;bitrate=";
    std::uint32_t bitrate = 0;
    const std::string_view kNumber = settings.substr(kPrefix.size());
    std::from_chars(kNumber.data(), kNumber.data() + kNumber.size(), bitrate);
    RAWFRAME_TRY_ASSIGN(std::vector<std::byte> bytes, audio_import::cookOpus(kClip, {.bitrate = bitrate}));
    return Artifact{.type = kSoundClipType,
                    .representation = *content::RepresentationId::parse("rawframe.audio.opus"),
                    .bytes = std::move(bytes),
                    .subassets = {},
                    .report = kDecoded(audio::kOpusRate)};
}

} // namespace

constexpr std::array<std::string_view, 2> kTiers = {"wave", "opus"};
constexpr std::array<SettingField, 4> kFields = {
    SettingField{.name = "tier", .kind = SettingField::Kind::Text, .fallback = "wave", .choices = kTiers},
    SettingField{.name = "bitrate", .kind = SettingField::Kind::Integer, .fallback = "0"},
    SettingField{.name = "analyze", .kind = SettingField::Kind::Truth, .fallback = "false"},
    SettingField{.name = "tempo", .kind = SettingField::Kind::Integer, .fallback = "0"}};

Importer audioImporter() noexcept {
    return Importer{
        .identity = "rawframe.audio", .fields = kFields, .normalize = &normalize, .cook = &cookSound, .slow = true};
}

} // namespace rawframe::cook
