#include "rawframe/audio/controls.h"
#include "rawframe/audio/decode.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/audio/music.h"
#include "rawframe/audio/output.h"
#include "rawframe/audio/snapshots.h"
#include "rawframe/audio/sounds.h"
#include "rawframe/base/steps.h"
#include "rawframe/composition/composition.h"
#include "rawframe/composition/configuration.h"
#include "rawframe/content/source.h"
#include "rawframe/content/store.h"
#include "rawframe/game_content/game_content.h"
#include "rawframe/view/headset.h"
#include "rawframe/world_audio/attendance.h"
#include "rawframe/world_audio/background.h"
#include "rawframe/world_audio/errors.h"
#include "rawframe/world_audio/frame_sink.h"
#include "rawframe/world_audio/headphones.h"
#include "rawframe/world_audio/registrar.h"
#include "rawframe/world_audio/sound_loader.h"
#include "rawframe/world_audio/world_audio.h"
#include "rawframe/world_kest/client_statics.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/shown_riders.h"
#include "rawframe/world_kest/volumes.h"
#include "rawframe/world_replication/client_worlds.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if RAWFRAME_FILE_SYSTEM
#include <fstream>
#endif

namespace rawframe::world_audio {

namespace {

using diagnostics::EventIdentity;

constexpr EventIdentity kRecording{"audio", "recording_summary"};
constexpr EventIdentity kPlaying{"audio", "playing_summary"};
constexpr EventIdentity kUnheard{"audio", "output_unavailable"};
constexpr EventIdentity kSilent{"audio", "game_silent"};
constexpr EventIdentity kSuspended{"audio", "output_suspended"};
constexpr EventIdentity kResumed{"audio", "output_resumed"};
constexpr EventIdentity kMoved{"audio", "output_moved"};
constexpr EventIdentity kUnread{"audio", "sounds_unavailable"};
constexpr EventIdentity kUnreadSound{"audio", "sound_unavailable"};
constexpr EventIdentity kSoundsRead{"audio", "sounds_read"};
constexpr EventIdentity kSoundReloaded{"audio", "sound_reloaded"};
constexpr EventIdentity kMusicUnheard{"audio", "music_unavailable"};
constexpr EventIdentity kMusicUnknown{"audio", "music_unknown"};
constexpr EventIdentity kStemUnheard{"audio", "music_stem_unheard"};
constexpr EventIdentity kControlUndecided{"audio", "control_undecided"};
constexpr EventIdentity kPastFull{"audio", "mix_past_full_scale"};
constexpr EventIdentity kBroken{"audio", "mix_broken"};
constexpr EventIdentity kVoicesFull{"audio", "voices_full"};
constexpr EventIdentity kSoundsFull{"audio", "sounds_full"};
constexpr EventIdentity kPriorityLost{"audio", "priority_sound_lost"};
constexpr std::size_t kMostUnknownSaid = 64;
constexpr EventIdentity kNoHeadphones{"audio", "headphones_unavailable"};
constexpr EventIdentity kSoundNotReloaded{"audio", "sound_reload_failed"};
constexpr std::string_view kMaybe[] = {world_replication::kClientWorlds.name,
                                       game_content::kGameContent.name,
                                       world_kest::kGameFiles.name,
                                       world_kest::kPresentedVolumes.name,
                                       world_kest::kShownRiders.name,
                                       world_kest::kHeardLevels.name,
                                       world_kest::kClientStatics.name,
                                       view::kHeadsetEyes.name,
                                       kFrameSink.name};
constexpr std::uint32_t kRecordingRate = 48'000;
static_assert(world_kest::kHeardBands == audio::kSpectrumBands);
static_assert(world_kest::kHeardSilence == audio::kSilentBand);

/// A linear amplitude in decibels, kHeardSilence for none.
float decibelsOf(float amplitude) noexcept {
    return amplitude > 0 ? std::max(world_kest::kHeardSilence, 20.0F * std::log10(amplitude))
                         : world_kest::kHeardSilence;
}

/// How long what a World made heard fades out as it goes away, in seconds.
constexpr float kLeavingSeconds = 0.25F;

/// A sound's identity as its game writes it, 16 lowercase hexadecimal
/// digits: a log's integers are signed, and JSON readers round past 2^53.
std::string identityText(std::uint64_t id) {
    std::array<char, 16> digits{};
    const char* const kEnd = std::to_chars(digits.data(), digits.data() + digits.size(), id, 16).ptr;
    std::string text(digits.size() - static_cast<std::size_t>(kEnd - digits.data()), '0');
    text.append(std::string_view{digits.data(), kEnd});
    return text;
}

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, WorldAudioError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kWorldAudioDomain, code(error), why).error()};
}

/// Each emitter component's cues, in the game's order, for a summary.
std::string emitterCuesOf(const WorldAudioStatistics& heard) {
    std::string made;
    for (const std::uint64_t kCues : heard.emitterCues) {
        made += (made.empty() ? "" : " ") + std::to_string(kCues);
    }
    return made;
}

/// One client's mirrored World heard as its player would hear it: the
/// game's sounds on a mixer at a rate, the listener bound to the player.
struct Hearing {
    world_replication::ClientWorlds* clients = nullptr;
    /// A headset's eyes, whose head turns the listener.
    const view::HeadsetEyes* eyes = nullptr;
    std::uint64_t client = 0;
    std::unique_ptr<audio::Mixer> mixer;
    /// Keeps streamed sounds decoded ahead: on the participant's CPU
    /// executor when it plays live, on the frame's own thread when it
    /// renders there.
    std::unique_ptr<audio::Streamer> streamer;
    std::unique_ptr<audio::Sounds> sounds;
    std::size_t master = 0;
    /// How loud it is while the player is at another window.
    audio::Background background;
    WorldAudioSettings settings;
    /// Each effect kind's sound, by kind; nought for none.
    std::vector<std::uint64_t> effectSounds;
    std::vector<world_replication::EffectEvent> effects;
    /// How many of the client's effect events this hearing has read.
    std::uint64_t effectsSeen = 0;
    /// Effects taken back after they were heard: a one-shot already
    /// sounding plays on.
    std::uint64_t takenBack = 0;
    std::unique_ptr<WorldAudio> heard;
    std::optional<execution::MonotonicInstant> last;
    /// What the World was shown at then.
    std::optional<double> shownTo;
    Attendance attendance;
    /// The game's sounds, read by identity from the Runtime's cooked
    /// content, which outlives them.
    std::unique_ptr<SoundLoader> loader;
    bool loaded = false;
    /// Set once its sounds could not be read: the World goes unheard.
    bool failed = false;
    std::uint64_t tick = 0;
    diagnostics::Emitter emitter;
    /// The player's volumes, as the client's present systems set them,
    /// and the revision last given to the mixer; none without a
    /// presentation.
    const world_kest::PresentedVolumes* volumes = nullptr;
    const world_kest::ShownRiders* riders = nullptr;
    std::uint64_t volumesSeen = 0;
    /// Where present systems read what the player hears, each bus a frame;
    /// none without a presentation. Which buses the mixer reads in bands.
    world_kest::HeardLevels* levels = nullptr;
    std::vector<bool> analyzed;
    /// The static bodies a predicting client steps among, heard as walls;
    /// none for a game that predicts no 3D physics.
    const world_kest::ClientStatics* statics = nullptr;
    /// The layout's snapshots and controls over the mixer.
    std::unique_ptr<audio::Snapshots> snapshots;
    /// The game's music, made once its sounds are read.
    std::optional<audio::MusicDeclaration> musicDeclared;
    std::unique_ptr<audio::Music> music;
    /// The names its document lacks that the log told, and whether it told of a
    /// stem that found no voice.
    std::vector<std::string> unknownSaid;
    bool stemUnheardSaid = false;
    bool controlUndecidedSaid = false;
    /// The second in which what passes full scale is weighed: the mixer frame
    /// it began at, and what had passed by then. And whether the log told of it,
    /// and of a mix that is no numbers.
    std::uint64_t weighedFrom = 0;
    std::uint64_t pastBefore = 0;
    bool pastFullSaid = false;
    bool brokenSaid = false;
    /// Whether the log told that a sound was lost for want of a voice, and that one
    /// with a priority was.
    bool voicesFullSaid = false;
    bool priorityLostSaid = false;
    bool soundsFullSaid = false;
    std::unique_ptr<audio::Controls> controls;
    std::uint64_t volumesSet = 0;
    /// What the game offers on headphones, none for one that does not; whether the
    /// player's configuration asks for it, until the game says; and whether the log
    /// told that there is none to have.
    std::unique_ptr<Headphones> headphones;
    bool onHeadphones = false;
    bool noHeadphonesSaid = false;

    /// Loads the game's audio for a mixer at `rate` and starts reading its
    /// sounds from the Runtime's cooked content (`rawframe.content.game`). `key` names the
    /// configuration that asked, for the refusal; `live` decodes streams on
    /// the executor.
    result::Status load(composition::ParticipantContext& context, std::string_view key, std::uint32_t rate, bool live) {
        const composition::Configuration& configuration = context.configuration();
        const world_kest::GameFiles* files = nullptr;
        if (context.has(world_kest::kGameFiles.name)) {
            RAWFRAME_TRY_ASSIGN(files, context.capability(world_kest::kGameFiles));
        }
        if (files == nullptr || !files->named() || !context.has(world_replication::kClientWorlds.name) ||
            !context.has(game_content::kGameContent.name) || context.cpuExecutor() == nullptr) {
            return std::unexpected<result::Error>{
                refuse(result::ErrorClass::FailedPrecondition,
                       WorldAudioError::NoAudio,
                       "hearing a World needs a game, its cooked content, a CPU executor, and a process with clients")
                    .error()
                    .withContext("key", std::string{key})};
        }
        RAWFRAME_TRY_ASSIGN(clients, context.capability(world_replication::kClientWorlds));
        RAWFRAME_TRY_ASSIGN(client, configuration.unsignedInteger("audio.client", 0));
        if (context.has(world_kest::kPresentedVolumes.name)) {
            RAWFRAME_TRY_ASSIGN(volumes, context.capability(world_kest::kPresentedVolumes));
        }
        if (context.has(world_kest::kShownRiders.name)) {
            RAWFRAME_TRY_ASSIGN(riders, context.capability(world_kest::kShownRiders));
        }
        if (context.has(world_kest::kHeardLevels.name)) {
            RAWFRAME_TRY_ASSIGN(levels, context.capability(world_kest::kHeardLevels));
        }
        if (context.has(world_kest::kClientStatics.name)) {
            RAWFRAME_TRY_ASSIGN(statics, context.capability(world_kest::kClientStatics));
        }
        if (context.has(view::kHeadsetEyes.name)) {
            RAWFRAME_TRY_ASSIGN(eyes, context.capability(view::kHeadsetEyes));
        }

        // The game's program, for the layout check, and its audio.
        std::string report;
        auto program = files->compile(files->description().program, {}, &report);
        if (!program.has_value()) {
            return std::unexpected<result::Error>{std::move(program)
                                                      .error()
                                                      .withContext("program", files->description().program)
                                                      .withContext("report", report)};
        }
        RAWFRAME_TRY_ASSIGN(GameAudio game, loadGameAudio(*files, **program));
        const auto kMaster = std::ranges::find(game.layout.buses, audio::Role::Master, &audio::Bus::role);
        master = static_cast<std::size_t>(kMaster - game.layout.buses.begin());
        RAWFRAME_TRY_ASSIGN(background, backgroundOf(game.layout.background, configuration));
        RAWFRAME_TRY_ASSIGN(mixer, audio::Mixer::create(game.layout, {.rate = rate}));
        snapshots = std::make_unique<audio::Snapshots>(game.layout);
        controls = std::make_unique<audio::Controls>(game.layout);
        if (levels != nullptr) {
            levels->buses.clear();
            for (const audio::Bus& bus : game.layout.buses) {
                levels->buses.push_back(world_kest::HeardBus{.name = bus.name});
            }
            analyzed.assign(game.layout.buses.size(), false);
        }
        execution::Executor* const kExecutor = live ? context.cpuExecutor() : nullptr;
        streamer = kExecutor != nullptr ? std::make_unique<audio::Streamer>(*kExecutor, context.owner())
                                        : std::make_unique<audio::Streamer>();
        RAWFRAME_TRY_ASSIGN(sounds, audio::Sounds::create(*mixer, game.layout, {.streamer = streamer.get()}));
        settings.emitters = game.emitters;
        settings.listener = game.listener;
        settings.surface = game.surface;
        settings.materials = game.materials;
        settings.zone = game.zone;
        settings.parameters = game.parameters;
        settings.snapshots = snapshots.get();
        settings.controlFields = game.controlFields;
        settings.controls = controls.get();
        for (const audio::Snapshot& snapshot : game.layout.snapshots) {
            if (snapshot.id != 0) {
                settings.snapshotNames.emplace_back(snapshot.id, snapshot.name);
            }
        }
        musicDeclared = std::move(game.music);
        for (const world_kest::GameEffect& effect : files->description().effects) {
            effectSounds.push_back(effect.sound);
        }

        // The game's cooked content, admitting sound clips.
        RAWFRAME_TRY_ASSIGN(game_content::GameContent * content, context.capability(game_content::kGameContent));
        std::vector<content::AdmittedRepresentation> admitted = soundRepresentations();
        admitted.push_back(hrtfRepresentation());
        RAWFRAME_TRY(content->admit(admitted));
        RAWFRAME_TRY_ASSIGN(onHeadphones, configuration.truth("audio.headphones", false));
        if (game.layout.headphones.has_value()) {
            RAWFRAME_TRY_ASSIGN(headphones,
                                Headphones::create(content->store(),
                                                   *context.cpuExecutor(),
                                                   context.owner(),
                                                   context.scope(),
                                                   context.clock(),
                                                   *game.layout.headphones));
        }
        RAWFRAME_TRY_ASSIGN(loader,
                            SoundLoader::create(content->store(),
                                                *context.cpuExecutor(),
                                                context.owner(),
                                                context.scope(),
                                                context.clock(),
                                                std::move(game.sounds)));
        return {};
    }

    /// Reads the sounds until those not on demand are all there, then
    /// reads on-demand ones as they are first played; false before then, or
    /// for good once they cannot be.
    bool ready() noexcept {
        if (failed) {
            return false;
        }
        const bool kDone = loader->update(tick);
        if (!loaded) {
            if (!kDone) {
                return false;
            }
            auto added = loader->addTo(*sounds, tick);
            if (!added.has_value()) {
                return fail(added.error());
            }
            settings.sounds = std::move(*added);
            loaded = true;
            makeMusic();
            emitter.log(diagnostics::Severity::Info,
                        kSoundsRead,
                        "the game's sounds were read: the World is heard",
                        {diagnostics::field("sounds", static_cast<std::uint64_t>(settings.sounds.size()))});
        }
        demand();
        return true;
    }

    /// Asks for the on-demand sounds played since the last frame, and
    /// supplies the variants that arrived.
    void demand() noexcept {
        const Served kServed = loader->serve(*sounds, tick);
        for (const auto& [kSound, kError] : kServed.unread) {
            emitter.log(diagnostics::Severity::Warning,
                        kUnreadSound,
                        "a sound could not be read: it goes unheard, and the others play",
                        {diagnostics::field("sound", identityText(settings.sounds[kSound].first)),
                         diagnostics::field("reason", std::string{kError.description()})});
        }
        for (const std::size_t kSound : kServed.reloaded) {
            emitter.log(diagnostics::Severity::Info,
                        kSoundReloaded,
                        "a sound's variant was replaced by its new revision",
                        {diagnostics::field("sound", identityText(settings.sounds[kSound].first))});
        }
        for (const auto& [kSound, kError] : kServed.notReloaded) {
            emitter.log(diagnostics::Severity::Warning,
                        kSoundNotReloaded,
                        "a sound's new revision could not be used: the old one plays on",
                        {diagnostics::field("sound", identityText(settings.sounds[kSound].first)),
                         diagnostics::field("reason", std::string{kError.description()})});
        }
    }

    /// Has the player's headphones heard, or the loudspeakers, as the game said last,
    /// else as the configuration does.
    void wearHeadphones() noexcept {
        const bool kOn = volumes != nullptr ? volumes->headphones.value_or(onHeadphones) : onHeadphones;
        std::string why;
        if (headphones != nullptr) {
            if (const result::Status kGiven = headphones->update(*mixer, kOn, tick); !kGiven.has_value()) {
                why = std::string{kGiven.error().description()};
            }
        } else if (kOn) {
            why = "the game's mixer document offers none";
        }
        if (!why.empty() && !noHeadphonesSaid) {
            noHeadphonesSaid = true;
            emitter.log(diagnostics::Severity::Warning,
                        kNoHeadphones,
                        "headphones were asked for and cannot be had: sounds are panned, as over loudspeakers",
                        {diagnostics::field("reason", why)});
        }
    }

    /// Has the log tell once of a mix past full scale for ten milliseconds of a
    /// second, once of one that is no numbers, and once of a sound that was lost
    /// for want of a voice. A sample now and then is not told, which adds up over a
    /// session and not in a second.
    void weighMix() noexcept {
        const audio::PastFullScale kPast = mixer->pastFullScale();
        if (!pastFullSaid && kPast.frames - pastBefore >= mixer->rate() / 100) {
            pastFullSaid = true;
            emitter.log(diagnostics::Severity::Warning,
                        kPastFull,
                        "the mix passed full scale, where a device may cut it: a limiter on the master holds it below",
                        {diagnostics::field("peak", static_cast<double>(kPast.peak))});
        }
        // After it is weighed, so what came with this frame is not passed over.
        if (const std::uint64_t kClock = mixer->clock(); kClock - weighedFrom >= mixer->rate()) {
            weighedFrom = kClock;
            pastBefore = kPast.frames;
        }
        if (!brokenSaid && kPast.broken > 0) {
            brokenSaid = true;
            emitter.log(diagnostics::Severity::Error,
                        kBroken,
                        "a sound or an effect gave what is no number: the bus it is on is silent for as long",
                        {});
        }
        if (!voicesFullSaid && heard->statistics().lostForVoice > 0) {
            voicesFullSaid = true;
            emitter.log(diagnostics::Severity::Warning,
                        kVoicesFull,
                        "a sound was not heard, since as many louder ones were as are heard at once",
                        {});
        }
        if (!soundsFullSaid && heard->statistics().crowded > 0) {
            soundsFullSaid = true;
            emitter.log(diagnostics::Severity::Warning,
                        kSoundsFull,
                        "a sound was not played, since as many play or wait as may at once",
                        {});
        }
        if (!priorityLostSaid && heard->statistics().lostWithPriority > 0) {
            priorityLostSaid = true;
            emitter.log(diagnostics::Severity::Warning,
                        kPriorityLost,
                        "a sound with a priority was not heard, since as many of its priority or above were as are "
                        "heard at once",
                        {});
        }
    }

    /// The game's music over its read sounds: each stem the sound of its
    /// identity. A music the Sounds refuse stays unheard, and the log says so.
    void makeMusic() {
        if (!musicDeclared) {
            return;
        }
        std::vector<std::size_t> stems;
        for (const audio::MusicClip& clip : musicDeclared->clips) {
            for (const audio::MusicStem& stem : clip.stems) {
                const auto kFound =
                    std::ranges::find(settings.sounds, stem.sound, &std::pair<std::uint64_t, std::size_t>::first);
                stems.push_back(kFound != settings.sounds.end() ? kFound->second : settings.sounds.size());
            }
        }
        auto made = audio::Music::create(*sounds, *mixer, std::move(*musicDeclared), stems);
        musicDeclared.reset();
        if (made.has_value()) {
            music = std::move(*made);
            return;
        }
        emitter.log(diagnostics::Severity::Warning,
                    kMusicUnheard,
                    "the game's music goes unheard",
                    {diagnostics::field("error", made.error().description())});
    }

    /// The music and its stems' levels as the present systems asked for them
    /// since revision `seen`. From silence the music keeps the bars of the grid
    /// begun at the asked tick, as far as `view` shows the World now.
    void hearMusic(std::uint64_t seen, const world_replication::ClientView& view) {
        if (music == nullptr) {
            return;
        }
        const world_kest::PresentedMusic& kAsked = volumes->music;
        if (kAsked.revision > seen) {
            if (kAsked.name.empty()) {
                music->stop(kAsked.seconds);
            } else {
                std::optional<double> from;
                if (view.seconds && view.moment && *view.moment > 0) {
                    from = static_cast<double>(kAsked.from) * (*view.seconds / *view.moment);
                }
                if (!music->play(kAsked.name, from)) {
                    sayUnknown("the game's music has no clip or playlist of this name", kAsked.name);
                }
            }
        }
        for (const world_kest::PresentedStem& stem : volumes->stems) {
            if (stem.revision > seen && !music->setLevel(stem.name, stem.decibels, stem.seconds)) {
                sayUnknown("the game's music has no stem of this name", stem.name);
            }
        }
    }

    /// Once a name, and of so many: a script may ask for another each frame.
    void sayUnknown(std::string_view what, std::string_view name) {
        if (unknownSaid.size() >= kMostUnknownSaid || std::ranges::contains(unknownSaid, name)) {
            return;
        }
        unknownSaid.emplace_back(name);
        emitter.log(diagnostics::Severity::Warning, kMusicUnknown, what, {diagnostics::field("name", name)});
    }

    /// Writes each bus's level as the mixer last rendered it, and the bands
    /// of each a present system asked for, which the mixer reads from the
    /// first ask on.
    void listen() noexcept {
        if (levels == nullptr) {
            return;
        }
        for (std::size_t bus = 0; bus < levels->buses.size(); ++bus) {
            world_kest::HeardBus& heardBus = levels->buses[bus];
            const audio::BusLevel kLevel = mixer->level(bus);
            heardBus.peak = decibelsOf(kLevel.peak);
            heardBus.rms = decibelsOf(kLevel.rms);
            if (heardBus.banded) {
                if (!analyzed[bus]) {
                    // A full queue asks again next frame.
                    analyzed[bus] = mixer->analyze(bus).has_value();
                }
                heardBus.bands = mixer->bands(bus);
            }
        }
    }

    bool fail(const result::Error& error) noexcept {
        failed = true;
        emitter.log(diagnostics::Severity::Warning,
                    kUnread,
                    "the game's sounds could not be read: the World goes unheard",
                    {diagnostics::field("reason", std::string{error.description()})});
        return false;
    }

    /// Hears the client's World at this frame; the seconds since the last
    /// frame heard, or none before its World exists and its sounds are read.
    std::optional<double> hear(const composition::HostFrame& frame) noexcept {
        ++tick;
        if (clients == nullptr || !ready()) {
            return std::nullopt;
        }
        const world_replication::ClientView kView = clients->client(client);
        if (kView.world == nullptr) {
            return heard != nullptr ? std::optional{unheard(frame)} : std::nullopt;
        }
        if (heard == nullptr) {
            auto made = WorldAudio::create(kView.world->registry(), *sounds, settings);
            if (!made.has_value()) {
                static_cast<void>(fail(made.error()));
                return std::nullopt;
            }
            heard = std::move(*made);
            heard->setRiders(riders);
            last = frame.now;
        }
        const double kSeconds = static_cast<double>((frame.now - *last).nanoseconds) / 1e9;
        last = frame.now;
        // Before this frame asks for others: these seconds are not theirs.
        snapshots->update(static_cast<float>(kSeconds), *mixer);
        controls->update(static_cast<float>(kSeconds), *mixer);
        if (music != nullptr && kView.seconds) {
            music->worldAt(*kView.seconds);
        }
        // A client whose server is lost goes on: its present systems may ask for
        // other music, and the player for other volumes.
        const Heeded kHeeded = attendance.heed({.there = true,
                                                .gone = kView.gone,
                                                .known = kView.seconds.has_value(),
                                                .asked = volumes != nullptr ? volumes->revision : 0});
        if (kHeeded.leaves) {
            leave();
        }
        if (kHeeded.musicAfter) {
            hearMusic(*kHeeded.musicAfter, kView);
        }
        // The player's volumes as they are now, each role's on its bus,
        // each snapshot sent since, and each control set since.
        wearHeadphones();
        if (volumes != nullptr && volumes->revision != volumesSeen) {
            for (std::size_t role = 1; role < volumes->decibels.size(); ++role) {
                mixer->setRoleVolume(static_cast<audio::Role>(role), volumes->decibels[role]);
            }
            // In the order they were sent, so the one brought in last lies
            // on top.
            for (const world_kest::PresentedSnapshot* sent : world_kest::snapshotsSentAfter(*volumes, volumesSeen)) {
                static_cast<void>(sent->active ? snapshots->activate(sent->name, sent->seconds)
                                               : snapshots->release(sent->name, sent->seconds));
            }
            for (const world_kest::PresentedControl& kSet : volumes->controls) {
                if (kSet.revision > volumesSeen) {
                    static_cast<void>(controls->set(kSet.name, kSet.value));
                }
            }
            volumesSeen = volumes->revision;
            ++volumesSet;
        }
        heard->bindListener(kView.owned.isNull() ? std::nullopt : std::optional{kView.owned});
        // The client's predicted effects, where its player is.
        effectsSeen = clients->readEffects(client, effectsSeen, effects);
        for (const world_replication::EffectEvent& event : effects) {
            if (event.cancelled) {
                ++takenBack;
            } else if (event.effect.kind < effectSounds.size() && effectSounds[event.effect.kind] != 0) {
                heard->playOnce(*kView.world, effectSounds[event.effect.kind], kView.owned);
            }
        }
        // A headset's head: between its eyes, turned as they are.
        std::optional<HeadPose> head;
        if (eyes != nullptr && eyes->eyes().size() >= 2) {
            const view::HeadsetEye& kLeft = eyes->eyes()[0];
            const view::HeadsetEye& kRight = eyes->eyes()[1];
            head = HeadPose{.position = {(kLeft.position[0] + kRight.position[0]) / 2,
                                         (kLeft.position[1] + kRight.position[1]) / 2,
                                         (kLeft.position[2] + kRight.position[2]) / 2},
                            .orientation = kLeft.orientation};
        }
        heard->hearStatics(statics != nullptr ? statics->source() : world_kest::StaticsView{});
        heard->update(
            *kView.world, static_cast<float>(kSeconds), base::secondsOn(shownTo, kView.seconds, kSeconds), head);
        shownTo = kView.seconds;
        // After the World is heard, so what comes in at once does in this frame, and
        // a zone's snapshot too, and a control's number.
        snapshots->update(0, *mixer);
        controls->update(0, *mixer);
        if (heard->statistics().undecidedControls > 0 && !controlUndecidedSaid) {
            controlUndecidedSaid = true;
            emitter.log(diagnostics::Severity::Warning,
                        kControlUndecided,
                        "a control of the game's mixer has a component as its source that this client has none of, or "
                        "that several entities have and the listener none: it has its own value",
                        {});
        }
        // After the Sounds' update, which the World's hearing ends with.
        if (music != nullptr) {
            music->update(static_cast<float>(kSeconds));
            if (music->statistics().refused > 0 && !stemUnheardSaid) {
                stemUnheardSaid = true;
                emitter.log(diagnostics::Severity::Warning,
                            kStemUnheard,
                            "a stem of the game's music found no voice, or its concurrency set was full",
                            {});
            }
        }
        weighMix();
        listen();
        return kSeconds;
    }

    /// Fades out what the World that went away made heard, and the music.
    void leave() noexcept {
        heard->leave(kLeavingSeconds);
        shownTo.reset();
        if (music != nullptr) {
            music->stop(kLeavingSeconds);
        }
    }

    /// A frame without the World that was heard: what it began and the music
    /// fade out, and all is moved on, so what ends lets its voice go. The
    /// seconds since the last frame.
    double unheard(const composition::HostFrame& frame) noexcept {
        const double kSeconds = static_cast<double>((frame.now - *last).nanoseconds) / 1e9;
        last = frame.now;
        // Before what fades from now on: these seconds are not its own.
        snapshots->update(static_cast<float>(kSeconds), *mixer);
        controls->update(static_cast<float>(kSeconds), *mixer);
        if (attendance.heed({}).leaves) {
            leave();
        }
        snapshots->update(0, *mixer);
        sounds->update(static_cast<float>(kSeconds));
        if (music != nullptr) {
            music->update(static_cast<float>(kSeconds));
        }
        listen();
        return kSeconds;
    }

    [[nodiscard]] WorldAudioStatistics statistics() const noexcept {
        return heard != nullptr ? heard->statistics() : WorldAudioStatistics{};
    }
};

/// Hears one client's World and writes what it heard to a WAVE file when
/// the World stops.
class Recorder final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& configuration = context.configuration();
        const auto kPath = configuration.path("audio.record");
        if (!kPath.has_value()) {
            return {};
        }
#if !RAWFRAME_FILE_SYSTEM
        // A recording is a file, and there are none here.
        return std::unexpected<result::Error>{result::fail(result::ErrorClass::FailedPrecondition,
                                                           composition::kCompositionDomain,
                                                           code(composition::CompositionError::BadConfiguration),
                                                           "audio.record names a file, and there are none here")
                                                  .error()};
#endif
        path_ = std::string{*kPath};
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kSeconds, configuration.unsignedInteger("audio.record_seconds", 60));
        limitFrames_ = kSeconds * kRecordingRate;
        return hearing_.load(context, "audio.record", kRecordingRate, false);
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        hearing_.emitter = emitter_;
        return {};
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (phase != composition::HostPhase::PresentationExtract) {
            return;
        }
        const std::optional<double> kSeconds = hearing_.hear(frame);
        if (!kSeconds.has_value()) {
            return;
        }
        // Render what the frame's time holds, until the recording is full.
        owed_ += *kSeconds * kRecordingRate;
        const auto kFrames = static_cast<std::size_t>(owed_);
        owed_ -= static_cast<double>(kFrames);
        const std::size_t kRoom = static_cast<std::size_t>(limitFrames_) - (recorded_.size() / 2);
        const std::size_t kTaken = std::min(kFrames, kRoom);
        if (kTaken != 0) {
            const std::size_t kAt = recorded_.size();
            recorded_.resize(kAt + (kTaken * 2));
            hearing_.mixer->render(std::span{recorded_}.subspan(kAt));
        }
    }

    void stop() noexcept override {
        if (hearing_.mixer == nullptr) {
            return;
        }
        audio::Clip clip;
        clip.channels = 2;
        clip.rate = kRecordingRate;
        clip.samples = std::move(recorded_);
        float peak = 0;
        for (const float kSample : clip.samples) {
            peak = std::max(peak, std::abs(kSample));
        }
        const std::vector<std::byte> kWave = audio::encodeWav(clip);
#if RAWFRAME_FILE_SYSTEM
        std::ofstream file{path_, std::ios::binary};
        file.write(reinterpret_cast<const char*>(kWave.data()), static_cast<std::streamsize>(kWave.size()));
        const bool kWritten = static_cast<bool>(file);
#else
        const bool kWritten = false;
#endif
        const WorldAudioStatistics kHeard = hearing_.statistics();
        emitter_.log(diagnostics::Severity::Info,
                     kRecording,
                     "what one client heard",
                     {diagnostics::field("path", path_),
                      diagnostics::field("written", kWritten),
                      diagnostics::field("frames", clip.frames()),
                      diagnostics::field("peak", static_cast<double>(peak)),
                      diagnostics::field("cues", kHeard.cues),
                      diagnostics::field("emitterCues", emitterCuesOf(kHeard)),
                      diagnostics::field("effects", kHeard.once),
                      diagnostics::field("effectsTakenBack", hearing_.takenBack),
                      diagnostics::field("refused", kHeard.refused),
                      diagnostics::field("unknownSounds", kHeard.unknownSounds),
                      diagnostics::field("listenerConflicts", kHeard.listenerConflicts),
                      diagnostics::field("volumesSet", hearing_.volumesSet),
                      diagnostics::field("continuous", kHeard.continuous),
                      diagnostics::field("framesPastFullScale", hearing_.mixer->pastFullScale().frames),
                      diagnostics::field("framesBroken", hearing_.mixer->pastFullScale().broken),
                      diagnostics::field("lostForVoice", kHeard.lostForVoice),
                      diagnostics::field("waitedForVoice", kHeard.waitedForVoice),
                      diagnostics::field("yieldedVoice", kHeard.yieldedVoice)});
    }

private:
    Hearing hearing_;
    std::uint64_t limitFrames_ = 0;
    std::string path_;
    double owed_ = 0;
    std::vector<float> recorded_;
    diagnostics::Emitter emitter_;
};

/// Hears one client's World and plays it on an output device, whose own
/// thread renders the mixer. A machine without a device runs on unheard.
class Player final : public composition::Participant {
public:
    result::Status load(composition::ParticipantContext& context) {
        const composition::Configuration& configuration = context.configuration();
        const auto kPlay = configuration.text("audio.play");
        if (!kPlay.has_value()) {
            return {};
        }
        if (*kPlay != "sink" && *kPlay != "null" && *kPlay != "device") {
            return std::unexpected<result::Error>{refuse(result::ErrorClass::InvalidArgument,
                                                         WorldAudioError::NoAudio,
                                                         "audio.play is `device`, `null`, or `sink`")
                                                      .error()
                                                      .withContext("value", std::string{*kPlay})};
        }
        // A game that declares no mixer plays on in silence: a player
        // may be set to play sound whatever game it is given, as an export's
        // is.
        if (context.has(world_kest::kGameFiles.name)) {
            RAWFRAME_TRY_ASSIGN(const world_kest::GameFiles* files, context.capability(world_kest::kGameFiles));
            if (files != nullptr && files->named() && !files->description().audio) {
                silent_ = true;
                return {};
            }
        }
        if (*kPlay == "sink") {
            // The host plays what the frames render: a page.
            if (!context.has(kFrameSink.name)) {
                return std::unexpected<result::Error>{refuse(result::ErrorClass::FailedPrecondition,
                                                             WorldAudioError::NoAudio,
                                                             "audio.play is `sink` only where the host lends one")
                                                          .error()};
            }
            RAWFRAME_TRY_ASSIGN(sink_, context.capability(kFrameSink));
            RAWFRAME_TRY(hearing_.load(context, "audio.play", sink_->rate(), false));
            background_ = BackgroundWatch{hearing_.background};
            return {};
        }
        audio::OutputSettings settings;
        if (*kPlay == "null") {
            settings.backend = audio::OutputBackend::Null;
        }
        RAWFRAME_TRY_ASSIGN(const std::uint64_t kPeriod, configuration.unsignedInteger("audio.play_period", 256));
        settings.periodFrames = static_cast<std::uint32_t>(std::min<std::uint64_t>(kPeriod, 1U << 16U));
        // The device a player chose, by its key, on the player's machine.
        if (const auto kDevice = configuration.text("audio.device"); kDevice.has_value()) {
            if (kDevice->size() > audio::kMaxDeviceKeyBytes) {
                return std::unexpected<result::Error>{refuse(result::ErrorClass::InvalidArgument,
                                                             WorldAudioError::NoAudio,
                                                             "audio.device is longer than a device key")
                                                          .error()};
            }
            settings.device = std::string{*kDevice};
        }
        auto output = audio::Output::open(settings);
        if (!output.has_value()) {
            unavailable_ = std::string{output.error().description()};
            return {};
        }
        output_ = std::move(*output);
        RAWFRAME_TRY(hearing_.load(context, "audio.play", output_->rate(), true));
        background_ = BackgroundWatch{hearing_.background};
        return output_->start(*hearing_.mixer);
    }

    result::Status start(composition::ParticipantContext& context) noexcept override {
        emitter_ = context.emitter();
        hearing_.emitter = emitter_;
        if (unavailable_.has_value()) {
            emitter_.log(diagnostics::Severity::Warning,
                         kUnheard,
                         "no output device: the World goes unheard",
                         {diagnostics::field("reason", *unavailable_)});
        }
        if (silent_) {
            emitter_.log(diagnostics::Severity::Info, kSilent, "the game declares no mixer: nothing is played", {});
        }
        return {};
    }

    void runHostPhase(composition::HostPhase phase, const composition::HostFrame& frame) noexcept override {
        if (phase != composition::HostPhase::PresentationExtract || (output_ == nullptr && sink_ == nullptr)) {
            return;
        }
        if (frame.suspended != suspended_) {
            suspend(frame.suspended);
        }
        if (hearing_.mixer != nullptr) {
            hearing_.mixer->setBackground(background_.heed(frame.shown, frame.now));
        }
        if (output_ != nullptr && output_->follow()) {
            emitter_.log(
                diagnostics::Severity::Info,
                kMoved,
                "the output moved to another device",
                {diagnostics::field("device", output_->device()), diagnostics::field("chosen", output_->chosen())});
        }
        const std::optional<double> kSeconds = hearing_.hear(frame);
        if (!kSeconds.has_value()) {
            return;
        }
        const bool kLost = output_ != nullptr && output_->state() == audio::OutputState::Lost;
        if (suspended_ || kLost) {
            // The World runs on unheard: its mix is rendered here
            // and let go, so what it plays ends as it would have, and no
            // command waits in the mixer's queue to sound all at once when
            // the program or its device comes back.
            const std::uint32_t kRate = sink_ != nullptr ? sink_->rate() : output_->rate();
            owed_ += *kSeconds * kRate;
            const auto kFrames = static_cast<std::size_t>(owed_);
            owed_ -= static_cast<double>(kFrames);
            rendered_.resize(kFrames * 2);
            if (suspended_) {
                hearing_.mixer->render(rendered_);
                return;
            }
            output_->renderLost(*hearing_.mixer, rendered_);
        }
        if (sink_ != nullptr) {
            // What the frame's time holds, as far as the sink has room; a
            // host that fell behind loses the rest rather than lags.
            owed_ += *kSeconds * sink_->rate();
            const auto kFrames = static_cast<std::size_t>(owed_);
            owed_ -= static_cast<double>(kFrames);
            const std::size_t kTaken = std::min(kFrames, sink_->room());
            rendered_.resize(kTaken * 2);
            hearing_.mixer->render(rendered_);
            sink_->write(rendered_);
            sunk_ += kTaken;
            dropped_ += kFrames - kTaken;
        }
        peak_ = std::max(
            {peak_, hearing_.mixer->meter(hearing_.master).peakLeft, hearing_.mixer->meter(hearing_.master).peakRight});
        if (!kLost) {
            // A device found again: a later loss is told again.
            lostReported_ = false;
        } else if (!lostReported_) {
            lostReported_ = true;
            emitter_.log(diagnostics::Severity::Warning,
                         kUnheard,
                         "the output device stopped: sound is suspended",
                         {diagnostics::field("backend", output_->backendName())});
        }
    }

    void stop() noexcept override {
        if (sink_ != nullptr && hearing_.mixer != nullptr) {
            const WorldAudioStatistics kHeard = hearing_.statistics();
            emitter_.log(diagnostics::Severity::Info,
                         kPlaying,
                         "what one client played",
                         {diagnostics::field("backend", std::string_view{"sink"}),
                          diagnostics::field("rate", static_cast<std::uint64_t>(sink_->rate())),
                          diagnostics::field("frames", sunk_),
                          diagnostics::field("framesDropped", dropped_),
                          diagnostics::field("peak", static_cast<double>(peak_)),
                          diagnostics::field("cues", kHeard.cues),
                          diagnostics::field("emitterCues", emitterCuesOf(kHeard)),
                          diagnostics::field("effects", kHeard.once),
                          diagnostics::field("refused", kHeard.refused),
                          diagnostics::field("suspensions", suspensions_),
                          diagnostics::field("volumesSet", hearing_.volumesSet),
                          diagnostics::field("continuous", kHeard.continuous),
                          diagnostics::field("framesPastFullScale", hearing_.mixer->pastFullScale().frames),
                          diagnostics::field("framesBroken", hearing_.mixer->pastFullScale().broken),
                          diagnostics::field("lostForVoice", kHeard.lostForVoice),
                          diagnostics::field("waitedForVoice", kHeard.waitedForVoice),
                          diagnostics::field("yieldedVoice", kHeard.yieldedVoice)});
            return;
        }
        if (output_ == nullptr) {
            return;
        }
        const audio::OutputState kState = output_->state();
        output_->stop();
        const audio::OutputStatistics kOutput = output_->statistics();
        const WorldAudioStatistics kHeard = hearing_.statistics();
        emitter_.log(diagnostics::Severity::Info,
                     kPlaying,
                     "what one client played",
                     {diagnostics::field("backend", output_->backendName()),
                      diagnostics::field("rate", static_cast<std::uint64_t>(output_->rate())),
                      diagnostics::field("lost", kState == audio::OutputState::Lost),
                      diagnostics::field("callbacks", kOutput.callbacks),
                      diagnostics::field("frames", kOutput.frames),
                      diagnostics::field("longestCallbackNanoseconds", kOutput.longestCallbackNanoseconds),
                      diagnostics::field("peak", static_cast<double>(peak_)),
                      diagnostics::field("cues", kHeard.cues),
                      diagnostics::field("emitterCues", emitterCuesOf(kHeard)),
                      diagnostics::field("effects", kHeard.once),
                      diagnostics::field("refused", kHeard.refused),
                      diagnostics::field("suspensions", suspensions_),
                      diagnostics::field("volumesSet", hearing_.volumesSet),
                      diagnostics::field("continuous", kHeard.continuous),
                      diagnostics::field("moves", kOutput.moves),
                      diagnostics::field("framesPastFullScale", hearing_.mixer->pastFullScale().frames),
                      diagnostics::field("framesBroken", hearing_.mixer->pastFullScale().broken),
                      diagnostics::field("lostForVoice", kHeard.lostForVoice),
                      diagnostics::field("waitedForVoice", kHeard.waitedForVoice),
                      diagnostics::field("yieldedVoice", kHeard.yieldedVoice)});
    }

private:
    /// The platform suspended the program, or it runs again: a
    /// device's output stops, as the `suspended` asks of all that
    /// reaches a person, and starts again on `resumed`; a sink is no longer
    /// written to until then.
    void suspend(bool suspended) noexcept {
        suspended_ = suspended;
        if (suspended) {
            ++suspensions_;
        }
        if (output_ != nullptr) {
            if (suspended) {
                output_->stop();
            } else if (hearing_.mixer != nullptr) {
                if (const result::Status kStarted = output_->start(*hearing_.mixer); !kStarted.has_value()) {
                    emitter_.log(diagnostics::Severity::Warning,
                                 kUnheard,
                                 "the output did not start again: the World goes unheard",
                                 {diagnostics::field("reason", kStarted.error().description())});
                }
            }
        }
        emitter_.log(diagnostics::Severity::Info,
                     suspended ? kSuspended : kResumed,
                     suspended ? "the program is suspended: its sound stops"
                               : "the program runs again: its sound plays",
                     {});
    }

    // The output is declared after what it renders, so it stops first.
    Hearing hearing_;
    std::unique_ptr<audio::Output> output_;
    FrameSink* sink_ = nullptr;
    double owed_ = 0;
    std::vector<float> rendered_;
    std::uint64_t sunk_ = 0;
    std::uint64_t dropped_ = 0;
    std::optional<std::string> unavailable_;
    bool silent_ = false;
    float peak_ = 0;
    bool lostReported_ = false;
    /// Whether the last frame said the program is suspended, and how many
    /// times it was.
    bool suspended_ = false;
    std::uint64_t suspensions_ = 0;
    BackgroundWatch background_;
    diagnostics::Emitter emitter_;
};

template <typename Kind>
result::Result<composition::ParticipantOwner> make(composition::ParticipantContext& context) noexcept {
    auto participant = std::make_unique<Kind>();
    RAWFRAME_TRY(participant->load(context));
    return composition::ParticipantOwner{participant.release()};
}

} // namespace

void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept {
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_audio.recorder",
        .factory = &make<Recorder>,
        .scope = composition::LifetimeScope::World,
        .optionalCapabilities = kMaybe,
        // Sounds are decoded on the CPU executor.
        .executor = {.cpu = true, .quota = {.maximumPendingTasks = 64}},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(500)},
        .observabilityIdentity = "world_audio.recorder",
        .budgetOwner = "audio",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::PresentationExtract),
    });
    registrar.submit(composition::ParticipantDeclaration{
        .identity = "rawframe.world_audio.player",
        .factory = &make<Player>,
        .scope = composition::LifetimeScope::World,
        .optionalCapabilities = kMaybe,
        // Sounds are decoded on the CPU executor, where streamed sounds also
        // decode ahead, a task a stream.
        .executor = {.cpu = true, .quota = {.maximumPendingTasks = 64}},
        .lifecycle = {.stopBudget = execution::MonotonicDuration::fromMilliseconds(500)},
        .observabilityIdentity = "world_audio.player",
        .budgetOwner = "audio",
        .hostPhases = composition::hostPhaseBit(composition::HostPhase::PresentationExtract),
    });
}

} // namespace rawframe::world_audio
