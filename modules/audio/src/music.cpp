#include "rawframe/audio/music.h"

#include "fields.h"
#include "rawframe/audio/errors.h"
#include "rawframe/base/hex64.h"
#include "rawframe/document/json.h"
#include "rawframe/world/random.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace rawframe::audio {

namespace {

using document::invalid;
using document::Record;
using document::Value;

constexpr std::array<std::string_view, 5> kDocumentFields = {
    "kind", "formatVersion", "clips", "transitions", "playlists"};
constexpr std::array<std::string_view, 5> kClipFields = {"name", "tempo", "beatsPerBar", "bars", "stems"};
constexpr std::array<std::string_view, 3> kStemFields = {"name", "sound", "volume"};
constexpr std::array<std::string_view, 6> kTransitionFields = {"from", "to", "on", "fadeOut", "fadeIn", "through"};
constexpr std::array<std::string_view, 3> kPlaylistFields = {"name", "clips", "shuffle"};

constexpr std::array<std::pair<std::string_view, MusicOn>, 4> kOns = {{
    {"now", MusicOn::Now},
    {"beat", MusicOn::Beat},
    {"bar", MusicOn::Bar},
    {"end", MusicOn::End},
}};

std::string at(std::string_view path, std::size_t index) {
    return std::string{path} + "[" + std::to_string(index) + "]";
}

/// A list field's items, one to `most` of them; absent is none when
/// `required` is false, and present it is not empty.
result::Result<const Value*>
list(const Record& record, std::string_view field, std::size_t most, bool required, std::string_view why) {
    RAWFRAME_TRY_ASSIGN(const Value* value,
                        required ? record.required(field, Value::Kind::Array)
                                 : record.optional(field, Value::Kind::Array));
    if (value == nullptr) {
        return value;
    }
    if (value->items().empty()) {
        if (!required) {
            return document::notCanonical(record.pathOf(field), "a field at its default is omitted");
        }
        return invalid(record.pathOf(field), why);
    }
    if (value->items().size() > most) {
        return invalid(record.pathOf(field), why);
    }
    return value;
}

/// The document's reading: clips, then the playlists, whose names the
/// transitions name after the clips'.
class Reader {
public:
    explicit Reader(const MusicLimits& limits) noexcept : limits_(limits) {
    }

    result::Status clips(const Record& root) {
        RAWFRAME_TRY_ASSIGN(const Value* items,
                            list(root, "clips", limits_.maximumClips, true, "a music document has 1 to 64 clips"));
        for (std::size_t index = 0; index < items->items().size(); ++index) {
            RAWFRAME_TRY_ASSIGN(const Record kRecord,
                                Record::of(items->items()[index], kClipFields, at(root.pathOf("clips"), index)));
            MusicClip clip;
            RAWFRAME_TRY_ASSIGN(clip.name, name(kRecord));
            RAWFRAME_TRY_ASSIGN(const Value* tempo, kRecord.required("tempo", Value::Kind::Number));
            clip.tempo = *tempo->real();
            if (!(clip.tempo >= limits_.lowestTempo && clip.tempo <= limits_.highestTempo)) {
                return invalid(kRecord.pathOf("tempo"), "a tempo is 20 to 400 beats a minute");
            }
            RAWFRAME_TRY_ASSIGN(const std::int64_t kBeats, kRecord.integer("beatsPerBar", 4));
            if (kBeats < 1 || kBeats > limits_.maximumBeatsPerBar) {
                return invalid(kRecord.pathOf("beatsPerBar"), "a bar has 1 to 32 beats");
            }
            clip.beatsPerBar = static_cast<std::uint32_t>(kBeats);
            RAWFRAME_TRY_ASSIGN(const std::int64_t kBars, kRecord.integer("bars"));
            if (kBars < 1 || kBars > limits_.maximumBars) {
                return invalid(kRecord.pathOf("bars"), "a clip is 1 to 1,024 bars long");
            }
            clip.bars = static_cast<std::uint32_t>(kBars);
            RAWFRAME_TRY_ASSIGN(const Value* stems,
                                list(kRecord, "stems", limits_.maximumStems, true, "a clip has 1 to 8 stems"));
            for (std::size_t stem = 0; stem < stems->items().size(); ++stem) {
                RAWFRAME_TRY_ASSIGN(const Record kStem,
                                    Record::of(stems->items()[stem], kStemFields, at(kRecord.pathOf("stems"), stem)));
                MusicStem made;
                RAWFRAME_TRY_ASSIGN(const std::string_view kName, kStem.text("name"));
                if (!machineName(kName, limits_.maximumNameLength)) {
                    return invalid(kStem.pathOf("name"),
                                   "a name is a lowercase letter, then letters, digits, or underscores");
                }
                if (std::ranges::contains(clip.stems, kName, &MusicStem::name)) {
                    return invalid(kStem.pathOf("name"), "a stem's name is used once in its clip");
                }
                made.name = std::string{kName};
                RAWFRAME_TRY_ASSIGN(const std::string_view kSound, kStem.text("sound"));
                const auto kParsed = base::parseHex64(kSound);
                if (!kParsed || *kParsed == 0) {
                    return invalid(kStem.pathOf("sound"),
                                   "an identity is 16 lowercase hexadecimal digits, not all nought");
                }
                made.sound = *kParsed;
                RAWFRAME_TRY_ASSIGN(made.volume, decibels(kStem, "volume"));
                clip.stems.push_back(std::move(made));
            }
            music.clips.push_back(std::move(clip));
        }
        return {};
    }

    result::Status playlists(const Record& root) {
        RAWFRAME_TRY_ASSIGN(
            const Value* items,
            list(root, "playlists", limits_.maximumPlaylists, false, "a music document has at most 32 playlists"));
        if (items == nullptr) {
            return {};
        }
        for (std::size_t index = 0; index < items->items().size(); ++index) {
            RAWFRAME_TRY_ASSIGN(
                const Record kRecord,
                Record::of(items->items()[index], kPlaylistFields, at(root.pathOf("playlists"), index)));
            MusicPlaylist playlist;
            RAWFRAME_TRY_ASSIGN(playlist.name, name(kRecord));
            RAWFRAME_TRY_ASSIGN(
                const Value* clips,
                list(kRecord, "clips", limits_.maximumPlaylistClips, true, "a playlist has 1 to 64 clips"));
            for (std::size_t clip = 0; clip < clips->items().size(); ++clip) {
                const std::string kPath = at(kRecord.pathOf("clips"), clip);
                const auto kName = clips->items()[clip].text();
                const auto kClip = kName ? clipNamed(*kName) : std::nullopt;
                if (!kClip) {
                    return invalid(kPath, "a playlist names clips of the document");
                }
                playlist.clips.push_back(*kClip);
            }
            RAWFRAME_TRY_ASSIGN(playlist.shuffle, kRecord.truth("shuffle", false));
            music.playlists.push_back(std::move(playlist));
        }
        return {};
    }

    result::Status transitions(const Record& root) {
        RAWFRAME_TRY_ASSIGN(const Value* items,
                            list(root,
                                 "transitions",
                                 limits_.maximumTransitions,
                                 false,
                                 "a music document has at most 256 transitions"));
        if (items == nullptr) {
            return {};
        }
        for (std::size_t index = 0; index < items->items().size(); ++index) {
            RAWFRAME_TRY_ASSIGN(
                const Record kRecord,
                Record::of(items->items()[index], kTransitionFields, at(root.pathOf("transitions"), index)));
            MusicTransition made;
            RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kFrom, kRecord.optionalText("from"));
            if (kFrom) {
                made.from = clipNamed(*kFrom);
                if (!made.from) {
                    return invalid(kRecord.pathOf("from"), "a transition is from a clip of the document");
                }
            }
            RAWFRAME_TRY_ASSIGN(const std::string_view kTo, kRecord.text("to"));
            const auto kTarget = named(kTo);
            if (!kTarget) {
                return invalid(kRecord.pathOf("to"), "a transition is to a clip or a playlist of the document");
            }
            made.to = *kTarget;
            const bool kTwice = std::ranges::any_of(music.transitions, [&made](const MusicTransition& other) {
                return other.from == made.from && other.to == made.to;
            });
            if (kTwice) {
                return invalid(kRecord.pathOf("to"), "a transition from one clip to one name is given once");
            }
            RAWFRAME_TRY_ASSIGN(made.on, closedWord(kRecord, "on", kOns));
            RAWFRAME_TRY_ASSIGN(made.fadeOut, fade(kRecord, "fadeOut"));
            RAWFRAME_TRY_ASSIGN(made.fadeIn, fade(kRecord, "fadeIn"));
            RAWFRAME_TRY_ASSIGN(const std::optional<std::string_view> kThrough, kRecord.optionalText("through"));
            if (kThrough) {
                made.through = clipNamed(*kThrough);
                if (!made.through) {
                    return invalid(kRecord.pathOf("through"), "a transition goes through a clip of the document");
                }
            }
            music.transitions.push_back(made);
        }
        return {};
    }

    MusicDeclaration music;

private:
    /// A clip's or a playlist's name, used once among both.
    result::Result<std::string> name(const Record& record) const {
        RAWFRAME_TRY_ASSIGN(const std::string_view kName, record.text("name"));
        if (!machineName(kName, limits_.maximumNameLength)) {
            return invalid(record.pathOf("name"), "a name is a lowercase letter, then letters, digits, or underscores");
        }
        if (named(kName)) {
            return invalid(record.pathOf("name"), "a clip's or a playlist's name is used once");
        }
        return std::string{kName};
    }

    [[nodiscard]] std::optional<std::size_t> clipNamed(std::string_view name) const {
        const auto kFound = std::ranges::find(music.clips, name, &MusicClip::name);
        return kFound == music.clips.end() ? std::nullopt
                                           : std::optional{static_cast<std::size_t>(kFound - music.clips.begin())};
    }

    [[nodiscard]] std::optional<std::size_t> named(std::string_view name) const {
        if (const auto kClip = clipNamed(name)) {
            return kClip;
        }
        const auto kFound = std::ranges::find(music.playlists, name, &MusicPlaylist::name);
        return kFound == music.playlists.end()
                   ? std::nullopt
                   : std::optional{music.clips.size() + static_cast<std::size_t>(kFound - music.playlists.begin())};
    }

    result::Result<float> fade(const Record& record, std::string_view field) const {
        RAWFRAME_TRY_ASSIGN(const double kSeconds, record.real(field, 0.0));
        if (!(kSeconds >= 0 && kSeconds <= limits_.longestFade)) {
            return invalid(record.pathOf(field), "a fade is nought to 60 seconds");
        }
        return static_cast<float>(kSeconds);
    }

    MusicLimits limits_;
};

std::unexpected<result::Error> refuse(AudioError error, std::string_view why) {
    return std::unexpected<result::Error>{
        result::fail(result::ErrorClass::InvalidArgument, kAudioDomain, code(error), why).error()};
}

/// Silence, in decibels: a level at or below it is none.
constexpr float kSilence = -80;

/// The changes handled in one update at most: a change and the clips it
/// begins, bounded however short the clips.
constexpr int kMostChangesPerUpdate = 16;
/// The frames a start waits for its grid at most: years, and still exact.
constexpr double kFarthest = 1e15;

} // namespace

result::Result<MusicDeclaration> readMusic(std::string_view text, const MusicLimits& limits) {
    RAWFRAME_TRY_ASSIGN(const Value kRoot, document::parseCanonical(text));
    const Value* version = kRoot.find("formatVersion");
    if (version == nullptr || version->integer() != 1) {
        return invalid("formatVersion", "the format version is 1");
    }
    RAWFRAME_TRY_ASSIGN(const Record kRecord, Record::of(kRoot, kDocumentFields, "$"));
    RAWFRAME_TRY_ASSIGN(const std::string_view kKind, kRecord.text("kind"));
    if (kKind != "audio.music") {
        return invalid(kRecord.pathOf("kind"), "the kind is audio.music");
    }
    Reader reader{limits};
    RAWFRAME_TRY(reader.clips(kRecord));
    RAWFRAME_TRY(reader.playlists(kRecord));
    RAWFRAME_TRY(reader.transitions(kRecord));
    return std::move(reader.music);
}

struct Music::State {
    Sounds* sounds = nullptr;
    Mixer* mixer = nullptr;
    MusicDeclaration declaration;
    MusicSettings settings;
    MusicStatistics statistics;
    /// Each clip's first stem in `stems`, and each stem's sound.
    std::vector<std::size_t> firstStem;
    std::vector<std::size_t> stems;
    /// Each stem name's level: where it is, where it goes, and decibels a
    /// second toward there.
    struct Level {
        std::string name;
        float now = 0;
        float target = 0;
        float rate = 0;
    };
    std::vector<Level> levels;

    /// A clip handed to the mixer: from which frame to which, its fade in,
    /// and its stems' instances by their place in `stems`.
    struct Segment {
        std::size_t clip = 0;
        std::uint64_t start = 0;
        std::uint64_t end = 0;
        float fadeIn = 0;
        std::vector<std::pair<std::size_t, Instance>> playing;
    };
    std::vector<Segment> segments;

    /// A change not yet handed to the mixer: to `to` (none to stop), from
    /// `frame`, which is where `on` lands or, `every` above nought, on a
    /// grid of so many frames.
    struct Pending {
        std::optional<std::size_t> to;
        std::uint64_t frame = 0;
        MusicOn on = MusicOn::Now;
        std::uint64_t every = 0;
        float fadeOut = 0;
        float fadeIn = 0;
        std::optional<std::size_t> through;
    };
    std::optional<Pending> pending;
    /// What follows the clip playing at its end: a playlist and the place
    /// in its round, or the clip again; and a target a through clip leads
    /// to, with its fade in.
    std::optional<std::size_t> playlist;
    std::vector<std::size_t> round;
    std::size_t place = 0;
    std::optional<std::size_t> after;
    float afterFadeIn = 0;
    bool playing = false;
    world::Pcg32 random = world::deriveStream(world::RootSeed{0}, "rawframe.audio", "music");

    [[nodiscard]] double framesOf(double seconds) const noexcept {
        return seconds * static_cast<double>(mixer->rate());
    }
    [[nodiscard]] double beatFrames(std::size_t clip) const noexcept {
        return framesOf(60.0 / declaration.clips[clip].tempo);
    }
    [[nodiscard]] std::uint64_t clipFrames(std::size_t clip) const noexcept {
        const MusicClip& kClip = declaration.clips[clip];
        return static_cast<std::uint64_t>(
            std::llround(beatFrames(clip) * static_cast<double>(kClip.beatsPerBar) * static_cast<double>(kClip.bars)));
    }

    /// The segment sounding at `frame`, or the last one handed over.
    [[nodiscard]] const Segment* segmentAt(std::uint64_t frame) const noexcept {
        for (auto segment = segments.rbegin(); segment != segments.rend(); ++segment) {
            if (segment->start <= frame) {
                return &*segment;
            }
        }
        return segments.empty() ? nullptr : &segments.front();
    }

    /// The first frame from `earliest` a change is heard on cleanly.
    [[nodiscard]] std::uint64_t soonest() const noexcept {
        return mixer->clock() + static_cast<std::uint64_t>(framesOf(settings.marginSeconds));
    }

    /// Where the music goes: a clip or a playlist, or none for silence.
    [[nodiscard]] std::optional<std::size_t> goal() const noexcept {
        if (!playing) {
            return std::nullopt;
        }
        return after ? *after : playlist ? declaration.clips.size() + *playlist : segments.back().clip;
    }

    /// The first frame from `earliest` that `on` lands on. A clip handed
    /// over but not begun has its start to land on; past the last one's end
    /// its bars go on.
    [[nodiscard]] std::uint64_t landing(MusicOn on, std::uint64_t earliest) const noexcept {
        const Segment* segment = playing ? segmentAt(earliest) : nullptr;
        if (segment == nullptr || on == MusicOn::Now) {
            return earliest;
        }
        const MusicClip& kClip = declaration.clips[segment->clip];
        if (earliest > segment->end) {
            const double kBar = beatFrames(segment->clip) * kClip.beatsPerBar;
            const double kBars = std::ceil(static_cast<double>(earliest - segment->end) / kBar);
            return segment->end + static_cast<std::uint64_t>(std::llround(kBars * kBar));
        }
        if (on == MusicOn::End) {
            return segment->end;
        }
        if (earliest <= segment->start) {
            return segment->start;
        }
        const double kStep = beatFrames(segment->clip) * (on == MusicOn::Bar ? kClip.beatsPerBar : 1);
        const double kSteps = std::ceil(static_cast<double>(earliest - segment->start) / kStep);
        return std::min(segment->end, segment->start + static_cast<std::uint64_t>(std::llround(kSteps * kStep)));
    }

    [[nodiscard]] const MusicTransition* transition(std::size_t to) const noexcept {
        const Segment* current = playing && !segments.empty() ? &segments.back() : nullptr;
        if (current != nullptr) {
            for (const MusicTransition& each : declaration.transitions) {
                if (each.from == current->clip && each.to == to) {
                    return &each;
                }
            }
        }
        for (const MusicTransition& each : declaration.transitions) {
            if (!each.from && each.to == to) {
                return &each;
            }
        }
        return nullptr;
    }

    [[nodiscard]] float levelOf(std::string_view name) const noexcept {
        const auto kFound = std::ranges::find(levels, name, &Level::name);
        return kFound == levels.end() ? 0.0F : kFound->now;
    }

    /// A stem's decibels at `now`: its name's level, its trim, and its
    /// segment's fade in.
    [[nodiscard]] float stemLevel(const Segment& segment, std::size_t stem, std::uint64_t now) const noexcept {
        const MusicStem& kStem = declaration.clips[segment.clip].stems[stem - firstStem[segment.clip]];
        float level = levelOf(kStem.name) + kStem.volume;
        if (segment.fadeIn > 0) {
            const double kIn = now > segment.start ? static_cast<double>(now - segment.start) : 0.0;
            const double kShare = kIn / framesOf(segment.fadeIn);
            if (kShare < 1) {
                level += kShare > 0 ? 20.0F * static_cast<float>(std::log10(kShare)) : kSilence;
            }
        }
        return level;
    }

    /// Hands clip `clip`'s stems to the mixer from frame `start`.
    void begin(std::size_t clip, std::uint64_t start, float fadeIn) {
        Segment made{.clip = clip, .start = start, .end = start + clipFrames(clip), .fadeIn = fadeIn, .playing = {}};
        const std::size_t kCount = declaration.clips[clip].stems.size();
        for (std::size_t stem = firstStem[clip]; stem < firstStem[clip] + kCount; ++stem) {
            auto instance = sounds->play(stems[stem], std::nullopt, std::nullopt, {}, start);
            if (!instance.has_value()) {
                ++statistics.refused;
                continue;
            }
            made.playing.emplace_back(stem, *instance);
        }
        for (const auto& [kStem, kInstance] : made.playing) {
            sounds->setLevel(kInstance, stemLevel(made, kStem, start));
        }
        ++statistics.clips;
        segments.push_back(std::move(made));
    }

    /// Goes to clip or playlist `to` from frame `start`.
    void enter(std::size_t to, std::uint64_t start, float fadeIn) {
        if (to < declaration.clips.size()) {
            playlist.reset();
            begin(to, start, fadeIn);
            return;
        }
        playlist = to - declaration.clips.size();
        shuffle();
        begin(round[0], start, fadeIn);
    }

    /// A new round of the playlist, shuffled if it says so.
    void shuffle() {
        round = declaration.playlists[*playlist].clips;
        place = 0;
        if (declaration.playlists[*playlist].shuffle) {
            for (std::size_t index = round.size(); index > 1; --index) {
                std::swap(round[index - 1], round[random.nextU64() % index]);
            }
        }
    }

    /// The clip after the one ending: the target of a through clip, the
    /// playlist's next, or the same clip again.
    void next(std::uint64_t start) {
        const Segment& kEnding = segments.back();
        // A looping stem would sound on past its clip's end.
        for (const auto& [kStem, kInstance] : kEnding.playing) {
            if (sounds->declaration(stems[kStem])->loop) {
                sounds->stop(kInstance, 0, kEnding.end);
            }
        }
        if (after) {
            const std::size_t kTo = *after;
            after.reset();
            enter(kTo, start, afterFadeIn);
            return;
        }
        if (playlist) {
            if (++place >= round.size()) {
                shuffle();
            }
            begin(round[place], start, 0);
            return;
        }
        begin(kEnding.clip, start, 0);
    }

    /// Hands the pending change to the mixer.
    void change(const Pending& kChange) {
        // What sounds from its frame fades out there; what was to begin
        // after it never sounds.
        for (Segment& segment : segments) {
            for (const auto& [kStem, kInstance] : segment.playing) {
                sounds->stop(kInstance, kChange.fadeOut, kChange.frame);
            }
            segment.end = std::min(segment.end, std::max(segment.start, kChange.frame));
        }
        std::erase_if(segments, [&kChange](const Segment& segment) {
            return segment.start >= kChange.frame && segment.start == segment.end;
        });
        after.reset();
        if (!kChange.to) {
            playing = false;
            playlist.reset();
            return;
        }
        playing = true;
        if (kChange.through) {
            playlist.reset();
            begin(*kChange.through, kChange.frame, 0);
            after = kChange.to;
            afterFadeIn = kChange.fadeIn;
            return;
        }
        enter(*kChange.to, kChange.frame, kChange.fadeIn);
    }

    /// Forgets clips past whose end `now` is and whose stems have all
    /// ended, but the last.
    void forget(std::uint64_t now) {
        for (Segment& segment : segments) {
            std::erase_if(segment.playing, [this](const std::pair<std::size_t, Instance>& stem) {
                return sounds->state(stem.second) == InstanceState::Finished;
            });
        }
        if (segments.size() > 1) {
            const auto kLast = std::prev(segments.end());
            segments.erase(std::remove_if(segments.begin(),
                                          kLast,
                                          [now](const Segment& segment) {
                                              return segment.end <= now && segment.playing.empty();
                                          }),
                           kLast);
        }
    }
};

bool playsAsStem(const SoundDeclaration& sound) noexcept {
    return !sound.attenuation && sound.loading != Loading::OnDemand;
}

Music::Music(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Music::~Music() = default;

result::Result<std::unique_ptr<Music>> Music::create(Sounds& sounds,
                                                     Mixer& mixer,
                                                     MusicDeclaration declaration,
                                                     std::span<const std::size_t> stems,
                                                     const MusicSettings& settings) {
    auto state = std::make_unique<State>();
    std::size_t count = 0;
    for (const MusicClip& clip : declaration.clips) {
        state->firstStem.push_back(count);
        count += clip.stems.size();
        for (const MusicStem& stem : clip.stems) {
            if (!std::ranges::contains(state->levels, stem.name, &State::Level::name)) {
                state->levels.push_back(State::Level{.name = stem.name});
            }
        }
    }
    if (stems.size() != count) {
        return refuse(AudioError::BadPlay, "music has a sound for each of its stems");
    }
    for (const std::size_t kSound : stems) {
        const SoundDeclaration* kDeclared = sounds.declaration(kSound);
        if (kDeclared == nullptr || !playsAsStem(*kDeclared)) {
            return refuse(AudioError::BadPlay, "a stem's sound is one the Sounds have, neither spatial nor on demand");
        }
    }
    if (!(settings.leadSeconds > 0) || !(settings.marginSeconds >= 0) ||
        settings.marginSeconds > settings.leadSeconds) {
        return refuse(AudioError::BadSettings, "music hands changes to the mixer ahead, by more than its margin");
    }
    state->sounds = &sounds;
    state->mixer = &mixer;
    state->declaration = std::move(declaration);
    state->stems.assign(stems.begin(), stems.end());
    state->settings = settings;
    return std::unique_ptr<Music>{new Music{std::move(state)}};
}

bool Music::play(std::string_view name, std::optional<double> grid) {
    State& state = *state_;
    const MusicDeclaration& kDeclared = state.declaration;
    std::optional<std::size_t> to;
    if (const auto kClip = std::ranges::find(kDeclared.clips, name, &MusicClip::name); kClip != kDeclared.clips.end()) {
        to = static_cast<std::size_t>(kClip - kDeclared.clips.begin());
    } else if (const auto kList = std::ranges::find(kDeclared.playlists, name, &MusicPlaylist::name);
               kList != kDeclared.playlists.end()) {
        to = kDeclared.clips.size() + static_cast<std::size_t>(kList - kDeclared.playlists.begin());
    }
    if (!to) {
        return false;
    }
    // What a change already goes to stays, and what plays plays on.
    if (state.pending && state.pending->to == to) {
        return true;
    }
    if (state.goal() == to) {
        state.pending.reset();
        return true;
    }
    const std::uint64_t kEarliest = state.soonest();
    const MusicTransition* kWay = state.transition(*to);
    State::Pending change{.to = to};
    if (kWay != nullptr) {
        change.fadeIn = kWay->fadeIn;
    }
    if (state.playing) {
        change.on = kWay != nullptr ? kWay->on : MusicOn::Now;
        change.fadeOut = kWay != nullptr ? kWay->fadeOut : 0.0F;
        change.through = kWay != nullptr ? kWay->through : std::nullopt;
        change.frame = state.landing(change.on, kEarliest);
    } else if (grid && std::isfinite(*grid)) {
        // From silence, the next bar of the outside grid, in the first
        // clip's bars, or its first where it has yet to begin.
        const std::size_t kFirst =
            *to < kDeclared.clips.size() ? *to : kDeclared.playlists[*to - kDeclared.clips.size()].clips[0];
        const double kBar = 60.0 / kDeclared.clips[kFirst].tempo * kDeclared.clips[kFirst].beatsPerBar;
        const double kLeft = *grid < 0 ? -*grid : (std::ceil(*grid / kBar) * kBar) - *grid;
        change.every = static_cast<std::uint64_t>(std::llround(state.framesOf(kBar)));
        change.frame = state.mixer->clock() + static_cast<std::uint64_t>(std::min(state.framesOf(kLeft), kFarthest));
        while (change.frame < kEarliest) {
            change.frame += change.every;
        }
    } else {
        change.frame = kEarliest;
    }
    state.pending = change;
    return true;
}

void Music::stop(float fade, MusicOn on) {
    State& state = *state_;
    state.pending.reset();
    if (state.playing) {
        state.pending = State::Pending{.to = std::nullopt,
                                       .frame = state.landing(on, state.soonest()),
                                       .on = on,
                                       .fadeOut = std::isfinite(fade) ? std::clamp(fade, 0.0F, 60.0F) : 0.0F};
    }
}

bool Music::setLevel(std::string_view stem, float decibels, float seconds) {
    State& state = *state_;
    const auto kFound = std::ranges::find(state.levels, stem, &State::Level::name);
    if (kFound == state.levels.end() || std::isnan(decibels)) {
        return false;
    }
    kFound->target = std::clamp(decibels, kSilence, 24.0F);
    const float kDistance = std::abs(kFound->target - kFound->now);
    if (!(seconds > 0) || !std::isfinite(seconds)) {
        kFound->now = kFound->target;
        kFound->rate = 0;
    } else {
        kFound->rate = kDistance / seconds;
    }
    return true;
}

void Music::update(float seconds) {
    State& state = *state_;
    const std::uint64_t kNow = state.mixer->clock();
    const std::uint64_t kHorizon = kNow + static_cast<std::uint64_t>(state.framesOf(state.settings.leadSeconds));
    if (state.pending && state.pending->frame < kNow) {
        State::Pending& missed = *state.pending;
        if (missed.every == 0) {
            missed.frame = state.landing(missed.on, state.soonest());
        } else {
            missed.frame += (((state.soonest() - missed.frame) / missed.every) + 1) * missed.every;
        }
    }
    for (int handled = 0; handled < kMostChangesPerUpdate; ++handled) {
        if (state.pending && state.pending->frame <= kHorizon) {
            const State::Pending kChange = *state.pending;
            state.pending.reset();
            state.change(kChange);
        } else if (state.playing && !state.segments.empty() && state.segments.back().end <= kHorizon) {
            const std::uint64_t kEnd = state.segments.back().end;
            state.next(kEnd < kNow ? state.landing(MusicOn::End, state.soonest()) : kEnd);
        } else {
            break;
        }
    }
    for (State::Level& level : state.levels) {
        if (level.now != level.target) {
            const float kStep = std::isfinite(seconds) && seconds > 0 ? level.rate * seconds : 0.0F;
            level.now = level.now < level.target ? std::min(level.target, level.now + kStep)
                                                 : std::max(level.target, level.now - kStep);
        }
    }
    for (const State::Segment& segment : state.segments) {
        for (const auto& [kStem, kInstance] : segment.playing) {
            state.sounds->setLevel(kInstance, state.stemLevel(segment, kStem, kNow));
        }
    }
    state.forget(kNow);
}

MusicPosition Music::position() const {
    const State& state = *state_;
    const std::uint64_t kNow = state.mixer->clock();
    const State::Segment* segment = state.segmentAt(kNow);
    if (segment == nullptr || kNow < segment->start || kNow >= segment->end) {
        return {};
    }
    const MusicClip& kClip = state.declaration.clips[segment->clip];
    const double kBeats = static_cast<double>(kNow - segment->start) / state.beatFrames(segment->clip);
    const double kWhole = std::floor(kBeats);
    const auto kBeat = static_cast<std::uint64_t>(kWhole);
    return MusicPosition{.clip = segment->clip,
                         .bar = kBeat / kClip.beatsPerBar,
                         .beat = static_cast<std::uint32_t>(kBeat % kClip.beatsPerBar),
                         .fraction = kBeats - kWhole};
}

const MusicStatistics& Music::statistics() const noexcept {
    return state_->statistics;
}

} // namespace rawframe::audio
