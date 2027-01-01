#include "rawframe/audio/mixer.h"

#include "background.h"
#include "effects.h"
#include "glide.h"
#include "hrtf_state.h"
#include "rawframe/audio/errors.h"
#include "rawframe/audio/stream.h"
#include "readings.h"
#include "ring.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <deque>
#include <iterator>
#include <limits>
#include <maul-audio/binaural.h>
#include <maul-audio/direct.h>
#include <numbers>
#include <utility>

namespace rawframe::audio {

namespace {

/// The least and most a role's volume is.
constexpr float kQuietestRole = -80;
constexpr float kLoudestRole = 12;
/// The lowest rate at which Maul Audio's direct effect, the filter of a voice's
/// air and occlusion, has all its three bands. Under it the middle one reaches to
/// the top, and its air would take some 3 dB of 2 kHz over 100 m, where air
/// takes one.
constexpr std::uint32_t kLowestAirRate = 25'142;

struct Command {
    enum class Kind : std::uint8_t {
        Play,
        Stop,
        Volume,
        Pitch,
        Pan,
        BusVolume,
        BusMuted,
        BusPitch,
        EffectParameter,
        Air,
        Occlusion,
        Place,
        Binaural,
        Ears,
        Analyze
    };
    Kind kind = Kind::Play;
    std::uint32_t voice = 0;
    std::uint32_t generation = 0;
    const Clip* clip = nullptr;
    Stream* stream = nullptr;
    std::uint32_t bus = 0;
    /// Play and Volume: linear gain; Pitch: the ratio; Stop: fade frames;
    /// BusVolume: linear gain; BusMuted: nonzero for muted; BusPitch: the
    /// ratio its sounds' pitch is taken by.
    float value = 0;
    float pitch = 1;
    float pan = 0;
    /// Play and Air: the meters of air.
    float air = 0;
    /// Play and Occlusion: what hides it.
    audio::Occlusion occlusion;
    /// Play and Place: where it is heard from, if anywhere; Binaural:
    /// whether the mixer is.
    audio::Place place;
    bool placed = false;
    bool loop = false;
    std::uint32_t loopStart = 0;
    std::uint32_t loopEnd = 0;
    std::uint32_t startFrame = 0;
    bool rises = false;
    bool keepsTime = false;
    /// Play and Stop: the mixer frame it happens on, nought for at once.
    std::uint64_t at = 0;
    /// EffectParameter: which effect of the bus, which band, and what.
    std::uint32_t effect = 0;
    std::uint32_t band = 0;
    audio::EffectParameter parameter = audio::EffectParameter::Bypass;
    /// Ears: the pairs the mixer has from now on, which its owner keeps.
    std::span<maudBinaural* const> ears;
    /// Analyze: the bus's analyzer, which the owner keeps.
    maudSpectrumAnalyzer* analyzer = nullptr;
};

struct Finished {
    std::uint32_t voice = 0;
    std::uint32_t generation = 0;
};

/// A pan's gains, left and right: constant power for one channel, balance
/// for two.
std::array<float, 2> panGains(std::uint32_t channels, float pan) noexcept {
    if (channels == 1) {
        const float kAngle = (pan + 1.0F) * std::numbers::pi_v<float> / 4.0F;
        return {std::cos(kAngle), std::sin(kAngle)};
    }
    return {std::min(1.0F, 1.0F - pan), std::min(1.0F, 1.0F + pan)};
}

/// What a wave is `part` of the way from `at` to `next`, the samples before and
/// after them given: a cubic through both whose slope at each is that between
/// its neighbors. At nought it is `at` to the bit.
float between(float before, float at, float next, float after, float part) noexcept {
    const float kLeaves = (next - before) * 0.5F;
    const float kArrives = (after - at) * 0.5F;
    const float kRise = next - at;
    const float kSquared = (3.0F * kRise) - (2.0F * kLeaves) - kArrives;
    const float kCubed = kLeaves + kArrives - (2.0F * kRise);
    return at + (part * (kLeaves + (part * (kSquared + (part * kCubed)))));
}

/// The owner's view of one voice.
struct Slot {
    std::shared_ptr<const Clip> clip;
    std::shared_ptr<Stream> stream;
    std::uint32_t generation = 0;
    PlaybackState state = PlaybackState::Finished;
    bool used = false;
    /// The frame a stop asked for is still to come on, nought for none:
    /// an earlier stop, or one at once, may still replace it. And how long that
    /// stop fades, in frames.
    std::uint64_t stopAt = 0;
    float fadeFrames = 0;
};

/// The mix thread's view of one voice.
struct Voice {
    bool active = false;
    std::uint32_t generation = 0;
    const Clip* clip = nullptr;
    Stream* stream = nullptr;
    std::uint32_t channels = 1;
    std::uint32_t bus = 0;
    double position = 0;
    /// Whether its loop has gone round, and of a stream the last frame it
    /// passed: what lies before the frame it reads from.
    bool round = false;
    std::array<float, 2> passed{};
    Glide pitch;
    float gain = 1;
    float currentGain = 0;
    /// Its pan's gains, and those it was last heard by.
    std::array<float, 2> sides{1, 1};
    std::array<float, 2> currentSides{1, 1};
    bool loop = false;
    /// The loop's region, in frames.
    std::uint32_t loopStart = 0;
    std::uint32_t loopEnd = 0;
    bool stopping = false;
    /// While stopping: the fade's level and how much it falls a frame.
    float fade = 1;
    float fadeStep = 0;
    /// Meters of air and what hides it, and whether it runs through its
    /// filter, which it does from the first air or occlusion it is given
    /// to its end.
    float air = 0;
    audio::Occlusion occlusion;
    bool filtered = false;
    /// Whether a block of it has been mixed, and whether its filter begins on
    /// one that was heard without it: that filter's first block is a clear
    /// path, from which it moves to the voice's own.
    bool heard = false;
    bool clearFirst = false;
    /// Where it is heard from, for one that has a place.
    audio::Place place;
    bool placed = false;
    /// The pair of ears that is its own, or none; and whether its last block was
    /// heard through them.
    std::int32_t ears = -1;
    bool throughEars = false;
    /// Whether this block is the last it has them for.
    bool leavesEars = false;
    /// The mixer frame it begins on, and the one its stop begins on with
    /// the fade's fall a frame; nought for none.
    std::uint64_t startAt = 0;
    std::uint64_t stopAt = 0;
    float stopStep = 0;
    /// How far it has risen from nought, for one begun within its wave, and how
    /// much it rises a frame.
    float risen = 1;
    float riseStep = 0;
    /// Whether its stream goes on where it would be after its ring ran dry.
    bool keepsTime = false;
};

/// The filter of one voice's air and occlusion: Maul Audio's direct effect
/// for each channel.
struct PathFilter {
    std::array<maudDirectEffect*, 2> channels{};
};

struct BusRuntime {
    std::vector<float> buffer;
    std::vector<EffectRuntime> effects;
    std::size_t parent = 0;
    std::vector<Send> sends;
    std::vector<float> sendGains;
    float fader = 1;
    float currentFader = 1;
    bool muted = false;
    /// What its controls and its parents' take its sounds' pitch by.
    Glide pitch;
};

std::unexpected<result::Error> queueFull() {
    return std::unexpected<result::Error>{result::fail(result::ErrorClass::ResourceExhausted,
                                                       kAudioDomain,
                                                       code(AudioError::QueueFull),
                                                       "the mix thread's command queue is full")
                                              .error()};
}

/// A play's meters of air: none for nought, negative or not finite.
float airOf(float meters) noexcept {
    return std::isfinite(meters) && meters > 0 ? meters : 0.0F;
}

bool shareOf(float value) noexcept {
    return value >= 0 && value <= 1;
}

/// Whether an occlusion's values are each nought to one; NaN is not.
bool validOcclusion(const audio::Occlusion& occlusion) noexcept {
    return shareOf(occlusion.hidden) && std::ranges::all_of(occlusion.transmission, shareOf);
}

/// A play's occlusion: a clear path for one that is not valid.
audio::Occlusion occlusionOf(const audio::Occlusion& occlusion) noexcept {
    return validOcclusion(occlusion) ? occlusion : audio::Occlusion{};
}

/// Whether it is a level in decibels: minus infinity is, for silence.
bool isLevel(float decibels) noexcept {
    return decibels < std::numeric_limits<float>::infinity();
}

/// Whether each of a place's coordinates is finite.
bool finitePlace(const audio::Place& place) noexcept {
    return std::isfinite(place.x) && std::isfinite(place.y) && std::isfinite(place.z);
}

/// Whether a voice with this air and occlusion needs its filter.
bool needsFilter(float air, const audio::Occlusion& occlusion) noexcept {
    return air > 0 || occlusion.hidden > 0;
}

} // namespace

struct Mixer::State {
    MixerSettings settings;
    Layout layout;
    std::vector<std::size_t> order;
    Ring<Command> commands;
    /// The owner's: commands that found the queue full, in the order they are sent in.
    std::deque<Command> owed;
    Ring<Finished> finished;
    MixerStatistics statistics;
    // The owner's.
    std::vector<Slot> slots;
    /// Each bus's own volume, and each role's on top of it, in decibels.
    std::vector<float> busDecibels;
    std::array<float, 7> roleDecibels{};
    /// What the controls drive on each bus: decibels, its own pitch, and
    /// the pitch with its parents' last sent.
    std::vector<float> driveDecibels;
    std::vector<float> drivePitch;
    std::vector<float> sentPitch;
    // The mix thread's.
    std::vector<Voice> voices;
    /// One a voice, made with the mixer.
    std::vector<PathFilter> filters;
    /// The owner's: the pairs of ears made through an HRTF set, none without one,
    /// and whether the mixer is binaural.
    std::vector<maudBinaural*> ownPairs;
    bool binauralOwner = false;
    /// The mix thread's: those pairs, which of them no voice has, and whether they
    /// are heard through.
    std::span<maudBinaural* const> pairs;
    std::vector<std::int32_t> freePairs;
    bool binaural = false;
    /// What a binaural voice gives each ear.
    std::array<std::vector<float>, 2> ears;
    /// A voice's frames before its filter, and one channel of them.
    std::vector<float> unfiltered;
    std::vector<float> oneSide;
    std::vector<BusRuntime> buses;
    /// The frames rendered: the mix thread's, and as the owner reads them.
    std::uint64_t rendered = 0;
    std::atomic<std::uint64_t> clock{0};
    /// What of the mix passed full scale: the frames, and the highest level.
    std::atomic<std::uint64_t> pastFull{0};
    std::atomic<float> highest{0};
    std::atomic<std::uint64_t> broken{0};
    Readings readings;
    BackgroundLevel background;

    State(const Layout& made, const MixerSettings& chosen)
        : settings(chosen), layout(made), order(made.mixOrder()), commands(chosen.commandQueue),
          finished(chosen.voices), slots(chosen.voices), voices(chosen.voices),
          readings(made.buses.size(), chosen.rate), background(made, chosen.rate) {
        const std::size_t kSamples = static_cast<std::size_t>(settings.blockFrames) * 2;
        unfiltered.assign(kSamples, 0.0F);
        oneSide.assign(settings.blockFrames, 0.0F);
        for (std::vector<float>& ear : ears) {
            ear.assign(settings.blockFrames, 0.0F);
        }
        freePairs.reserve(std::size_t{earsWorn()} + 1);
        for (const Bus& bus : layout.buses) {
            BusRuntime runtime;
            runtime.buffer.assign(kSamples, 0.0F);
            runtime.parent = bus.parent;
            runtime.sends = bus.sends;
            for (const Send& send : bus.sends) {
                runtime.sendGains.push_back(gainOf(send.level));
            }
            runtime.fader = gainOf(bus.volume);
            runtime.currentFader = runtime.fader;
            busDecibels.push_back(bus.volume);
            driveDecibels.push_back(0);
            drivePitch.push_back(1);
            sentPitch.push_back(1);
            runtime.muted = bus.muted;
            for (const Effect& effect : bus.effects) {
                runtime.effects.emplace_back(effect, settings.rate, settings.shortestFade, settings.blockFrames);
            }
            buses.push_back(std::move(runtime));
        }
    }

    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        for (const PathFilter& filter : filters) {
            for (maudDirectEffect* effect : filter.channels) {
                maudDestroyDirectEffect(effect);
            }
        }
        for (maudBinaural* effect : ownPairs) {
            maudDestroyBinaural(effect);
        }
    }

    /// How many voices are heard through ears at once.
    [[nodiscard]] std::uint32_t earsWorn() const noexcept {
        return std::min(settings.headphoneVoices, settings.voices);
    }

    /// Makes the pairs of ears through `set`, and one more for the voice that comes in
    /// as another fades out of its own; none when Maul Audio refuses one.
    [[nodiscard]] bool makeEars(const maudHrtf* set) {
        maudBinauralDef def = maudDefaultBinauralDef();
        def.hrtf = set;
        def.maxFrames = settings.blockFrames;
        ownPairs.assign(earsWorn() + (earsWorn() < settings.voices ? 1 : 0), nullptr);
        for (maudBinaural*& effect : ownPairs) {
            if (maudCreateBinaural(&def, &effect) != maud_success) {
                for (maudBinaural* const kEach : ownPairs) {
                    maudDestroyBinaural(kEach);
                }
                ownPairs.clear();
                return false;
            }
        }
        return true;
    }

    /// Makes each voice's filter; false when Maul Audio refuses one.
    [[nodiscard]] bool makeFilters() {
        maudDirectEffectDef def = maudDefaultDirectEffectDef();
        def.sampleRate = settings.rate;
        if (settings.rate < kLowestAirRate) {
            std::ranges::fill(def.airAbsorption, 0.0F);
        }
        filters.resize(voices.size());
        for (PathFilter& filter : filters) {
            for (maudDirectEffect*& effect : filter.channels) {
                if (maudCreateDirectEffect(&def, &effect) != maud_success) {
                    return false;
                }
            }
        }
        return true;
    }

    /// Gives the mix thread a command; false for a play that finds the queue full.
    /// Any other waits then until there is room, in the place of one that waits
    /// already to set the same: what was asked for last is what counts.
    bool send(const Command& command) {
        sendOwed();
        if (owed.empty() && commands.push(command)) {
            return true;
        }
        ++statistics.queueFull;
        if (command.kind == Command::Kind::Play) {
            return false;
        }
        const auto kSame = std::ranges::find_if(owed, [&command](const Command& other) {
            return other.kind == command.kind && other.voice == command.voice && other.bus == command.bus &&
                   other.effect == command.effect && other.band == command.band && other.parameter == command.parameter;
        });
        if (kSame != owed.end()) {
            *kSame = command;
        } else {
            owed.push_back(command);
        }
        return true;
    }

    /// Gives it those that wait, as far as there is room.
    void sendOwed() {
        while (!owed.empty() && commands.push(owed.front())) {
            owed.pop_front();
        }
    }

    /// A frame asked for, counted late when the mixer has rendered it.
    [[nodiscard]] std::uint64_t scheduled(std::uint64_t at) noexcept {
        if (at != 0 && at < clock.load(std::memory_order_acquire)) {
            ++statistics.late;
        }
        return at;
    }

    [[nodiscard]] Slot* slotOf(Playback playback) noexcept {
        if (playback.voice >= slots.size()) {
            return nullptr;
        }
        Slot& slot = slots[playback.voice];
        return slot.used && slot.generation == playback.generation ? &slot : nullptr;
    }

    // The mix thread from here on.

    /// Runs a voice through its filter from now on once it needs it.
    static void filterFrom(Voice& voice) noexcept {
        if (!voice.filtered && needsFilter(voice.air, voice.occlusion)) {
            voice.filtered = true;
            voice.clearFirst = voice.heard;
        }
    }

    /// How loud a voice is before its bus, as it was last told to be.
    [[nodiscard]] static float loudnessOf(const Voice& voice) noexcept {
        return voice.gain * voice.fade;
    }

    /// Gives the loudest placed voices of one channel that sound in this block a pair
    /// of ears each. With all in wear, a voice clearly louder than the quietest that
    /// has some takes the spare pair, one a block, and the other fades out of its own.
    void giveEars(std::size_t blockFrames) noexcept {
        // Three decibels: two alike do not take them from one another in turns.
        constexpr float kLouder = 1.4125F;
        if (!binaural || pairs.empty()) {
            return;
        }
        std::uint32_t worn = 0;
        Voice* quietest = nullptr;
        for (Voice& voice : voices) {
            if (voice.active && voice.ears >= 0) {
                ++worn;
                quietest = quietest == nullptr || loudnessOf(voice) < loudnessOf(*quietest) ? &voice : quietest;
            }
        }
        while (true) {
            Voice* loudest = nullptr;
            for (Voice& voice : voices) {
                const bool kSounds = voice.active && !voice.stopping && voice.startAt < rendered + blockFrames;
                if (kSounds && voice.placed && voice.channels == 1 && voice.ears < 0 &&
                    (loudest == nullptr || loudnessOf(voice) > loudnessOf(*loudest))) {
                    loudest = &voice;
                }
            }
            if (loudest == nullptr || freePairs.empty()) {
                return;
            }
            const bool kFull = worn >= earsWorn();
            if (kFull && (quietest == nullptr || loudnessOf(*loudest) <= loudnessOf(*quietest) * kLouder)) {
                return;
            }
            loudest->ears = freePairs.back();
            freePairs.pop_back();
            static_cast<void>(maudBinaural_Reset(pairs[static_cast<std::size_t>(loudest->ears)]));
            if (kFull) {
                quietest->leavesEars = true;
                return;
            }
            ++worn;
        }
    }

    void apply(const Command& command) noexcept {
        switch (command.kind) {
        case Command::Kind::Play: {
            Voice& voice = voices[command.voice];
            const std::uint32_t kChannels =
                command.stream != nullptr ? command.stream->channels() : command.clip->channels;
            const std::array<float, 2> kSides = panGains(kChannels, command.pan);
            voice = Voice{.active = true,
                          .generation = command.generation,
                          .clip = command.clip,
                          .stream = command.stream,
                          .channels = kChannels,
                          .bus = command.bus,
                          .position = static_cast<double>(command.startFrame),
                          .pitch = Glide{command.pitch},
                          .gain = command.value,
                          .currentGain = command.value,
                          .sides = kSides,
                          .currentSides = kSides,
                          .loop = command.loop,
                          .loopStart = command.loopStart,
                          .loopEnd = command.loopEnd != 0 || command.clip == nullptr
                                         ? command.loopEnd
                                         : static_cast<std::uint32_t>(command.clip->frames()),
                          .air = command.air,
                          .occlusion = command.occlusion,
                          .filtered = needsFilter(command.air, command.occlusion),
                          .place = command.place,
                          .placed = command.placed,
                          .startAt = command.at > rendered ? command.at : 0,
                          .risen = command.rises ? 0.0F : 1.0F,
                          .riseStep = 1.0F / std::max(settings.shortestFade * static_cast<float>(settings.rate), 1.0F),
                          .keepsTime = command.keepsTime};
            for (maudDirectEffect* effect : filters[command.voice].channels) {
                static_cast<void>(maudDirectEffect_Reset(effect));
            }
            if (command.keepsTime && command.at != 0 && command.at < rendered) {
                // Late, it comes in where it would be, from within its wave.
                const std::uint32_t kRate = command.stream != nullptr ? command.stream->rate() : command.clip->rate;
                voice.position += static_cast<double>(rendered - command.at) * command.pitch *
                                  static_cast<double>(kRate) / static_cast<double>(settings.rate);
                voice.risen = 0;
            }
            break;
        }
        case Command::Kind::Stop: {
            Voice& voice = voices[command.voice];
            if (voice.active && voice.generation == command.generation) {
                const float kStep = 1.0F / std::max(command.value, 1.0F);
                if (voice.stopping) {
                    voice.fadeStep = command.at <= rendered ? std::max(voice.fadeStep, kStep) : voice.fadeStep;
                } else if (command.at <= rendered) {
                    voice.stopping = true;
                    voice.fadeStep = kStep;
                    voice.stopAt = 0;
                } else if (voice.stopAt == 0 || command.at <= voice.stopAt) {
                    // Of two stops to come the earlier stands, and of two on
                    // one frame the later asked for.
                    voice.stopAt = command.at;
                    voice.stopStep = kStep;
                }
            }
            break;
        }
        case Command::Kind::Volume:
        case Command::Kind::Pitch: {
            Voice& voice = voices[command.voice];
            if (voice.active && voice.generation == command.generation) {
                if (command.kind == Command::Kind::Pitch) {
                    voice.pitch.go(command.value, rendered, settings.rate);
                    break;
                }
                voice.gain = command.value;
                // One waiting for its frame begins at its latest volume.
                voice.currentGain = voice.startAt != 0 ? command.value : voice.currentGain;
            }
            break;
        }
        case Command::Kind::Pan: {
            Voice& voice = voices[command.voice];
            if (voice.active && voice.generation == command.generation) {
                voice.sides = panGains(voice.channels, command.pan);
                if (voice.startAt != 0) {
                    voice.currentSides = voice.sides;
                }
            }
            break;
        }
        case Command::Kind::BusVolume:
            buses[command.bus].fader = command.value;
            break;
        case Command::Kind::BusMuted:
            buses[command.bus].muted = command.value != 0;
            break;
        case Command::Kind::BusPitch:
            buses[command.bus].pitch.go(command.value, rendered, settings.rate);
            break;
        case Command::Kind::EffectParameter:
            buses[command.bus].effects[command.effect].set(command.parameter, command.band, command.value);
            break;
        case Command::Kind::Air: {
            Voice& voice = voices[command.voice];
            if (voice.active && voice.generation == command.generation) {
                voice.air = command.air;
                filterFrom(voice);
            }
            break;
        }
        case Command::Kind::Occlusion: {
            Voice& voice = voices[command.voice];
            if (voice.active && voice.generation == command.generation) {
                voice.occlusion = command.occlusion;
                filterFrom(voice);
            }
            break;
        }
        case Command::Kind::Place: {
            Voice& voice = voices[command.voice];
            if (voice.active && voice.generation == command.generation) {
                voice.place = command.place;
                voice.placed = true;
            }
            break;
        }
        case Command::Kind::Binaural:
            // Each voice turned to it starts at its place rather than
            // fading from where it was last heard so.
            if (command.placed && !binaural) {
                for (maudBinaural* effect : pairs) {
                    static_cast<void>(maudBinaural_Reset(effect));
                }
            }
            binaural = command.placed;
            break;
        case Command::Kind::Ears:
            pairs = command.ears;
            // The first is the first taken.
            for (std::size_t at = pairs.size(); at > 0; --at) {
                freePairs.push_back(static_cast<std::int32_t>(at - 1));
            }
            break;
        case Command::Kind::Analyze:
            readings.read(command.bus, command.analyzer);
            break;
        }
    }

    /// One voice into its bus for `frames` frames, through its filter once
    /// it has been given air or occlusion, and for a voice with a pair of ears in a
    /// binaural mixer, through those in place of its pan. Where that changes while
    /// it plays, one fades into the other across the block.
    /// A voice waiting for its frame begins there, the block's frames
    /// before it left as they are; one stopped before it began never sounds.
    void mixVoice(Voice& voice, std::size_t blockFrames) noexcept {
        std::size_t offset = 0;
        if (voice.startAt != 0) {
            if (voice.stopping || (voice.stopAt != 0 && voice.stopAt <= voice.startAt)) {
                finish(voice);
                return;
            }
            if (voice.startAt >= rendered + blockFrames) {
                return;
            }
            offset = static_cast<std::size_t>(voice.startAt - rendered);
            voice.startAt = 0;
        }
        const std::size_t frames = blockFrames - offset;
        float* const bus = buses[voice.bus].buffer.data() + (offset * 2);
        const bool kThroughEars = binaural && voice.ears >= 0 && !voice.leavesEars;
        const bool kTurns = std::exchange(voice.heard, true) && voice.throughEars != kThroughEars;
        const bool kBinaural = kThroughEars || kTurns;
        voice.throughEars = kThroughEars;
        const bool kFiltered = voice.filtered;
        // One channel goes through one filter, whether its pan or a pair of ears
        // comes after it.
        const bool kOneChannel = kBinaural || voice.channels == 1;
        // Its own until the end of this block, though it may finish within it.
        const std::int32_t kPair = voice.ears;
        const std::array<float, 2> kSides = voice.currentSides;
        if (!kBinaural && !kFiltered) {
            mixSource(voice, frames, bus, rendered + offset, false);
            return;
        }
        std::fill_n(unfiltered.begin(), frames * 2, 0.0F);
        mixSource(voice, frames, unfiltered.data(), rendered + offset, kOneChannel);
        // Its filters remember what they heard, as a bus's effects do.
        static_cast<void>(silenceBroken({unfiltered.data(), frames * 2}));
        maudDirectParams params = maudDefaultDirectParams();
        if (!std::exchange(voice.clearFirst, false)) {
            params.distance = voice.air;
            params.occlusion = voice.occlusion.hidden;
            std::ranges::copy(voice.occlusion.transmission, std::begin(params.transmission));
        }
        const auto kIndex = static_cast<std::size_t>(&voice - voices.data());
        const auto kFrames = static_cast<std::uint32_t>(frames);
        if (kOneChannel) {
            for (std::size_t frame = 0; frame < frames; ++frame) {
                oneSide[frame] = unfiltered[frame * 2];
            }
            if (kFiltered) {
                static_cast<void>(maudDirectEffect_Process(
                    filters[kIndex].channels[0], &params, oneSide.data(), oneSide.data(), kFrames));
            }
            if (kBinaural) {
                const maudBinauralParams kHeard{
                    .position = maudVector3{.x = voice.place.x, .y = voice.place.y, .z = voice.place.z}, .gain = 1.0F};
                float* const kEars[2] = {ears[0].data(), ears[1].data()};
                // Refused only for parameters not finite, which no voice has.
                static_cast<void>(maudBinaural_Process(
                    pairs[static_cast<std::size_t>(kPair)], &kHeard, oneSide.data(), kEars, kFrames));
            }
            for (std::size_t side = 0; side < 2; ++side) {
                const float kTurn = (voice.sides[side] - kSides[side]) / static_cast<float>(frames);
                for (std::size_t frame = 0; frame < frames; ++frame) {
                    const float kPassed = static_cast<float>(frame) / static_cast<float>(frames);
                    const float kShare = kTurns ? (kThroughEars ? kPassed : 1 - kPassed) : (kBinaural ? 1.0F : 0.0F);
                    const float kPanned = oneSide[frame] * (kSides[side] + (kTurn * static_cast<float>(frame)));
                    bus[(frame * 2) + side] += kBinaural ? kPanned + ((ears[side][frame] - kPanned) * kShare) : kPanned;
                }
            }
            return;
        }
        const PathFilter& filter = filters[kIndex];
        for (std::size_t side = 0; side < 2; ++side) {
            for (std::size_t frame = 0; frame < frames; ++frame) {
                oneSide[frame] = unfiltered[(frame * 2) + side];
            }
            // Refused only for parameters not finite, which no voice has.
            static_cast<void>(
                maudDirectEffect_Process(filter.channels[side], &params, oneSide.data(), oneSide.data(), kFrames));
            for (std::size_t frame = 0; frame < frames; ++frame) {
                bus[(frame * 2) + side] += oneSide[frame];
            }
        }
    }

    /// Begins a voice's stop once mixer frame `frame` is its stop's.
    static void stopOn(Voice& voice, std::uint64_t frame) noexcept {
        if (voice.stopAt != 0 && frame >= voice.stopAt) {
            voice.stopping = true;
            voice.fadeStep = voice.stopStep;
            voice.stopAt = 0;
        }
    }

    /// One voice's frames added into `out`, the first of them mixer frame
    /// `first`, panned unless `flat`.
    void mixSource(Voice& voice, std::size_t frames, float* out, std::uint64_t first, bool flat) noexcept {
        // A pan moves across the block as the gain does, never in one step.
        const std::array<float, 2> kSides = flat ? std::array{1.0F, 1.0F} : voice.currentSides;
        const std::array<float, 2> kTurn = flat ? std::array{0.0F, 0.0F}
                                                : std::array{(voice.sides[0] - kSides[0]) / static_cast<float>(frames),
                                                             (voice.sides[1] - kSides[1]) / static_cast<float>(frames)};
        voice.currentSides = voice.sides;
        if (voice.stream != nullptr) {
            mixStream(voice, frames, out, first, kSides, kTurn);
            return;
        }
        const Clip& clip = *voice.clip;
        const std::size_t kLength = clip.frames();
        const Steps kSteps = stepsOf(voice, clip.rate, frames);
        const float kFrom = voice.currentGain;
        const float kRamp = (voice.gain - kFrom) / static_cast<float>(frames);
        const std::size_t kSpan = voice.loopEnd - voice.loopStart;
        const auto kSample = [&clip, kLength, kSpan, &voice](std::size_t frame, std::size_t channel) {
            if (voice.loop && frame >= voice.loopEnd) {
                frame = voice.loopStart + ((frame - voice.loopStart) % kSpan);
            } else if (frame >= kLength) {
                return 0.0F;
            }
            return clip.samples[(frame * clip.channels) + channel];
        };
        const auto kBefore = [&kSample, &voice](std::size_t frame, std::size_t channel) {
            if (voice.round && frame == voice.loopStart) {
                return kSample(voice.loopEnd - 1, channel);
            }
            return frame == 0 ? 0.0F : kSample(frame - 1, channel);
        };
        for (std::size_t frame = 0; frame < frames; ++frame) {
            if (voice.loop && voice.position >= static_cast<double>(voice.loopEnd)) {
                const double kOver = voice.position - static_cast<double>(voice.loopStart);
                voice.position =
                    static_cast<double>(voice.loopStart) +
                    (kOver - (static_cast<double>(kSpan) * std::floor(kOver / static_cast<double>(kSpan))));
                voice.round = true;
            } else if (voice.position >= static_cast<double>(kLength)) {
                finish(voice);
                return;
            }
            stopOn(voice, first + frame);
            if (voice.stopping) {
                voice.fade -= voice.fadeStep;
                if (voice.fade <= 0) {
                    finish(voice);
                    return;
                }
            }
            const auto kWhole = static_cast<std::size_t>(voice.position);
            const auto kPart = static_cast<float>(voice.position - static_cast<double>(kWhole));
            const float kGain = (kFrom + (kRamp * static_cast<float>(frame))) * voice.fade * voice.risen;
            voice.risen = std::min(1.0F, voice.risen + voice.riseStep);
            std::array<float, 2> heard{};
            for (std::size_t channel = 0; channel < clip.channels; ++channel) {
                heard[channel] = kPart == 0 ? kSample(kWhole, channel)
                                            : between(kBefore(kWhole, channel),
                                                      kSample(kWhole, channel),
                                                      kSample(kWhole + 1, channel),
                                                      kSample(kWhole + 2, channel),
                                                      kPart);
            }
            for (std::size_t side = 0; side < 2; ++side) {
                const float kSide = kSides[side] + (kTurn[side] * static_cast<float>(frame));
                out[(frame * 2) + side] += heard[std::min<std::size_t>(side, clip.channels - 1)] * kGain * kSide;
            }
            voice.position += kSteps.at(frame);
        }
        voice.currentGain = voice.gain;
    }

    /// By a voice's pitch and its bus's, which one that keeps its own time does not follow.
    [[nodiscard]] Steps stepsOf(const Voice& voice, std::uint32_t rate, std::size_t frames) const noexcept {
        return {voice.pitch, voice.keepsTime ? Glide{} : buses[voice.bus].pitch, double(rate) / settings.rate, frames};
    }

    /// One streaming voice into its bus: its position counts from the
    /// stream's next frame, and what it passes is consumed. A ring run dry
    /// is silent and counts each frame; the voice waits where it is, or goes on
    /// unheard where it keeps time.
    void mixStream(Voice& voice,
                   std::size_t frames,
                   float* out,
                   std::uint64_t first,
                   const std::array<float, 2>& sides,
                   const std::array<float, 2>& turn) noexcept {
        Stream& stream = *voice.stream;
        const Steps kSteps = stepsOf(voice, stream.rate(), frames);
        const float kFrom = voice.currentGain;
        const float kRamp = (voice.gain - kFrom) / static_cast<float>(frames);
        // A frame on: what it passes is let go of, as far as it is there.
        const auto kGoOn = [&voice, &stream, &kSteps](std::size_t available, std::size_t frame) {
            voice.position += kSteps.at(frame);
            const auto kPassed = std::min(static_cast<std::size_t>(voice.position), available);
            if (kPassed != 0) {
                voice.passed = {stream.sample(kPassed - 1, 0), stream.sample(kPassed - 1, 1)};
            }
            stream.consume(kPassed);
            voice.position -= static_cast<double>(kPassed);
        };
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const auto kWhole = static_cast<std::size_t>(voice.position);
            // It stops in its time though its ring is dry.
            stopOn(voice, first + frame);
            if (voice.stopping) {
                voice.fade -= voice.fadeStep;
                if (voice.fade <= 0) {
                    finish(voice);
                    return;
                }
            }
            const bool kEnded = stream.ended();
            const std::size_t kAvailable = stream.available();
            if (kAvailable < kWhole + 3) {
                if (kEnded && kAvailable <= kWhole) {
                    finish(voice);
                    return;
                }
                if (!kEnded) {
                    stream.countUnderrun();
                    if (voice.keepsTime) {
                        // It comes back where it would be, from within its wave.
                        kGoOn(kAvailable, frame);
                        voice.risen = 0;
                    }
                    continue;
                }
            }
            const auto kPart = static_cast<float>(voice.position - static_cast<double>(kWhole));
            const float kGain = (kFrom + (kRamp * static_cast<float>(frame))) * voice.fade * voice.risen;
            voice.risen = std::min(1.0F, voice.risen + voice.riseStep);
            // Past the last frame of one that has ended there is silence.
            const auto kSample = [&stream, kAvailable](std::size_t at, std::uint32_t channel) {
                return at < kAvailable ? stream.sample(at, channel) : 0.0F;
            };
            for (std::uint32_t channel = 0; channel < 2; ++channel) {
                const float kValue = between(kWhole == 0 ? voice.passed[channel] : stream.sample(kWhole - 1, channel),
                                             stream.sample(kWhole, channel),
                                             kSample(kWhole + 1, channel),
                                             kSample(kWhole + 2, channel),
                                             kPart);
                const float kSide = sides[channel] + (turn[channel] * static_cast<float>(frame));
                out[(frame * 2) + channel] += kValue * kGain * kSide;
            }
            kGoOn(kAvailable, frame);
        }
        voice.currentGain = voice.gain;
    }

    void finish(Voice& voice) noexcept {
        voice.active = false;
        if (voice.ears >= 0) {
            freePairs.push_back(std::exchange(voice.ears, -1));
        }
        // Never full: a voice finishes once a use, and is not reused before
        // the owner collects it.
        static_cast<void>(finished.push(
            Finished{.voice = static_cast<std::uint32_t>(&voice - voices.data()), .generation = voice.generation}));
    }

    void addInto(std::vector<float>& target, const float* from, std::size_t frames, float gain) noexcept {
        for (std::size_t index = 0; index < frames * 2; ++index) {
            target[index] += from[index] * gain;
        }
    }

    /// Counts the frames of a block of the mix that pass full scale. Only the
    /// mix thread writes what it counts into.
    void countPast(std::span<const float> mix) noexcept {
        const BusMeter kMaster = readings.meter(0);
        if (!(std::max(kMaster.peakLeft, kMaster.peakRight) > 1)) {
            return;
        }
        std::uint64_t past = 0;
        float most = highest.load(std::memory_order_relaxed);
        for (std::size_t at = 0; at < mix.size(); at += 2) {
            const float kLevel = std::max(std::abs(mix[at]), std::abs(mix[at + 1]));
            past += kLevel > 1 ? 1U : 0U;
            most = std::max(most, kLevel);
        }
        highest.store(most, std::memory_order_relaxed);
        pastFull.fetch_add(past, std::memory_order_release);
    }

    /// Silences a block that holds what is no number, or without end, and counts
    /// the frames that do: whatever remembers it would give nothing else from
    /// then on. Whether it did.
    bool silenceBroken(std::span<float> block) noexcept {
        // By the bits, without a branch: every block passes here.
        std::uint32_t found = 0;
        for (const float kSample : block) {
            constexpr std::uint32_t kEndless = 0x7F80'0000;
            found |= (std::bit_cast<std::uint32_t>(kSample) & kEndless) == kEndless ? 1U : 0U;
        }
        if (found == 0) {
            return false;
        }
        std::uint64_t wrong = 0;
        for (std::size_t at = 0; at < block.size(); at += 2) {
            wrong += std::isfinite(block[at]) && std::isfinite(block[at + 1]) ? 0U : 1U;
        }
        broken.fetch_add(wrong, std::memory_order_relaxed);
        std::ranges::fill(block, 0.0F);
        return true;
    }

    void renderBlock(float* output, std::size_t frames) noexcept {
        Command command;
        while (commands.pop(command)) {
            apply(command);
        }
        for (BusRuntime& bus : buses) {
            std::fill_n(bus.buffer.begin(), frames * 2, 0.0F);
            bus.pitch.pass(frames, settings.rate);
        }
        giveEars(frames);
        for (Voice& voice : voices) {
            if (voice.active) {
                voice.pitch.pass(frames, settings.rate);
                mixVoice(voice, frames);
            }
            if (std::exchange(voice.leavesEars, false) && voice.ears >= 0) {
                freePairs.push_back(std::exchange(voice.ears, -1));
            }
        }
        const bool kBackground = background.advance(frames);
        for (std::size_t bus = 0; kBackground && bus < buses.size(); ++bus) {
            if (background.turnsDownOwn(bus)) {
                background.turnDown({buses[bus].buffer.data(), frames * 2});
            }
        }
        const auto kSend = [&](std::size_t from, SendPosition position) {
            const BusRuntime& bus = buses[from];
            for (std::size_t send = 0; send < bus.sends.size(); ++send) {
                std::vector<float>& target = buses[bus.sends[send].target].buffer;
                if (bus.sends[send].position != position) {
                    continue;
                }
                if (kBackground && background.escapes(from, bus.sends[send].target)) {
                    background.addInto({target.data(), frames * 2}, bus.buffer.data(), bus.sendGains[send]);
                } else {
                    addInto(target, bus.buffer.data(), frames, bus.sendGains[send]);
                }
            }
        };
        for (const std::size_t kIndex : order) {
            BusRuntime& bus = buses[kIndex];
            float* const buffer = bus.buffer.data();
            for (EffectRuntime& effect : bus.effects) {
                // A key is mixed before the bus it keys (Layout::mixOrder).
                const std::optional<std::size_t> kKey = effect.key();
                effect.run(buffer, kKey ? buses[*kKey].buffer.data() : nullptr, frames);
            }
            if (silenceBroken({buffer, frames * 2})) {
                for (EffectRuntime& effect : bus.effects) {
                    effect.mend();
                }
            }
            if (kBackground && background.turnsDown(kIndex)) {
                background.turnDown({buffer, frames * 2});
            }
            kSend(kIndex, SendPosition::PreFader);
            // The fader moves across the block, never in one step.
            const float kTarget = bus.muted ? 0.0F : bus.fader;
            const float kRamp = (kTarget - bus.currentFader) / static_cast<float>(frames);
            std::array<float, 2> peak{};
            std::array<float, 2> power{};
            for (std::size_t frame = 0; frame < frames; ++frame) {
                const float kGain = bus.currentFader + (kRamp * static_cast<float>(frame));
                for (std::size_t channel = 0; channel < 2; ++channel) {
                    float& sample = buffer[(frame * 2) + channel];
                    sample *= kGain;
                    peak[channel] = std::max(peak[channel], std::abs(sample));
                    power[channel] += sample * sample;
                }
            }
            bus.currentFader = kTarget;
            kSend(kIndex, SendPosition::PostFader);
            if (bus.parent != kIndex) {
                addInto(buses[bus.parent].buffer, buffer, frames, 1.0F);
            }
            readings.hear(kIndex, {.samples = buffer, .frames = frames, .peak = peak, .power = power});
        }
        std::copy_n(buses[0].buffer.begin(), frames * 2, output);
        countPast(std::span{output, frames * 2});
        rendered += frames;
        clock.store(rendered, std::memory_order_release);
    }
};

Mixer::Mixer(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Mixer::~Mixer() = default;

result::Result<std::unique_ptr<Mixer>> Mixer::create(const Layout& layout, const MixerSettings& settings) {
    if (layout.buses.empty() || settings.rate < 8'000 || settings.rate > 192'000 || settings.blockFrames == 0 ||
        settings.voices == 0 || settings.commandQueue == 0) {
        return result::fail(
            result::ErrorClass::InvalidArgument,
            kAudioDomain,
            code(AudioError::BadSettings),
            "a mixer needs a layout, a rate of 8 to 192 kHz, and room for blocks, voices, and commands");
    }
    auto state = std::make_unique<State>(layout, settings);
    if (!state->makeFilters()) {
        return result::fail(result::ErrorClass::ResourceExhausted,
                            kAudioDomain,
                            code(AudioError::NoVoice),
                            "the voices' filters could not be made");
    }
    auto mixer = std::unique_ptr<Mixer>{new Mixer{std::move(state)}};
    if (settings.hrtf != nullptr) {
        RAWFRAME_TRY(mixer->giveHrtf(settings.hrtf));
    }
    return mixer;
}

result::Status Mixer::giveHrtf(std::shared_ptr<const Hrtf> hrtf) {
    State& state = *state_;
    if (hrtf == nullptr || hrtf->rate() != state.settings.rate) {
        // Its responses are for one rate; at another every direction would
        // be heard wrong.
        return result::fail(result::ErrorClass::InvalidArgument,
                            kAudioDomain,
                            code(AudioError::BadHrtf),
                            "an HRTF set is loaded at its mixer's rate");
    }
    if (!state.ownPairs.empty()) {
        return result::fail(result::ErrorClass::FailedPrecondition,
                            kAudioDomain,
                            code(AudioError::BadHrtf),
                            "a mixer has one HRTF set");
    }
    if (!state.makeEars(hrtf->state_->set)) {
        return result::fail(result::ErrorClass::ResourceExhausted,
                            kAudioDomain,
                            code(AudioError::NoVoice),
                            "the ears of the voices could not be made");
    }
    state.settings.hrtf = std::move(hrtf);
    state.send(Command{.kind = Command::Kind::Ears, .ears = state.ownPairs});
    setBinaural(true);
    return {};
}

result::Result<Playback> Mixer::play(std::shared_ptr<const Clip> clip, const PlayParameters& parameters) {
    State& state = *state_;
    const std::size_t kFrames = clip == nullptr ? 0 : clip->frames();
    const std::size_t kLoopEnd = parameters.loopEnd == 0 ? kFrames : parameters.loopEnd;
    if (clip == nullptr || clip->channels == 0 || clip->channels > 2 || clip->rate == 0 || kFrames == 0 ||
        kFrames > 0xFFFF'FFFFU || !isLevel(parameters.volume) || parameters.bus >= state.layout.buses.size() ||
        !(parameters.pitch > 0) || !std::isfinite(parameters.pitch) || parameters.startFrame >= kFrames ||
        (parameters.loop && (parameters.loopStart >= kLoopEnd || kLoopEnd > kFrames))) {
        return result::fail(result::ErrorClass::InvalidArgument,
                            kAudioDomain,
                            code(AudioError::BadPlay),
                            "a play needs a clip of one or two channels, a bus of the layout, a volume, a pitch above "
                            "nought, and a loop inside the clip");
    }
    const auto kFree = std::ranges::find(state.slots, false, &Slot::used);
    if (kFree == state.slots.end()) {
        ++state.statistics.voicesExhausted;
        return result::fail(
            result::ErrorClass::ResourceExhausted, kAudioDomain, code(AudioError::NoVoice), "every voice is in use");
    }
    const auto kVoice = static_cast<std::uint32_t>(kFree - state.slots.begin());
    const std::uint32_t kGeneration = kFree->generation + 1;
    const Command kPlay{.kind = Command::Kind::Play,
                        .voice = kVoice,
                        .generation = kGeneration,
                        .clip = clip.get(),
                        .bus = static_cast<std::uint32_t>(parameters.bus),
                        .value = gainOf(parameters.volume),
                        .pitch = parameters.pitch,
                        .pan = std::clamp(parameters.pan, -1.0F, 1.0F),
                        .air = airOf(parameters.airDistance),
                        .occlusion = occlusionOf(parameters.occlusion),
                        .place = parameters.place.value_or(Place{}),
                        .placed = parameters.place && finitePlace(*parameters.place),
                        .loop = parameters.loop,
                        .loopStart = parameters.loopStart,
                        .loopEnd = parameters.loopEnd,
                        .startFrame = parameters.startFrame,
                        .rises = parameters.rises,
                        .keepsTime = parameters.keepsTime,
                        .at = state.scheduled(parameters.at)};
    if (!state.send(kPlay)) {
        return queueFull();
    }
    *kFree = Slot{.clip = std::move(clip),
                  .stream = nullptr,
                  .generation = kGeneration,
                  .state = PlaybackState::Playing,
                  .used = true};
    return Playback{.voice = kVoice, .generation = kGeneration};
}

result::Result<Playback> Mixer::play(std::shared_ptr<Stream> stream, const PlayParameters& parameters) {
    State& state = *state_;
    if (stream == nullptr || !isLevel(parameters.volume) || parameters.bus >= state.layout.buses.size() ||
        !(parameters.pitch > 0) || !std::isfinite(parameters.pitch) || parameters.loop || parameters.startFrame != 0) {
        return result::fail(
            result::ErrorClass::InvalidArgument,
            kAudioDomain,
            code(AudioError::BadPlay),
            "a stream's play needs a bus of the layout, a volume and a pitch above nought, and no loop or "
            "start frame of its own");
    }
    const auto kFree = std::ranges::find(state.slots, false, &Slot::used);
    if (kFree == state.slots.end()) {
        ++state.statistics.voicesExhausted;
        return result::fail(
            result::ErrorClass::ResourceExhausted, kAudioDomain, code(AudioError::NoVoice), "every voice is in use");
    }
    if (!stream->claimPlay()) {
        return result::fail(result::ErrorClass::FailedPrecondition,
                            kAudioDomain,
                            code(AudioError::BadPlay),
                            "the stream is already playing");
    }
    const auto kVoice = static_cast<std::uint32_t>(kFree - state.slots.begin());
    const std::uint32_t kGeneration = kFree->generation + 1;
    if (!state.send(Command{.kind = Command::Kind::Play,
                            .voice = kVoice,
                            .generation = kGeneration,
                            .stream = stream.get(),
                            .bus = static_cast<std::uint32_t>(parameters.bus),
                            .value = gainOf(parameters.volume),
                            .pitch = parameters.pitch,
                            .pan = std::clamp(parameters.pan, -1.0F, 1.0F),
                            .air = airOf(parameters.airDistance),
                            .occlusion = occlusionOf(parameters.occlusion),
                            .place = parameters.place.value_or(Place{}),
                            .placed = parameters.place && finitePlace(*parameters.place),
                            .rises = parameters.rises,
                            .keepsTime = parameters.keepsTime,
                            .at = state.scheduled(parameters.at)})) {
        stream->releasePlay();
        return queueFull();
    }
    *kFree = Slot{.clip = nullptr,
                  .stream = std::move(stream),
                  .generation = kGeneration,
                  .state = PlaybackState::Playing,
                  .used = true};
    return Playback{.voice = kVoice, .generation = kGeneration};
}

void Mixer::stop(Playback playback, float fade, std::uint64_t at) {
    State& state = *state_;
    Slot* slot = state.slotOf(playback);
    if (slot == nullptr || slot->state == PlaybackState::Finished) {
        return;
    }
    const float kFrames =
        fade < 0 ? 1 : std::max(fade, state.settings.shortestFade) * static_cast<float>(state.settings.rate);
    // Stopping already: only a stop no later than one still to come counts, and of
    // one that fades already a shorter fade.
    const bool kSooner = slot->stopAt == 0 ? at == 0 && kFrames < slot->fadeFrames : at == 0 || at <= slot->stopAt;
    if (slot->state == PlaybackState::Stopping && !kSooner) {
        return;
    }
    state.send(Command{.kind = Command::Kind::Stop,
                       .voice = playback.voice,
                       .generation = playback.generation,
                       .value = kFrames,
                       .at = state.scheduled(at)});
    slot->state = PlaybackState::Stopping;
    slot->stopAt = at > state.clock.load(std::memory_order_acquire) ? at : 0;
    slot->fadeFrames = kFrames;
}

void Mixer::setVolume(Playback playback, float decibels) {
    State& state = *state_;
    if (state.slotOf(playback) != nullptr && isLevel(decibels)) {
        state.send(Command{.kind = Command::Kind::Volume,
                           .voice = playback.voice,
                           .generation = playback.generation,
                           .value = gainOf(decibels)});
    }
}

void Mixer::setPitch(Playback playback, float pitch) {
    State& state = *state_;
    if (state.slotOf(playback) != nullptr && pitch > 0 && std::isfinite(pitch)) {
        state.send(Command{
            .kind = Command::Kind::Pitch, .voice = playback.voice, .generation = playback.generation, .value = pitch});
    }
}

void Mixer::setPan(Playback playback, float pan) {
    State& state = *state_;
    if (state.slotOf(playback) != nullptr && std::isfinite(pan)) {
        state.send(Command{.kind = Command::Kind::Pan,
                           .voice = playback.voice,
                           .generation = playback.generation,
                           .pan = std::clamp(pan, -1.0F, 1.0F)});
    }
}

void Mixer::setAirDistance(Playback playback, float meters) {
    State& state = *state_;
    if (state.slotOf(playback) != nullptr && std::isfinite(meters) && meters >= 0) {
        state.send(Command{
            .kind = Command::Kind::Air, .voice = playback.voice, .generation = playback.generation, .air = meters});
    }
}

void Mixer::setOcclusion(Playback playback, Occlusion occlusion) {
    State& state = *state_;
    if (state.slotOf(playback) != nullptr && validOcclusion(occlusion)) {
        state.send(Command{.kind = Command::Kind::Occlusion,
                           .voice = playback.voice,
                           .generation = playback.generation,
                           .occlusion = occlusion});
    }
}

void Mixer::setPlace(Playback playback, Place place) {
    State& state = *state_;
    if (state.slotOf(playback) != nullptr && finitePlace(place)) {
        state.send(Command{.kind = Command::Kind::Place,
                           .voice = playback.voice,
                           .generation = playback.generation,
                           .place = place,
                           .placed = true});
    }
}

void Mixer::setBinaural(bool binaural) {
    State& state = *state_;
    const bool kBinaural = binaural && !state.ownPairs.empty();
    if (kBinaural != state.binauralOwner) {
        state.send(Command{.kind = Command::Kind::Binaural, .placed = kBinaural});
        state.binauralOwner = kBinaural;
    }
}

bool Mixer::binaural() const noexcept {
    return state_->binauralOwner;
}

void Mixer::setBusVolume(std::size_t bus, float decibels) {
    State& state = *state_;
    if (bus < state.layout.buses.size() && isLevel(decibels)) {
        state.busDecibels[bus] = decibels;
        const float kRole = state.roleDecibels[static_cast<std::size_t>(state.layout.buses[bus].role)];
        state.send(Command{.kind = Command::Kind::BusVolume,
                           .bus = static_cast<std::uint32_t>(bus),
                           .value = gainOf(decibels + kRole + state.driveDecibels[bus])});
    }
}

void Mixer::setBackground(float decibels) {
    if (std::isfinite(decibels)) {
        state_->background.set(decibels <= kSilentBackground ? 0.0F : gainOf(std::min(decibels, 0.0F)));
    }
}

void Mixer::setRoleVolume(Role role, float decibels) {
    State& state = *state_;
    const auto kRole = static_cast<std::size_t>(role);
    if (role == Role::None || kRole >= state.roleDecibels.size() || !std::isfinite(decibels)) {
        return;
    }
    state.roleDecibels[kRole] = std::clamp(decibels, kQuietestRole, kLoudestRole);
    for (std::size_t bus = 0; bus < state.layout.buses.size(); ++bus) {
        if (state.layout.buses[bus].role == role) {
            state.send(Command{
                .kind = Command::Kind::BusVolume,
                .bus = static_cast<std::uint32_t>(bus),
                .value = gainOf(state.busDecibels[bus] + state.roleDecibels[kRole] + state.driveDecibels[bus])});
        }
    }
}

bool Mixer::setBusDrive(std::size_t bus, float decibels, float pitch) {
    State& state = *state_;
    if (bus >= state.layout.buses.size() || !std::isfinite(decibels) || !std::isfinite(pitch) || !(pitch > 0)) {
        return false;
    }
    state.driveDecibels[bus] = decibels;
    state.drivePitch[bus] = pitch;
    const float kRole = state.roleDecibels[static_cast<std::size_t>(state.layout.buses[bus].role)];
    bool sent = state.send(Command{.kind = Command::Kind::BusVolume,
                                   .bus = static_cast<std::uint32_t>(bus),
                                   .value = gainOf(state.busDecibels[bus] + kRole + decibels)});
    // Each bus's parent comes before it, so its pitch is there to be taken; only
    // what changed goes.
    std::vector<float> through(state.layout.buses.size(), 1.0F);
    for (std::size_t index = 0; index < through.size(); ++index) {
        const std::size_t kParent = state.layout.buses[index].parent;
        through[index] = std::clamp(state.drivePitch[index] * (kParent != index ? through[kParent] : 1.0F),
                                    kLowestDrivenPitch,
                                    kHighestDrivenPitch);
        if (through[index] == state.sentPitch[index]) {
            continue;
        }
        if (state.send(Command{
                .kind = Command::Kind::BusPitch, .bus = static_cast<std::uint32_t>(index), .value = through[index]})) {
            state.sentPitch[index] = through[index];
        } else {
            sent = false;
        }
    }
    return sent;
}

float Mixer::busPitch(std::size_t bus) const noexcept {
    return bus < state_->sentPitch.size() ? state_->sentPitch[bus] : 1.0F;
}

void Mixer::setBusMuted(std::size_t bus, bool muted) {
    State& state = *state_;
    if (bus < state.layout.buses.size()) {
        state.send(Command{
            .kind = Command::Kind::BusMuted, .bus = static_cast<std::uint32_t>(bus), .value = muted ? 1.0F : 0.0F});
    }
}

result::Status Mixer::setEffectParameter(
    std::size_t bus, std::size_t effect, EffectParameter parameter, float value, std::size_t band) {
    State& state = *state_;
    const auto kRefuse = [](std::string_view why) {
        return result::fail(result::ErrorClass::InvalidArgument, kAudioDomain, code(AudioError::BadParameter), why);
    };
    if (bus >= state.layout.buses.size() || effect >= state.layout.buses[bus].effects.size()) {
        return kRefuse("no such bus or effect");
    }
    const Effect& written = state.layout.buses[bus].effects[effect];
    const std::optional<ParameterRange> kRange = rangeOf(written.type, parameter);
    if (!kRange.has_value()) {
        return kRefuse("the effect has no such parameter, or it is fixed while it plays");
    }
    if (!std::isfinite(value) || value < kRange->lowest || value > kRange->highest) {
        return kRefuse("the value is outside the parameter's range");
    }
    const bool kBand = parameter == EffectParameter::BandFrequency || parameter == EffectParameter::BandGain ||
                       parameter == EffectParameter::BandQ;
    if (kBand && band >= written.bands.size()) {
        return kRefuse("the equalizer has no such band");
    }
    if (parameter == EffectParameter::BandGain && written.bands[band].shape == BandShape::Notch) {
        return kRefuse("a notch has no gain");
    }
    if (parameter == EffectParameter::Ratio &&
        (written.dynamics.processor == Processor::Limiter || written.dynamics.processor == Processor::Gate)) {
        return kRefuse("a limiter and a gate have no ratio");
    }
    state.send(Command{.kind = Command::Kind::EffectParameter,
                       .bus = static_cast<std::uint32_t>(bus),
                       .value = value,
                       .effect = static_cast<std::uint32_t>(effect),
                       .band = static_cast<std::uint32_t>(kBand ? band : 0),
                       .parameter = parameter});
    return {};
}

void Mixer::collect() {
    State& state = *state_;
    state.sendOwed();
    Finished done;
    while (state.finished.pop(done)) {
        Slot& slot = state.slots[done.voice];
        if (slot.generation == done.generation) {
            // The clip or stream is released here, on the owner's thread.
            if (slot.stream != nullptr) {
                slot.stream->releasePlay();
            }
            slot = Slot{.clip = nullptr,
                        .stream = nullptr,
                        .generation = slot.generation,
                        .state = PlaybackState::Finished,
                        .used = false};
        }
    }
}

PlaybackState Mixer::state(Playback playback) const noexcept {
    const State& state = *state_;
    if (playback.voice >= state.slots.size() || state.slots[playback.voice].generation != playback.generation) {
        return PlaybackState::Finished;
    }
    return state.slots[playback.voice].state;
}

result::Status Mixer::analyze(std::size_t bus) {
    State& state = *state_;
    if (bus >= state.layout.buses.size()) {
        return result::fail(
            result::ErrorClass::InvalidArgument, kAudioDomain, code(AudioError::BadParameter), "no such bus");
    }
    // One it has is given once more, which changes nothing.
    maudSpectrumAnalyzer* const analyzer = state.readings.analyzerOf(bus);
    if (analyzer == nullptr) {
        return result::fail(
            result::ErrorClass::ResourceExhausted, kAudioDomain, code(AudioError::BadSettings), "no analyzer was made");
    }
    if (!state.send(
            Command{.kind = Command::Kind::Analyze, .bus = static_cast<std::uint32_t>(bus), .analyzer = analyzer})) {
        return queueFull();
    }
    return {};
}

std::array<float, kSpectrumBands> Mixer::bands(std::size_t bus) const noexcept {
    return state_->readings.bands(bus);
}

BusMeter Mixer::meter(std::size_t bus) const noexcept {
    return state_->readings.meter(bus);
}

BusLevel Mixer::level(std::size_t bus) const noexcept {
    return state_->readings.level(bus);
}

std::size_t Mixer::voices() const noexcept {
    return state_->slots.size();
}

const MixerStatistics& Mixer::statistics() const noexcept {
    return state_->statistics;
}

PastFullScale Mixer::pastFullScale() const noexcept {
    const std::uint64_t kFrames = state_->pastFull.load(std::memory_order_acquire);
    return PastFullScale{.frames = kFrames,
                         .peak = state_->highest.load(std::memory_order_relaxed),
                         .broken = state_->broken.load(std::memory_order_relaxed)};
}

std::uint32_t Mixer::rate() const noexcept {
    return state_->settings.rate;
}

std::uint64_t Mixer::clock() const noexcept {
    return state_->clock.load(std::memory_order_acquire);
}

void Mixer::render(std::span<float> output) noexcept {
    State& state = *state_;
    const std::size_t kFrames = output.size() / 2;
    for (std::size_t done = 0; done < kFrames;) {
        const std::size_t kStep = std::min<std::size_t>(kFrames - done, state.settings.blockFrames);
        state.renderBlock(output.data() + (done * 2), kStep);
        done += kStep;
    }
}

} // namespace rawframe::audio
