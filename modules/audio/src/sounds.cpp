#include "rawframe/audio/sounds.h"

#include "acoustic_scene_state.h"
#include "rawframe/audio/acoustic_scene.h"
#include "rawframe/audio/errors.h"
#include "rawframe/world/random.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <maul-audio/spatializer.h>
#include <numbers>
#include <utility>

namespace rawframe::audio {

namespace {

std::unexpected<result::Error> refuse(result::ErrorClass errorClass, AudioError error, std::string_view why) {
    return std::unexpected<result::Error>{result::fail(errorClass, kAudioDomain, code(error), why).error()};
}

float distanceBetween(Position from, Position to) noexcept {
    return std::hypot(to.x - from.x, to.y - from.y, to.z - from.z);
}

/// What a streamed play decodes before it starts: 40 ms.
constexpr std::size_t kPrimedFrames = 1'920;

/// The points a sound with volume occlusion is seen by.
constexpr std::uint32_t kOcclusionPoints = 32;

/// How long what hides a sound takes to hide it whole, or to let it go, in
/// seconds: a ray at a wall's edge that turns from update to update is heard
/// as neither, and not as a flutter.
constexpr float kHidingSeconds = 0.1F;

/// The scene the spatializer's ray queries go to, or none for clear paths.
struct Rays {
    maudScene* scene = nullptr;
};

void anyHit(const maudRay* rays, std::uint32_t count, std::uint8_t* occluded, void* context) {
    const Rays& kRays = *static_cast<const Rays*>(context);
    if (kRays.scene == nullptr) {
        std::fill_n(occluded, count, std::uint8_t{0});
        return;
    }
    maudFindAnyHit(rays, count, occluded, kRays.scene);
}

void closestHit(const maudRay* rays, std::uint32_t count, maudRayHit* hits, void* context) {
    const Rays& kRays = *static_cast<const Rays*>(context);
    if (kRays.scene == nullptr) {
        std::fill_n(hits, count, maudRayHit{.distance = std::numeric_limits<float>::infinity()});
        return;
    }
    maudFindClosestHit(rays, count, hits, kRays.scene);
}

maudVector3 vectorOf(Position at) noexcept {
    return maudVector3{.x = at.x, .y = at.y, .z = at.z};
}

/// Occlusion asks only where a thing is: every pose faces the one way.
maudPose poseAt(Position at) noexcept {
    return maudPose{.position = vectorOf(at), .orientation = maudQuaternion{.x = 0, .y = 0, .z = 0, .w = 1}};
}

/// One instance, as the owner keeps it.
struct Live {
    std::uint32_t generation = 0;
    bool used = false;
    InstanceState state = InstanceState::Finished;
    std::size_t sound = 0;
    std::size_t variant = 0;
    std::optional<Position> at;
    /// Which way it faces, for its cone; where it was at the last update,
    /// and its velocity since, for Doppler.
    std::optional<Position> facing;
    std::optional<Position> lastAt;
    Position velocity;
    /// Its pitch from Doppler at the last update.
    float doppler = 1;
    float gain = 1;
    float pitch = 1;
    /// What its parameters make of its gain and pitch.
    float drivenGain = 1;
    float drivenPitch = 1;
    /// The order instances started in: lower is older.
    std::uint64_t started = 0;
    std::optional<Playback> playback;
    /// Where in its clip it is, in frames, kept by the owner so a virtual
    /// instance comes back where it would be.
    double frame = 0;
    /// Its gain after distance, last update: what `stop_quietest` weighs,
    /// with what its parameters make of it.
    float audible = 1;
    /// Its source in the spatializer, for a sound with occlusion, and what
    /// the scene hid of it at the last step.
    maudSourceId source{};
    Occlusion occlusion;
    /// The mixer frame it begins on, nought for at once, and its level on
    /// top of its gain.
    std::uint64_t on = 0;
    float level = 1;
    /// Whether its stream leaves out what it missed.
    bool keepsTime = false;
};

[[nodiscard]] Position movedBy(const Position& from, const Position& by) noexcept {
    return Position{.x = from.x + by.x, .y = from.y + by.y, .z = from.z + by.z};
}

} // namespace

struct Sounds::State {
    Mixer* mixer = nullptr;
    Layout layout;
    SoundsSettings settings;
    SoundsStatistics statistics;
    world::Pcg32 random = world::deriveStream(world::RootSeed{0}, "rawframe.audio", "sounds");
    std::vector<LoadedSound> sounds;
    /// Per sound and variant: its length in frames and its rate.
    std::vector<std::vector<std::pair<std::uint64_t, std::uint32_t>>> lengths;
    /// Per sound: the next variant in sequence, and the last one picked.
    std::vector<std::size_t> nextVariant;
    std::vector<std::optional<std::size_t>> lastVariant;
    /// Per on-demand sound: whether its variants are all in, and whether it
    /// was ever named wanted; the ones named since last taken.
    std::vector<bool> complete;
    std::vector<bool> asked;
    std::vector<std::size_t> wanted;
    /// Per sound: seconds since an instance of it last lived; the on-demand
    /// sounds let go since last taken.
    std::vector<float> idle;
    std::vector<std::size_t> idled;
    std::vector<Live> instances;
    std::uint64_t serial = 0;
    std::optional<Listener> listener;
    /// Where the listener was at the last update, and its velocity since.
    std::optional<Position> lastListener;
    Position listenerVelocity;
    /// What hides sounds with occlusion: the scene, and Maul Audio's
    /// spatializer whose ray queries go to it.
    std::shared_ptr<const AcousticScene> scene;
    Rays rays;
    maudSpatializer* spatializer = nullptr;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() {
        maudDestroySpatializer(spatializer);
    }

    [[nodiscard]] bool makeSpatializer() {
        maudSpatializerDef def = maudDefaultSpatializerDef();
        def.sourceCapacity = static_cast<std::uint32_t>(std::min<std::size_t>(instances.size(), MAUD_MAX_SOURCES));
        def.maxOcclusionSamples = kOcclusionPoints;
        def.anyHit = anyHit;
        def.closestHit = closestHit;
        def.rayContext = &rays;
        def.materialCapacity = static_cast<std::uint32_t>(kMaximumAcousticMaterials);
        def.reverbRays = 0;
        def.maxPaths = 0;
        return maudCreateSpatializer(&def, &spatializer) == maud_success;
    }

    /// Gives a spatial instance whose sound asks for occlusion its source;
    /// one the spatializer has no room for is heard clear.
    void addSource(Live& live) {
        const std::optional<Attenuation>& attenuation = sounds[live.sound].declaration.attenuation;
        if (!attenuation || attenuation->occlusion == OcclusionMethod::None || !live.at) {
            return;
        }
        maudSourceDef def = maudDefaultSourceDef();
        def.occlusion =
            attenuation->occlusion == OcclusionMethod::Volume ? maud_occlusionVolumetric : maud_occlusionRay;
        def.occlusionRadius = attenuation->occlusionRadius;
        def.occlusionSamples = kOcclusionPoints;
        def.enableTransmission = true;
        def.enablePathing = false;
        if (maudCreateSource(spatializer, &def, &live.source) != maud_success) {
            live.source = maudSourceId{};
        }
    }

    /// Moves what hides an instance toward `now`, the whole way in
    /// `kHidingSeconds`. While it is let go it is still heard through what hid
    /// it.
    static void hide(Occlusion& occlusion, const Occlusion& now, float seconds) noexcept {
        const float kStep = std::max(seconds, 0.0F) / kHidingSeconds;
        const auto kToward = [kStep](float& value, float target) {
            value += std::clamp(target - value, -kStep, kStep);
        };
        if (occlusion.hidden == 0) {
            occlusion.transmission = now.transmission;
        } else if (now.hidden > 0) {
            for (std::size_t band = 0; band < now.transmission.size(); ++band) {
                kToward(occlusion.transmission.at(band), now.transmission.at(band));
            }
        }
        kToward(occlusion.hidden, now.hidden);
        if (occlusion.hidden == 0) {
            occlusion.transmission = Occlusion{}.transmission;
        }
    }

    /// Steps the spatializer for where the listener and every source are
    /// now, `seconds` after it was last, and moves what hides each toward what
    /// it finds; `begun`, which starts now, takes it at once. With no listener
    /// or no scene every path is clear.
    void occlude(float seconds, const Live* begun) {
        const auto kTake = [seconds, begun](Live& live, const Occlusion& now) {
            if (&live == begun) {
                live.occlusion = now;
            } else {
                hide(live.occlusion, now, seconds);
            }
        };
        bool any = false;
        for (Live& live : instances) {
            if (live.used && live.source.index1 != 0) {
                any = true;
                if (live.at) {
                    // Refused only for a place not finite, which keeps the last.
                    const maudPose kPose = poseAt(*live.at);
                    static_cast<void>(maudSource_SetPose(spatializer, live.source, &kPose));
                }
            }
        }
        if (!any) {
            return;
        }
        if (!listener || scene == nullptr) {
            for (Live& live : instances) {
                if (live.used && live.source.index1 != 0) {
                    kTake(live, Occlusion{});
                }
            }
            return;
        }
        const maudPose kListener = poseAt(listener->position);
        if (maudSpatializer_SimulateDirect(spatializer, &kListener) != maud_success) {
            return;
        }
        static_cast<void>(maudSpatializer_LatchResults(spatializer));
        for (Live& live : instances) {
            maudDirectResult result{};
            if (live.used && live.source.index1 != 0 &&
                maudSource_GetDirectResult(spatializer, live.source, &result) == maud_success) {
                kTake(live,
                      Occlusion{
                          .hidden = result.occlusion,
                          .transmission = {result.transmission[0], result.transmission[1], result.transmission[2]}});
            }
        }
    }

    [[nodiscard]] Live* liveOf(Instance instance) noexcept {
        if (instance.slot >= instances.size()) {
            return nullptr;
        }
        Live& live = instances[instance.slot];
        return live.used && live.generation == instance.generation ? &live : nullptr;
    }

    std::size_t pickVariant(std::size_t sound) {
        const SoundDeclaration& declaration = sounds[sound].declaration;
        const std::size_t kCount = declaration.variants.size();
        std::size_t picked = 0;
        if (declaration.selection == Selection::Sequential) {
            picked = nextVariant[sound];
            nextVariant[sound] = (picked + 1) % kCount;
        } else {
            const bool kAvoid = declaration.selection == Selection::RandomNoImmediateRepeat && kCount > 1 &&
                                lastVariant[sound].has_value();
            std::uint64_t total = 0;
            for (std::size_t index = 0; index < kCount; ++index) {
                total += kAvoid && index == *lastVariant[sound] ? 0 : declaration.variants[index].weight;
            }
            std::uint64_t draw = random.nextU64() % total;
            for (std::size_t index = 0; index < kCount; ++index) {
                const std::uint64_t kWeight =
                    kAvoid && index == *lastVariant[sound] ? 0 : declaration.variants[index].weight;
                if (draw < kWeight) {
                    picked = index;
                    break;
                }
                draw -= kWeight;
            }
        }
        lastVariant[sound] = picked;
        return picked;
    }

    /// A clip's length in frames and its rate, or why it cannot be one of
    /// the declaration's variants.
    static result::Result<std::pair<std::uint64_t, std::uint32_t>> lengthOf(const SoundDeclaration& declaration,
                                                                            const Clip* clip) {
        const double kLength =
            clip == nullptr || clip->rate == 0 ? 0 : static_cast<double>(clip->frames()) / clip->rate;
        if (kLength == 0 || (declaration.loopEnd && *declaration.loopEnd > kLength)) {
            return refuse(result::ErrorClass::InvalidArgument,
                          AudioError::BadPlay,
                          "a loop ends past a variant's end, or a variant is empty");
        }
        return std::pair<std::uint64_t, std::uint32_t>{clip->frames(), clip->rate};
    }

    /// Takes the values an instance's first parameters are given.
    void give(Live& live, const GivenParameters& given) const noexcept {
        const SoundDeclaration& declaration = sounds[live.sound].declaration;
        live.drivenGain = driven(declaration, Driven::Gain, given);
        live.drivenPitch = driven(declaration, Driven::Pitch, given);
    }

    float draw(float minimum, float maximum) noexcept {
        return minimum + ((maximum - minimum) * random.nextFloat());
    }

    /// Distance gain and pan of a spatial instance now; none for a flat one.
    [[nodiscard]] std::pair<float, float> placement(const Live& live) const noexcept {
        const std::optional<Attenuation>& attenuation = sounds[live.sound].declaration.attenuation;
        if (!attenuation) {
            return {1.0F, 0.0F};
        }
        if (!listener || !live.at) {
            return {attenuation->noListener == NoListener::FlatFallback ? 1.0F : 0.0F, 0.0F};
        }
        const Position kAt = *live.at;
        const Position kFrom = listener->position;
        const float kDistance = distanceBetween(kFrom, kAt);
        const float kRight = listener->right.x * (kAt.x - kFrom.x) + listener->right.y * (kAt.y - kFrom.y) +
                             listener->right.z * (kAt.z - kFrom.z);
        const float kPan = kDistance > 0 ? std::clamp(kRight / kDistance, -1.0F, 1.0F) : 0.0F;
        float gain = attenuate(*attenuation, kDistance);
        // Its cone, by how far off where it faces the listener is.
        if (attenuation->cone && live.facing && kDistance > 0) {
            const Position kFacing = *live.facing;
            const float kLength =
                std::sqrt((kFacing.x * kFacing.x) + (kFacing.y * kFacing.y) + (kFacing.z * kFacing.z));
            if (kLength > 0) {
                const float kCosine = ((kFacing.x * (kFrom.x - kAt.x)) + (kFacing.y * (kFrom.y - kAt.y)) +
                                       (kFacing.z * (kFrom.z - kAt.z))) /
                                      (kLength * kDistance);
                const float kDegrees =
                    std::acos(std::clamp(kCosine, -1.0F, 1.0F)) * (180.0F / std::numbers::pi_v<float>);
                gain *= coneGain(*attenuation->cone, kDegrees);
            }
        }
        return {gain, kPan};
    }

    /// The pitch Doppler gives a spatial instance now: its and the
    /// listener's speeds toward each other.
    [[nodiscard]] float dopplerOf(const Live& live) const noexcept {
        const std::optional<Attenuation>& attenuation = sounds[live.sound].declaration.attenuation;
        if (!attenuation || !(attenuation->doppler > 0) || !listener || !live.at) {
            return 1;
        }
        const Position kAt = *live.at;
        const Position kFrom = listener->position;
        const float kDistance = distanceBetween(kFrom, kAt);
        if (!(kDistance > 0)) {
            return 1;
        }
        // From the listener toward the source.
        const Position kToward{
            .x = (kAt.x - kFrom.x) / kDistance, .y = (kAt.y - kFrom.y) / kDistance, .z = (kAt.z - kFrom.z) / kDistance};
        const float kListener =
            (listenerVelocity.x * kToward.x) + (listenerVelocity.y * kToward.y) + (listenerVelocity.z * kToward.z);
        const float kSource =
            -((live.velocity.x * kToward.x) + (live.velocity.y * kToward.y) + (live.velocity.z * kToward.z));
        return dopplerPitch(attenuation->doppler, kListener, kSource);
    }

    /// The meters of air a spatial instance's highs fade over now: its
    /// distance by its sound's `air`.
    [[nodiscard]] float airOf(const Live& live) const noexcept {
        const std::optional<Attenuation>& attenuation = sounds[live.sound].declaration.attenuation;
        return attenuation && attenuation->air > 0 ? attenuation->air * distanceOf(live) : 0.0F;
    }

    /// Where a spatial instance is from the listener's head now, in its
    /// frame: to its right, above it, and behind it; none for a flat one or
    /// without a listener.
    [[nodiscard]] std::optional<Place> placeOf(const Live& live) const noexcept {
        if (!sounds[live.sound].declaration.attenuation || !listener || !live.at) {
            return std::nullopt;
        }
        const Position kAt = *live.at;
        const Position kFrom = listener->position;
        const Position kRight = listener->right;
        const Position kForward = listener->forward;
        const Position kUp{.x = (kRight.y * kForward.z) - (kRight.z * kForward.y),
                           .y = (kRight.z * kForward.x) - (kRight.x * kForward.z),
                           .z = (kRight.x * kForward.y) - (kRight.y * kForward.x)};
        const Position kToward{.x = kAt.x - kFrom.x, .y = kAt.y - kFrom.y, .z = kAt.z - kFrom.z};
        const auto kDot = [&kToward](const Position& axis) {
            return (axis.x * kToward.x) + (axis.y * kToward.y) + (axis.z * kToward.z);
        };
        return Place{.x = kDot(kRight), .y = kDot(kUp), .z = -kDot(kForward)};
    }

    [[nodiscard]] float distanceOf(const Live& live) const noexcept {
        return listener && live.at ? distanceBetween(listener->position, *live.at) : 0.0F;
    }

    /// How far a wave's first frame is from nought, on its louder channel.
    [[nodiscard]] static float loudestOf(const Clip& clip) noexcept {
        float loudest = 0;
        for (std::size_t channel = 0; channel < clip.channels; ++channel) {
            loudest = std::max(loudest, std::abs(clip.samples[channel]));
        }
        return loudest;
    }
    [[nodiscard]] static float loudestOf(const Stream& stream) noexcept {
        float loudest = 0;
        for (std::uint32_t channel = 0; channel < stream.channels(); ++channel) {
            loudest = std::max(loudest, std::abs(stream.sample(0, channel)));
        }
        return loudest;
    }

    /// Whether a voice begun at an instance's frame would click: within its wave,
    /// or at the start of a loop cut out of a longer sound, `first` from nought. A
    /// sound that is no loop has the attack its author gave it, and one with a
    /// frame to begin on, as music's stems have, joins what ends there.
    [[nodiscard]] bool wouldClick(const Live& live, float first) const noexcept {
        constexpr float kHeard = 0.001F;
        return live.frame > 0 || (live.on == 0 && sounds[live.sound].declaration.loop && first > kHeard);
    }

    /// Starts a voice for a live instance at its frame; false if none is free.
    bool voice(Live& live, float audible, float pan) {
        const LoadedSound& sound = sounds[live.sound];
        const SoundDeclaration& declaration = sound.declaration;
        PlayParameters parameters{
            .bus = declaration.bus,
            .volume = 20.0F * std::log10(std::max(live.gain * live.level * live.drivenGain * audible, 1e-6F)),
            .pitch = live.pitch * live.drivenPitch * live.doppler,
            .pan = pan,
            .airDistance = airOf(live),
            .occlusion = live.occlusion,
            .place = placeOf(live),
            // One that comes back after its frame begins at once.
            .at = live.frame == 0 || live.on > mixer->clock() ? live.on : 0,
            .keepsTime = live.keepsTime};
        if (declaration.loading == Loading::Stream) {
            // A stream of its own for each play, begun where the instance is
            // and primed with 40 ms so it sounds at once; the streamer keeps
            // it ahead from then on.
            auto stream = Stream::open(sound.cooked[live.variant],
                                       {.bufferFrames = settings.streamBufferFrames,
                                        .loop = declaration.loop,
                                        .startFrame = static_cast<std::uint64_t>(live.frame)});
            if (!stream.has_value()) {
                return false;
            }
            while ((*stream)->available() < kPrimedFrames && !(*stream)->ended()) {
                (*stream)->decodeAhead(1);
            }
            const Stream& kPrimed = **stream;
            parameters.rises = wouldClick(live, kPrimed.available() == 0 ? 0.0F : loudestOf(kPrimed));
            settings.streamer->add(*stream);
            auto playback = mixer->play(std::move(*stream), parameters);
            if (!playback.has_value()) {
                return false;
            }
            live.playback = *playback;
            live.state = InstanceState::Playing;
            return true;
        }
        const Clip& clip = *sound.clips[live.variant];
        parameters.loop = declaration.loop;
        if (declaration.loop && declaration.loopStart) {
            parameters.loopStart = static_cast<std::uint32_t>(*declaration.loopStart * static_cast<float>(clip.rate));
            parameters.loopEnd = static_cast<std::uint32_t>(*declaration.loopEnd * static_cast<float>(clip.rate));
        }
        parameters.startFrame = static_cast<std::uint32_t>(live.frame);
        parameters.rises = wouldClick(live, clip.samples.empty() ? 0.0F : loudestOf(clip));
        auto playback = mixer->play(sound.clips[live.variant], parameters);
        if (!playback.has_value()) {
            return false;
        }
        live.playback = *playback;
        live.state = InstanceState::Playing;
        return true;
    }

    void release(Live& live) noexcept {
        if (live.source.index1 != 0) {
            static_cast<void>(maudDestroySource(spatializer, live.source));
            live.source = maudSourceId{};
        }
        live.used = false;
        live.state = InstanceState::Finished;
        live.playback.reset();
    }

    /// Puts an instance where its sound begins: at the wave's start, or for a loop
    /// that begins anywhere at a place drawn anew.
    void begin(Live& live) noexcept {
        const SoundDeclaration& declaration = sounds[live.sound].declaration;
        live.frame = 0;
        if (declaration.loop && declaration.loopBegin == LoopBegin::Anywhere) {
            const auto [kFrames, kRate] = lengths[live.sound][live.variant];
            const float kFrom = declaration.loopStart.value_or(0) * static_cast<float>(kRate);
            const float kTo =
                declaration.loopEnd ? *declaration.loopEnd * static_cast<float>(kRate) : static_cast<float>(kFrames);
            live.frame = std::min(std::floor(draw(kFrom, kTo)), static_cast<float>(kFrames - 1));
        }
    }

    void virtualize(Live& live) {
        if (live.playback) {
            mixer->stop(*live.playback, 0.05F);
            live.playback.reset();
        }
        if (sounds[live.sound].declaration.virtualization == Virtualization::Restart) {
            begin(live);
        }
        live.state = InstanceState::Virtual;
        ++statistics.virtualized;
    }

    /// Advances an instance's own count of frames; false when a sound that
    /// does not loop has run out.
    bool advance(Live& live, float seconds) noexcept {
        // Nothing of it has played before its frame.
        if (live.on > mixer->clock()) {
            return true;
        }
        return enter(live, seconds);
    }

    /// Moves an instance's own count of frames `seconds` on, a loop's round; false
    /// where a sound that does not loop has run out.
    bool enter(Live& live, double seconds) noexcept {
        const LoadedSound& sound = sounds[live.sound];
        const auto [kFrames, kRate] = lengths[live.sound][live.variant];
        live.frame += seconds * kRate * live.pitch * live.drivenPitch;
        const auto kLength = static_cast<double>(kFrames);
        if (!sound.declaration.loop) {
            return live.frame < kLength;
        }
        const double kPerSecond = kRate;
        const double kStart = sound.declaration.loopStart ? *sound.declaration.loopStart * kPerSecond : 0.0;
        const double kEnd = sound.declaration.loopEnd ? *sound.declaration.loopEnd * kPerSecond : kLength;
        if (live.frame >= kEnd) {
            live.frame = kStart + std::fmod(live.frame - kStart, kEnd - kStart);
        }
        return true;
    }

    /// Makes room in a full concurrency set for a new play, by the set's
    /// rule; false when the newcomer is the one that yields.
    bool makeRoom(std::size_t set, std::size_t sound, std::optional<Position> at, const GivenParameters& given) {
        const ConcurrencySet& rule = layout.concurrency[set];
        std::vector<Live*> members;
        for (Live& live : instances) {
            if (live.used && live.state != InstanceState::Stopping &&
                sounds[live.sound].declaration.concurrency == set) {
                members.push_back(&live);
            }
        }
        if (members.size() < rule.maximumInstances) {
            return true;
        }
        // Who yields: a weight a member and the newcomer each have, the
        // largest yielding, and the oldest among equals (the newcomer is the
        // newest, so it yields only when strictly the largest).
        Live newcomer{.sound = sound, .at = at, .started = serial + 1};
        newcomer.audible = placement(newcomer).first;
        give(newcomer, given);
        const auto kWeight = [this, &rule](const Live& live) -> double {
            switch (rule.resolution) {
            case Resolution::StopFarthestThenOldest:
                return distanceOf(live);
            case Resolution::StopQuietest:
                return -double{live.audible} * live.drivenGain;
            case Resolution::StopLowestPriorityThenOldest:
                return -static_cast<double>(sounds[live.sound].declaration.priority);
            case Resolution::StopOldest:
            case Resolution::PreventNew:
                return 0;
            }
            return 0;
        };
        if (rule.resolution == Resolution::PreventNew) {
            return false;
        }
        Live* yielding = nullptr;
        for (Live* member : members) {
            if (yielding == nullptr || kWeight(*member) > kWeight(*yielding) ||
                (kWeight(*member) == kWeight(*yielding) && member->started < yielding->started)) {
                yielding = member;
            }
        }
        if (kWeight(newcomer) > kWeight(*yielding)) {
            return false;
        }
        if (yielding->playback) {
            mixer->stop(*yielding->playback);
        }
        release(*yielding);
        ++statistics.evicted;
        return true;
    }
};

Sounds::Sounds(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

Sounds::~Sounds() = default;

result::Result<std::unique_ptr<Sounds>>
Sounds::create(Mixer& mixer, const Layout& layout, const SoundsSettings& settings) {
    if (settings.maximumInstances == 0) {
        return refuse(result::ErrorClass::InvalidArgument, AudioError::BadSettings, "room for no instances");
    }
    auto state = std::make_unique<State>();
    state->mixer = &mixer;
    state->layout = layout;
    state->settings = settings;
    state->random = world::deriveStream(world::RootSeed{settings.seed}, "rawframe.audio", "sounds");
    state->instances.resize(settings.maximumInstances);
    if (!state->makeSpatializer()) {
        return refuse(result::ErrorClass::ResourceExhausted,
                      AudioError::NoVoice,
                      "the spatializer for occlusion could not be made");
    }
    return std::unique_ptr<Sounds>{new Sounds{std::move(state)}};
}

result::Result<std::size_t> Sounds::add(LoadedSound sound) {
    const SoundDeclaration& declaration = sound.declaration;
    const bool kStreamed = declaration.loading == Loading::Stream;
    const std::size_t kHeld = kStreamed ? sound.cooked.size() : sound.clips.size();
    if (kHeld != declaration.variants.size() || (kStreamed ? !sound.clips.empty() : !sound.cooked.empty()) ||
        declaration.bus >= state_->layout.buses.size()) {
        return refuse(result::ErrorClass::InvalidArgument,
                      AudioError::BadPlay,
                      "a sound needs a clip a variant, or cooked Opus a variant if it streams");
    }
    if (kStreamed && state_->settings.streamer == nullptr) {
        return refuse(result::ErrorClass::FailedPrecondition, AudioError::BadPlay, "a streamed sound needs a streamer");
    }
    const bool kOnDemand = declaration.loading == Loading::OnDemand;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> lengths;
    bool complete = true;
    for (std::size_t variant = 0; variant < kHeld; ++variant) {
        if (kStreamed) {
            auto stream = Stream::open(sound.cooked[variant]);
            if (!stream.has_value()) {
                return std::unexpected<result::Error>{std::move(stream).error()};
            }
            lengths.emplace_back((*stream)->frames(), (*stream)->rate());
            continue;
        }
        if (kOnDemand && sound.clips[variant] == nullptr) {
            lengths.emplace_back(0, 0);
            complete = false;
            continue;
        }
        RAWFRAME_TRY_ASSIGN(auto length, State::lengthOf(declaration, sound.clips[variant].get()));
        lengths.push_back(length);
    }
    state_->sounds.push_back(std::move(sound));
    state_->lengths.push_back(std::move(lengths));
    state_->nextVariant.push_back(0);
    state_->lastVariant.emplace_back();
    state_->complete.push_back(complete);
    state_->asked.push_back(false);
    state_->idle.push_back(0);
    return state_->sounds.size() - 1;
}

result::Status Sounds::supply(std::size_t sound, std::size_t variant, std::shared_ptr<const Clip> clip) {
    State& state = *state_;
    if (sound >= state.sounds.size() || state.sounds[sound].declaration.loading == Loading::Stream ||
        variant >= state.sounds[sound].clips.size()) {
        return refuse(result::ErrorClass::InvalidArgument,
                      AudioError::BadPlay,
                      "only a preloaded or on-demand sound's own variants are supplied a clip");
    }
    LoadedSound& loaded = state.sounds[sound];
    RAWFRAME_TRY_ASSIGN(state.lengths[sound][variant], State::lengthOf(loaded.declaration, clip.get()));
    loaded.clips[variant] = std::move(clip);
    state.complete[sound] = std::ranges::none_of(loaded.clips, [](const auto& each) {
        return each == nullptr;
    });
    return {};
}

result::Status
Sounds::supplyCooked(std::size_t sound, std::size_t variant, std::shared_ptr<const std::vector<std::byte>> cooked) {
    State& state = *state_;
    if (sound >= state.sounds.size() || state.sounds[sound].declaration.loading != Loading::Stream ||
        variant >= state.sounds[sound].cooked.size()) {
        return refuse(result::ErrorClass::InvalidArgument,
                      AudioError::BadPlay,
                      "only a streamed sound's own variants are supplied cooked bytes");
    }
    auto stream = Stream::open(cooked);
    if (!stream.has_value()) {
        return std::unexpected<result::Error>{std::move(stream).error()};
    }
    state.lengths[sound][variant] = {(*stream)->frames(), (*stream)->rate()};
    state.sounds[sound].cooked[variant] = std::move(cooked);
    return {};
}

std::vector<std::size_t> Sounds::takeWanted() {
    return std::exchange(state_->wanted, {});
}

std::vector<std::size_t> Sounds::takeIdle() {
    return std::exchange(state_->idled, {});
}

result::Result<Instance> Sounds::play(std::size_t sound,
                                      std::optional<Position> at,
                                      std::optional<Position> facing,
                                      const GivenParameters& given,
                                      const Begin& begin) {
    State& state = *state_;
    if (sound >= state.sounds.size()) {
        return refuse(result::ErrorClass::NotFound, AudioError::BadPlay, "no such sound");
    }
    const SoundDeclaration& declaration = state.sounds[sound].declaration;
    if (!state.complete[sound]) {
        if (!state.asked[sound]) {
            state.asked[sound] = true;
            state.wanted.push_back(sound);
        }
        ++state.statistics.notLoaded;
        return refuse(result::ErrorClass::Unavailable,
                      AudioError::NotLoaded,
                      "the on-demand sound's variants are not all in yet");
    }
    if (declaration.concurrency && !state.makeRoom(*declaration.concurrency, sound, at, given)) {
        ++state.statistics.refusedByConcurrency;
        return refuse(result::ErrorClass::ResourceExhausted,
                      AudioError::Concurrency,
                      "the sound's concurrency set is full and it yields");
    }
    const auto kFree = std::ranges::find(state.instances, false, &Live::used);
    if (kFree == state.instances.end()) {
        return refuse(result::ErrorClass::ResourceExhausted, AudioError::NoVoice, "every instance slot is in use");
    }
    Live& live = *kFree;
    live = Live{.generation = live.generation + 1,
                .used = true,
                .state = InstanceState::Playing,
                .sound = sound,
                .variant = state.pickVariant(sound),
                .at = at,
                .facing = facing,
                .lastAt = at,
                .gain = gainOf(state.draw(declaration.volumeMinimum, declaration.volumeMaximum)),
                .pitch = state.draw(declaration.pitchMinimum, declaration.pitchMaximum),
                .started = ++state.serial,
                .on = begin.on,
                .keepsTime = begin.keepsTime};
    state.begin(live);
    if (begin.into > 0 && !state.enter(live, begin.into)) {
        state.release(live);
        return refuse(result::ErrorClass::OutOfRange, AudioError::BadPlay, "the play begins past its sound's end");
    }
    state.give(live, given);
    state.idle[sound] = 0;
    state.addSource(live);
    if (live.source.index1 != 0) {
        state.occlude(0, &live);
    }
    const auto [kAudible, kPan] = state.placement(live);
    live.audible = kAudible;
    const bool kInRange = !declaration.attenuation || kAudible > 0;
    if (!kInRange || !state.voice(live, kAudible, kPan)) {
        if (declaration.virtualization == Virtualization::Disabled) {
            state.release(live);
            return refuse(result::ErrorClass::ResourceExhausted,
                          AudioError::NoVoice,
                          kInRange ? "no voice is free and the sound may not go virtual"
                                   : "the sound is out of range and may not go virtual");
        }
        state.virtualize(live);
    }
    return Instance{.slot = static_cast<std::uint32_t>(kFree - state.instances.begin()), .generation = live.generation};
}

void Sounds::stop(Instance instance, float fade, std::uint64_t on) {
    State& state = *state_;
    Live* live = state.liveOf(instance);
    if (live == nullptr) {
        return;
    }
    if (live->playback) {
        state.mixer->stop(*live->playback, fade, on);
        live->state = InstanceState::Stopping;
    } else {
        state.release(*live);
    }
}

bool Sounds::roundAfter(Instance instance, double seconds) const noexcept {
    const Live* live = state_->liveOf(instance);
    if (live == nullptr) {
        return false;
    }
    const SoundDeclaration& declaration = state_->sounds[live->sound].declaration;
    if (!declaration.loop || declaration.loopStart || declaration.variants.size() != 1 ||
        declaration.volumeMinimum != declaration.volumeMaximum) {
        return false;
    }
    const auto [kFrames, kRate] = state_->lengths[live->sound][live->variant];
    const double kPlayed = seconds * kRate * live->pitch * live->drivenPitch;
    return std::abs(std::remainder(kPlayed, static_cast<double>(kFrames))) <= 1;
}

void Sounds::setLevel(Instance instance, float decibels) {
    State& state = *state_;
    Live* live = state.liveOf(instance);
    if (live == nullptr || std::isnan(decibels)) {
        return;
    }
    live->level = decibels <= -80 ? 0.0F : gainOf(std::min(decibels, 24.0F));
    // One that stops too: it sounds on until its stop's frame, and as it fades.
    if (live->playback) {
        state.mixer->setVolume(
            *live->playback,
            20.0F * std::log10(std::max(live->gain * live->level * live->drivenGain * live->audible, 1e-6F)));
    }
}

void Sounds::move(Instance instance, Position at, std::optional<Position> facing, const Position& shifted) {
    if (Live* live = state_->liveOf(instance)) {
        live->at = at;
        if (live->lastAt) {
            live->lastAt = movedBy(*live->lastAt, shifted);
        }
        if (facing) {
            live->facing = facing;
        }
    }
}

void Sounds::give(Instance instance, const GivenParameters& given) {
    if (Live* live = state_->liveOf(instance)) {
        state_->give(*live, given);
    }
}

void Sounds::setListener(std::optional<Listener> listener) {
    state_->listener = listener;
}

void Sounds::setScene(std::shared_ptr<const AcousticScene> scene) {
    State& state = *state_;
    std::vector<maudAcousticMaterial> materials;
    if (scene != nullptr) {
        for (const AcousticMaterial& material : scene->materials()) {
            materials.push_back(maudAcousticMaterial{
                .transmission = {material.transmission[0], material.transmission[1], material.transmission[2]}});
        }
    }
    // Refused for none of these: a scene's materials are checked and within
    // the capacity.
    static_cast<void>(maudSpatializer_SetMaterials(
        state.spatializer, materials.data(), static_cast<std::uint32_t>(materials.size())));
    state.rays.scene = scene != nullptr ? scene->state_->scene : nullptr;
    state.scene = std::move(scene);
}

void Sounds::update(float seconds) {
    State& state = *state_;
    // Velocities since the last update, for Doppler: none over no time.
    // A move faster than ten times sound between two updates is a teleport,
    // not a velocity: it would bend the pitch for one update. A supersonic
    // mover below that keeps its Doppler, held at the clamp.
    const auto kVelocity = [seconds](std::optional<Position>& last, const std::optional<Position>& now) {
        Position made;
        if (last && now && seconds > 0) {
            made = Position{.x = (now->x - last->x) / seconds,
                            .y = (now->y - last->y) / seconds,
                            .z = (now->z - last->z) / seconds};
            const float kSpeed = std::sqrt((made.x * made.x) + (made.y * made.y) + (made.z * made.z));
            if (!(kSpeed <= kTeleportSpeed)) {
                made = Position{};
            }
        }
        last = now;
        return made;
    };
    if (state.lastListener && state.listener) {
        state.lastListener = movedBy(*state.lastListener, state.listener->shifted);
        state.listener->shifted = {};
    }
    state.listenerVelocity =
        kVelocity(state.lastListener, state.listener ? std::optional{state.listener->position} : std::nullopt);
    for (Live& live : state.instances) {
        if (live.used) {
            live.velocity = kVelocity(live.lastAt, live.at);
            live.doppler = state.dopplerOf(live);
        }
    }
    state.occlude(seconds, nullptr);
    state.mixer->collect();
    if (state.settings.streamer != nullptr) {
        state.settings.streamer->update();
    }
    for (Live& live : state.instances) {
        if (!live.used) {
            continue;
        }
        const SoundDeclaration& declaration = state.sounds[live.sound].declaration;
        const bool kRunning = state.advance(live, seconds);
        if (live.playback && state.mixer->state(*live.playback) == PlaybackState::Finished) {
            state.release(live);
            continue;
        }
        if (live.state == InstanceState::Stopping) {
            continue;
        }
        if (live.state == InstanceState::Virtual && !kRunning) {
            state.release(live);
            continue;
        }
        const auto [kAudible, kPan] = state.placement(live);
        live.audible = kAudible;
        const bool kInRange = !declaration.attenuation || kAudible > 0;
        if (live.state == InstanceState::Playing && !kInRange) {
            if (declaration.virtualization == Virtualization::Disabled) {
                state.mixer->stop(*live.playback);
                live.state = InstanceState::Stopping;
                ++state.statistics.culled;
            } else {
                state.virtualize(live);
            }
        } else if (live.state == InstanceState::Playing && live.playback) {
            state.mixer->setVolume(
                *live.playback,
                20.0F * std::log10(std::max(live.gain * live.level * live.drivenGain * kAudible, 1e-6F)));
            state.mixer->setPan(*live.playback, kPan);
            if ((declaration.attenuation && declaration.attenuation->doppler > 0) || !declaration.drives.empty()) {
                state.mixer->setPitch(*live.playback, live.pitch * live.drivenPitch * live.doppler);
            }
            if (declaration.attenuation && declaration.attenuation->air > 0) {
                state.mixer->setAirDistance(*live.playback, state.airOf(live));
            }
            if (live.source.index1 != 0) {
                state.mixer->setOcclusion(*live.playback, live.occlusion);
            }
            if (state.mixer->binaural()) {
                if (const std::optional<Place> kPlace = state.placeOf(live)) {
                    state.mixer->setPlace(*live.playback, *kPlace);
                }
            }
        } else if (live.state == InstanceState::Virtual && kInRange && state.voice(live, kAudible, kPan)) {
            ++state.statistics.revived;
        }
    }
    // An on-demand sound nothing has played for long enough is let go: an
    // instance still living, virtual or stopping, keeps it.
    for (std::size_t sound = 0; sound < state.sounds.size(); ++sound) {
        state.idle[sound] += seconds;
    }
    for (const Live& live : state.instances) {
        if (live.used) {
            state.idle[live.sound] = 0;
        }
    }
    for (std::size_t sound = 0; sound < state.sounds.size(); ++sound) {
        LoadedSound& loaded = state.sounds[sound];
        if (loaded.declaration.loading != Loading::OnDemand || !state.complete[sound] ||
            state.idle[sound] < state.settings.onDemandIdleSeconds) {
            continue;
        }
        std::ranges::fill(loaded.clips, nullptr);
        std::ranges::fill(state.lengths[sound], std::pair<std::uint64_t, std::uint32_t>{0, 0});
        state.complete[sound] = false;
        state.asked[sound] = false;
        state.idled.push_back(sound);
        ++state.statistics.idled;
    }
}

std::optional<Heard> Sounds::heardAs(Instance instance) const noexcept {
    const State& state = *state_;
    if (instance.slot >= state.instances.size() || state.instances[instance.slot].generation != instance.generation ||
        !state.instances[instance.slot].used) {
        return std::nullopt;
    }
    const Live& kLive = state.instances[instance.slot];
    const auto [kGain, kPan] = state.placement(kLive);
    return Heard{.gain = kGain * kLive.drivenGain,
                 .pan = kPan,
                 .pitch = kLive.doppler * kLive.drivenPitch,
                 .airDistance = state.airOf(kLive),
                 .occlusion = kLive.occlusion};
}

InstanceState Sounds::state(Instance instance) const noexcept {
    const State& state = *state_;
    if (instance.slot >= state.instances.size() || state.instances[instance.slot].generation != instance.generation ||
        !state.instances[instance.slot].used) {
        return InstanceState::Finished;
    }
    return state.instances[instance.slot].state;
}

const SoundDeclaration* Sounds::declaration(std::size_t sound) const noexcept {
    return sound < state_->sounds.size() ? &state_->sounds[sound].declaration : nullptr;
}

const SoundsStatistics& Sounds::statistics() const noexcept {
    return state_->statistics;
}

} // namespace rawframe::audio
