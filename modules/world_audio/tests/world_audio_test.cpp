// A World heard: an emitter's continuous sound follows its pose and its
// playing flag, its cue plays one-shots counted from when it was first
// seen, despawn policies do what they name, two active listeners hear
// nothing, a game's audio loads from its files against its program, and its
// sounds are read from cooked content by resource identity, on-demand ones
// when first wanted and released when idle, and new revisions replace old
// ones when content reloads. A headset's head moves and turns a 3D
// listener in its pose. The static bodies a client predicts among are the
// walls a sound asking for occlusion is heard through, each of the
// material its surface names. A zone brings its snapshot in while the
// listener is in it, the highest priority's where zones lie in one another.

#include "rawframe/assets/errors.h"
#include "rawframe/audio/decode.h"
#include "rawframe/audio/errors.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/audio/stream.h"
#include "rawframe/physics2d/components.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/physics3d/physics.h"
#include "rawframe/test/files.h"
#include "rawframe/test/test.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world_audio/attendance.h"
#include "rawframe/world_audio/background.h"
#include "rawframe/world_audio/errors.h"
#include "rawframe/world_audio/headphones.h"
#include "rawframe/world_audio/sound_loader.h"
#include "rawframe/world_audio/world_audio.h"
#include "rawframe/world_kest/client_statics.h"
#include "rawframe/world_kest/game_files.h"
#include "rawframe/world_kest/shown_riders.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#if RAWFRAME_THREADS
#include <thread>
#endif

using namespace rawframe;
using namespace rawframe::world_audio;

namespace {

constexpr auto kEmitterId = schema::ComponentTypeId::fromText("3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53");
constexpr auto kListenerId = schema::ComponentTypeId::fromText("9e4b7c21-6d0a-4f38-b5e2-7a1c3d9f8b06");
/// A second emitter component, as a client's present systems set.
constexpr auto kOwnEmitterId = schema::ComponentTypeId::fromText("5b0e2d7c-1a93-4c68-8f2e-6d4a9b1c3e70");
constexpr auto kSurfaceId = schema::ComponentTypeId::fromText("7d2c9e41-3b6a-4f08-a5d1-8e0f2c4b6a93");
constexpr auto kZoneId = schema::ComponentTypeId::fromText("2f6b8d13-7c4e-4a91-b0d5-3e9a1c7f5b24");
constexpr auto kParametersId = schema::ComponentTypeId::fromText("6a1d4f82-0c5e-4b37-9e28-f3b7c6d05a14");
/// A second parameters component, as a game with values for several kinds has.
constexpr auto kOwnParametersId = schema::ComponentTypeId::fromText("c4e81b36-9f27-4d50-86ab-2b7d3f0e9c15");
/// The game's own, as a control of the mixer reads it.
constexpr auto kTrainId = schema::ComponentTypeId::fromText("51a3c0de-4444-4a2b-8c3d-4e5f60718293");
struct Train {
    std::int32_t coaches = 0;
    double speed = 0;
};
constexpr std::uint64_t kHum = 0xa1;
constexpr std::uint64_t kClick = 0xa2;
constexpr base::Bits128 kClickClip{.high = 0, .low = 0xc1};

std::shared_ptr<const schema::SchemaRegistry> registry() {
    schema::RegistryBuilder builder;
    builder.add(schema::ComponentDescriptor{.id = kEmitterId,
                                            .name = "test.emitter",
                                            .size = sizeof(Emitter),
                                            .alignment = alignof(Emitter),
                                            .plainData = true});
    builder.add(schema::ComponentDescriptor{.id = kOwnEmitterId,
                                            .name = "test.own_emitter",
                                            .size = sizeof(Emitter),
                                            .alignment = alignof(Emitter),
                                            .plainData = true});
    builder.add(schema::ComponentDescriptor{.id = kListenerId,
                                            .name = "test.listener",
                                            .size = sizeof(Listener),
                                            .alignment = alignof(Listener),
                                            .plainData = true});
    builder.add(schema::ComponentDescriptor{.id = kSurfaceId,
                                            .name = "test.surface",
                                            .size = sizeof(Surface),
                                            .alignment = alignof(Surface),
                                            .plainData = true});
    builder.add(schema::ComponentDescriptor{
        .id = kZoneId, .name = "test.zone", .size = sizeof(Zone), .alignment = alignof(Zone), .plainData = true});
    builder.add(schema::ComponentDescriptor{.id = kParametersId,
                                            .name = "test.parameters",
                                            .size = sizeof(Parameters),
                                            .alignment = alignof(Parameters),
                                            .plainData = true});
    builder.add(schema::ComponentDescriptor{.id = kOwnParametersId,
                                            .name = "test.own_parameters",
                                            .size = sizeof(Parameters),
                                            .alignment = alignof(Parameters),
                                            .plainData = true});
    builder.add(schema::ComponentDescriptor{
        .id = kTrainId, .name = "test.train", .size = sizeof(Train), .alignment = alignof(Train), .plainData = true});
    builder.add<physics2d::Attach2D>();
    builder.add<physics2d::Pose2D>();
    builder.add<physics3d::Pose3D>();
    builder.add<world::Jumps>();
    return *builder.freeze();
}

audio::Layout layout() {
    audio::Layout made;
    made.buses.push_back(audio::Bus{.id = 1, .name = "master", .role = audio::Role::Master, .parent = 0});
    return made;
}

audio::LoadedSound constant(float value, bool loop) {
    auto clip = std::make_shared<audio::Clip>();
    clip->samples.assign(4800, value);
    audio::LoadedSound sound{.declaration = {}, .clips = {clip}};
    sound.declaration.variants.push_back(audio::Variant{.resource = base::Bits128{.high = 0, .low = 1}});
    sound.declaration.loop = loop;
    sound.declaration.attenuation =
        audio::Attenuation{.minimumDistance = 1, .maximumDistance = 21, .falloff = audio::Falloff::Linear};
    return sound;
}

struct Rig {
    std::shared_ptr<const schema::SchemaRegistry> schema = registry();
    world::World world{schema};
    std::unique_ptr<audio::Mixer> mixer = *audio::Mixer::create(layout(), {});
    std::unique_ptr<audio::Sounds> sounds = *audio::Sounds::create(*mixer, layout(), {});
    std::unique_ptr<WorldAudio> heard;

    Rig() {
        audio::LoadedSound hum = constant(0.5F, true);
        hum.declaration.parameters = {{.name = "rain", .value = 0}, {.name = "speed", .value = 10}};
        hum.declaration.drives = {{.parameter = 1, .curve = {{.value = 0, .result = 0}, {.value = 10, .result = 1}}}};
        const std::size_t kHumIndex = *sounds->add(std::move(hum));
        const std::size_t kClickIndex = *sounds->add(constant(0.1F, false));
        heard = *WorldAudio::create(*schema,
                                    *sounds,
                                    {.emitters = {kEmitterId, kOwnEmitterId},
                                     .listener = kListenerId,
                                     .sounds = {{kHum, kHumIndex}, {kClick, kClickIndex}},
                                     .parameters = {kParametersId, kOwnParametersId}});
    }

    world::EntityHandle spawn(std::optional<Emitter> emitter, std::optional<Listener> listener, double x) {
        const world::EntityHandle kEntity = *world.create();
        if (emitter) {
            RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kEmitterId), &*emitter).has_value());
        }
        if (listener) {
            RAWFRAME_EXPECT(world.insertErased(kEntity, *schema->find(kListenerId), &*listener).has_value());
        }
        RAWFRAME_EXPECT(
            world.insert(kEntity, *schema->key<physics2d::Pose2D>(), physics2d::Pose2D{.x = x}).has_value());
        return kEntity;
    }

    Emitter& emitterOf(world::EntityHandle entity) {
        return *static_cast<Emitter*>(world.writeErased(entity, *schema->find(kEmitterId)));
    }

    /// One frame: the World heard, then 10 ms rendered; the last sample.
    std::pair<float, float> frame(const std::optional<HeadPose>& head = std::nullopt) {
        heard->update(world, 0.01F, 0.01, head);
        std::vector<float> out(960);
        mixer->render(out);
        return {out[958], out[959]};
    }
};

bool near(float value, float expected) {
    return std::abs(value - expected) < 1e-4F;
}

} // namespace

RAWFRAME_TEST(AnEmitterSoundsFromItsPose) {
    Rig rig;
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    const auto kHummer = rig.spawn(Emitter{.sound = kHum, .playing = true}, std::nullopt, 11);
    // Ten meters right, halfway down the falloff: a quarter, on the right.
    static_cast<void>(rig.frame());
    auto [left, right] = rig.frame();
    RAWFRAME_EXPECT(near(right, 0.25F) && near(left, 0));
    // It moves to the left, a meter off: full, on the left.
    rig.world.get(kHummer, *rig.schema->key<physics2d::Pose2D>())->x = -1;
    static_cast<void>(rig.frame());
    std::tie(left, right) = rig.frame();
    RAWFRAME_EXPECT(near(left, 0.5F) && near(right, 0));
    // It follows the parameter its entity gives, in whichever component for
    // that, and what the sound says where the entity gives none. Of two
    // components the first named counts.
    Parameters own{.given = 2, .values = {9, 2, 0, 0}};
    RAWFRAME_EXPECT(rig.world.insertErased(kHummer, *rig.schema->find(kOwnParametersId), &own).has_value());
    static_cast<void>(rig.frame());
    std::tie(left, right) = rig.frame();
    RAWFRAME_EXPECT(near(left, 0.1F));
    for (const std::uint32_t kGiven : {2U, 1U}) {
        Parameters said{.given = kGiven, .values = {9, 5, 0, 0}};
        RAWFRAME_EXPECT(rig.world.insertErased(kHummer, *rig.schema->find(kParametersId), &said).has_value());
        static_cast<void>(rig.frame());
        std::tie(left, right) = rig.frame();
        RAWFRAME_EXPECT(near(left, kGiven == 2 ? 0.25F : 0.5F));
    }
    // Not playing: it stops.
    rig.emitterOf(kHummer).playing = false;
    for (int frame = 0; frame < 8; ++frame) {
        std::tie(left, right) = rig.frame();
    }
    RAWFRAME_EXPECT(left == 0 && right == 0);
}

RAWFRAME_TEST(AHeadsetsHeadTurnsAndMovesTheListener) {
    Rig rig;
    // A listener of a 3D pose at the origin, unturned; a hum ten meters to
    // its right: a quarter, on the right.
    const auto kListener = *rig.world.create();
    Listener active{.active = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kListener, *rig.schema->find(kListenerId), &active).has_value());
    RAWFRAME_EXPECT(
        rig.world.insert(kListener, *rig.schema->key<physics3d::Pose3D>(), physics3d::Pose3D{.qw = 1}).has_value());
    const auto kHummer = *rig.world.create();
    Emitter humming{.sound = kHum, .playing = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kHummer, *rig.schema->find(kEmitterId), &humming).has_value());
    RAWFRAME_EXPECT(
        rig.world.insert(kHummer, *rig.schema->key<physics3d::Pose3D>(), physics3d::Pose3D{.x = 11, .qw = 1})
            .has_value());
    static_cast<void>(rig.frame());
    auto [left, right] = rig.frame();
    RAWFRAME_EXPECT(near(right, 0.25F) && near(left, 0));
    // The head turned half round: it is on the left.
    const HeadPose kTurned{.orientation = {0, 1, 0, 0}};
    static_cast<void>(rig.frame(kTurned));
    std::tie(left, right) = rig.frame(kTurned);
    RAWFRAME_EXPECT(near(left, 0.25F) && near(right, 0));
    // Unturned, a meter to the right in its play space: ten meters off, so
    // 0.55 of the hum.
    const HeadPose kMoved{.position = {1, 0, 0}};
    static_cast<void>(rig.frame(kMoved));
    std::tie(left, right) = rig.frame(kMoved);
    RAWFRAME_EXPECT(near(right, 0.275F) && near(left, 0));
}

namespace {

/// A level's static geometry as a predictor lends it: one wall, at the
/// revision the test sets.
class Walls final : public physics3d::StaticGeometrySource {
public:
    physics3d::StaticGeometry geometry;
    std::uint64_t revision = 1;

    [[nodiscard]] std::uint64_t staticRevision() const noexcept override {
        return revision;
    }
    void staticGeometry(physics3d::StaticGeometry& into) const override {
        into = geometry;
    }
    [[nodiscard]] float
    clearOf(const std::array<double, 3>&, float, const std::array<float, 3>&, std::uint64_t) const noexcept override {
        return 1;
    }
};

} // namespace

RAWFRAME_TEST(AClientHearsThroughTheWallsOfItsStaticBodies) {
    // A hum asking for occlusion, eleven meters ahead of a 3D listener: a
    // quarter, half on each side.
    const auto kSchema = registry();
    world::World world{kSchema};
    auto mixer = *audio::Mixer::create(layout(), {});
    auto sounds = *audio::Sounds::create(*mixer, layout(), {});
    audio::LoadedSound hum = constant(0.5F, true);
    hum.declaration.attenuation->occlusion = audio::OcclusionMethod::Ray;
    const std::size_t kHumIndex = *sounds->add(std::move(hum));
    constexpr std::uint64_t kConcrete = 0xc0;
    auto heard = *WorldAudio::create(
        *kSchema,
        *sounds,
        {.emitters = {kEmitterId},
         .listener = kListenerId,
         .sounds = {{kHum, kHumIndex}},
         .surface = kSurfaceId,
         .materials = {audio::DeclaredMaterial{.id = kConcrete, .material = {.transmission = {0.5F, 0.25F, 0.125F}}}}});
    const auto kListener = *world.create();
    Listener active{.active = true};
    RAWFRAME_EXPECT(world.insertErased(kListener, *kSchema->find(kListenerId), &active).has_value());
    RAWFRAME_EXPECT(
        world.insert(kListener, *kSchema->key<physics3d::Pose3D>(), physics3d::Pose3D{.qw = 1}).has_value());
    const auto kHummer = *world.create();
    Emitter humming{.sound = kHum, .playing = true};
    RAWFRAME_EXPECT(world.insertErased(kHummer, *kSchema->find(kEmitterId), &humming).has_value());
    RAWFRAME_EXPECT(
        world.insert(kHummer, *kSchema->key<physics3d::Pose3D>(), physics3d::Pose3D{.z = -11, .qw = 1}).has_value());

    // A wall of concrete across the way, five meters ahead, the body of an
    // entity with a surface.
    const auto kWallBody = *world.create();
    Surface concrete{.material = kConcrete};
    RAWFRAME_EXPECT(world.insertErased(kWallBody, *kSchema->find(kSurfaceId), &concrete).has_value());
    Walls walls;
    walls.geometry.vertices = {{-4, -4, -5}, {4, -4, -5}, {4, 4, -5}, {-4, 4, -5}};
    walls.geometry.indices = {0, 1, 2, 0, 2, 3};
    walls.geometry.shapes = {physics3d::StaticShape{.entity = kWallBody, .firstIndex = 0, .indexCount = 6}};

    // A tenth of a second, in which a wall hides a sound whole or lets it go.
    const auto kFrame = [&](const world_kest::StaticsView& statics) {
        heard->hearStatics(statics);
        heard->update(world, 0.1F, 0.1);
        std::vector<float> out(960);
        mixer->render(out);
        return std::pair{out[958], out[959]};
    };
    const float kClear = 0.25F / std::numbers::sqrt2_v<float>;
    const world_kest::StaticsView kNone{};
    const world_kest::StaticsView kLevel{.geometry = &walls, .world = &world};
    static_cast<void>(kFrame(kNone));
    auto [left, right] = kFrame(kNone);
    RAWFRAME_EXPECT(near(left, kClear) && near(right, kClear));
    RAWFRAME_EXPECT(heard->statistics().scenes == 0);

    // Behind the concrete: through at about the lows' half (0.534, as the
    // audio module's own test measures a constant through it).
    static_cast<void>(kFrame(kLevel));
    std::tie(left, right) = kFrame(kLevel);
    RAWFRAME_EXPECT(std::abs(left - 0.534F * kClear) < 1e-3F && std::abs(right - 0.534F * kClear) < 1e-3F);
    RAWFRAME_EXPECT(heard->statistics().scenes == 1);

    // Its surface taken away: the wall lets nothing through, the scene made
    // again for the change and not again while nothing changes.
    RAWFRAME_EXPECT(world.removeErased(kWallBody, *kSchema->find(kSurfaceId)).has_value());
    static_cast<void>(kFrame(kLevel));
    std::tie(left, right) = kFrame(kLevel);
    RAWFRAME_EXPECT(std::abs(left) < 1e-3F && std::abs(right) < 1e-3F);
    RAWFRAME_EXPECT(heard->statistics().scenes == 2);

    // A material the game does not declare lets nothing through either; a
    // new revision of the geometry makes the scene again.
    Surface unknown{.material = 0xd0};
    RAWFRAME_EXPECT(world.insertErased(kWallBody, *kSchema->find(kSurfaceId), &unknown).has_value());
    walls.revision = 2;
    static_cast<void>(kFrame(kLevel));
    std::tie(left, right) = kFrame(kLevel);
    RAWFRAME_EXPECT(std::abs(left) < 1e-3F && std::abs(right) < 1e-3F);
    RAWFRAME_EXPECT(heard->statistics().scenes == 3);

    // The predictor gone: every path clear.
    static_cast<void>(kFrame(kNone));
    std::tie(left, right) = kFrame(kNone);
    RAWFRAME_EXPECT(near(left, kClear) && near(right, kClear));
    RAWFRAME_EXPECT(heard->statistics().scenes == 3 && heard->statistics().scenesRefused == 0);

    // A game declaring more materials than a scene holds is refused, as is
    // a surface component not of rawframe.sound's size; the most it holds,
    // of the right size, is not.
    const auto kHeard = [&](std::size_t materials, schema::ComponentTypeId surface) {
        return WorldAudio::create(*kSchema,
                                  *sounds,
                                  {.emitters = {kEmitterId},
                                   .listener = kListenerId,
                                   .sounds = {{kHum, kHumIndex}},
                                   .surface = surface,
                                   .materials = std::vector<audio::DeclaredMaterial>(materials)})
            .has_value();
    };
    RAWFRAME_EXPECT(kHeard(audio::kMaximumDeclaredMaterials, kSurfaceId));
    RAWFRAME_EXPECT(!kHeard(audio::kMaximumDeclaredMaterials + 1, kSurfaceId));
    RAWFRAME_EXPECT(!kHeard(0, kListenerId));
}

RAWFRAME_TEST(CuesPlayOneShotsFromWhenFirstSeen) {
    Rig rig;
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    // A cue of five before it is first seen plays nothing.
    const auto kClicker = rig.spawn(Emitter{.sound = kClick, .cue = 5}, std::nullopt, 0);
    auto [left, right] = rig.frame();
    RAWFRAME_EXPECT(left == 0 && rig.heard->statistics().cues == 0);
    // Two more: two clicks at once.
    rig.emitterOf(kClicker).cue = 7;
    std::tie(left, right) = rig.frame();
    RAWFRAME_EXPECT(near(left, 2 * 0.1F / std::sqrt(2.0F)) && rig.heard->statistics().cues == 2);
    // A hundred more at once plays only the most one update starts.
    rig.emitterOf(kClicker).cue = 107;
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.heard->statistics().cues == 2 + kMaximumCuesPerUpdate);
    // A prediction that takes one back and gives it again plays nothing.
    for (const std::uint32_t kCue : {106U, 107U}) {
        rig.emitterOf(kClicker).cue = kCue;
        static_cast<void>(rig.frame());
        RAWFRAME_EXPECT(rig.heard->statistics().cues == 2 + kMaximumCuesPerUpdate);
    }
    // Nor where the World goes at a tenth of its speed: the correction takes
    // more than half a second of the Host's time, and little of the World's.
    for (const std::uint32_t kCue : {106U, 106U, 106U, 107U}) {
        rig.emitterOf(kClicker).cue = kCue;
        rig.heard->update(rig.world, 0.4F, 0.04);
        RAWFRAME_EXPECT(rig.heard->statistics().cues == 2 + kMaximumCuesPerUpdate);
    }
    // A looping sound is never cued.
    const auto kHummer = rig.spawn(Emitter{.sound = kHum}, std::nullopt, 0);
    static_cast<void>(rig.frame());
    rig.emitterOf(kHummer).cue = 1;
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.heard->statistics().loopingCues == 1);
}

RAWFRAME_TEST(ACuedSoundGoesWithItsEmitter) {
    Rig rig;
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    const auto kClicker = rig.spawn(Emitter{.sound = kClick}, std::nullopt, 11);
    static_cast<void>(rig.frame());
    rig.emitterOf(kClicker).cue = 1;
    auto [left, right] = rig.frame();
    RAWFRAME_EXPECT(near(right, 0.05F) && near(left, 0));
    // From ten meters right to one left, and the emitter has no sound by now.
    rig.world.get(kClicker, *rig.schema->key<physics2d::Pose2D>())->x = -1;
    rig.emitterOf(kClicker).sound = 0;
    static_cast<void>(rig.frame());
    std::tie(left, right) = rig.frame();
    RAWFRAME_EXPECT(near(left, 0.1F) && near(right, 0));
}

RAWFRAME_TEST(WhatIsPutSomewhereBendsNoPitch) {
    // A slow ramp to the right, as loud wherever it is: how fast it rises is
    // its pitch.
    Rig rig;
    audio::LoadedSound ramp = constant(0, true);
    auto clip = std::make_shared<audio::Clip>();
    for (int at = 0; at < 48000; ++at) {
        clip->samples.push_back(static_cast<float>(at) / 48000);
    }
    ramp.clips = {clip};
    ramp.declaration.attenuation = audio::Attenuation{.minimumDistance = 1000, .maximumDistance = 2000, .doppler = 1};
    const std::size_t kRamp = *rig.sounds->add(std::move(ramp));
    rig.heard = *WorldAudio::create(
        *rig.schema, *rig.sounds, {.emitters = {kEmitterId}, .listener = kListenerId, .sounds = {{kHum, kRamp}}});
    const auto kEar = rig.spawn(std::nullopt, Listener{.active = true}, 0);
    const auto kOther = rig.spawn(std::nullopt, Listener{}, 0);
    const auto kSource = rig.spawn(Emitter{.sound = kHum, .playing = true}, std::nullopt, 100);
    const auto kGo = [&rig](world::EntityHandle entity, double by) {
        rig.world.get(entity, *rig.schema->key<physics2d::Pose2D>())->x += by;
    };
    const auto kPut = [&](world::EntityHandle entity, double by) {
        kGo(entity, by);
        const auto kJumps = *rig.schema->key<world::Jumps>();
        const world::Jumps* const kBefore = rig.world.get(entity, kJumps);
        const world::Jumps kNow{.count = kBefore != nullptr ? kBefore->count + 1 : 1};
        RAWFRAME_EXPECT(rig.world.insert(entity, kJumps, kNow).has_value());
    };
    const auto kPitch = [&rig]() {
        rig.heard->update(rig.world, 0.01F, 0.01);
        std::vector<float> out(960);
        rig.mixer->render(out);
        return (out[959] - out[759]) * 48000 / 100;
    };
    // A pitch follows what moves it a twentieth of a second late.
    const auto kSettle = [&kPitch]() {
        for (int frame = 0; frame < 30; ++frame) {
            static_cast<void>(kPitch());
        }
    };
    kSettle();
    const auto kPlain = [&kPitch]() {
        return std::abs(kPitch() - 1) < 0.02F;
    };
    RAWFRAME_EXPECT(kPlain());
    // At three hundred meters a second it bends; twenty meters on in one
    // update would too, but for that it was put there.
    float bent = 1;
    for (int frame = 0; frame < 20; ++frame) {
        kGo(kSource, 3);
        bent = kPitch();
    }
    RAWFRAME_EXPECT(bent < 0.7F);
    kSettle();
    kPut(kSource, 20);
    RAWFRAME_EXPECT(kPlain());
    kPut(kEar, 20);
    RAWFRAME_EXPECT(kPlain());
    // Nor where another comes to listen.
    static_cast<Listener*>(rig.world.writeErased(kEar, *rig.schema->find(kListenerId)))->active = false;
    static_cast<Listener*>(rig.world.writeErased(kOther, *rig.schema->find(kListenerId)))->active = true;
    RAWFRAME_EXPECT(kPlain());
}

RAWFRAME_TEST(WhatFindsNoVoiceIsCountedOnce) {
    Rig rig;
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    for (int voice = 0; voice < 64; ++voice) {
        rig.spawn(Emitter{.sound = kHum, .playing = true}, std::nullopt, 0);
    }
    const auto kLate = rig.spawn(Emitter{.sound = kClick}, std::nullopt, 0);
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.heard->statistics().lostForVoice == 0 && rig.heard->statistics().waitedForVoice == 0);
    // A cue is lost. An emitter that is to play on waits.
    rig.emitterOf(kLate).cue = 1;
    rig.spawn(Emitter{.sound = kHum, .playing = true}, std::nullopt, 0);
    for (int frame = 0; frame < 5; ++frame) {
        static_cast<void>(rig.frame());
    }
    RAWFRAME_EXPECT(rig.heard->statistics().lostForVoice == 1 && rig.heard->statistics().waitedForVoice == 1);
}

RAWFRAME_TEST(TheMusicBeginsAnewOnceTheWorldsTimeIsKnown) {
    Attendance attendance;
    const auto kHeed = [&attendance](bool gone, bool known, std::uint64_t asked) {
        return attendance.heed({.there = true, .gone = gone, .known = known, .asked = asked});
    };
    const auto kNothing = [](const Heeded& does) {
        return !does.leaves && !does.musicAfter;
    };
    // Before the client is let in, what is asked for is heard, and stays where it
    // is refused for good.
    RAWFRAME_EXPECT(kHeed(false, false, 1).musicAfter == 0U && kNothing(kHeed(true, false, 1)));
    RAWFRAME_EXPECT(kHeed(false, true, 2).musicAfter == 1U);
    // Lost, it is left once; other music is heard at once, and the same not again.
    RAWFRAME_EXPECT(kHeed(true, true, 2).leaves && kNothing(kHeed(true, false, 2)));
    RAWFRAME_EXPECT(kHeed(true, false, 3).musicAfter == 2U);
    // Let in, it waits for the first state. Lost again before one, it plays on,
    // and what was asked for in between is heard.
    RAWFRAME_EXPECT(kNothing(kHeed(false, false, 4)));
    const Heeded kAgain = kHeed(true, false, 4);
    RAWFRAME_EXPECT(!kAgain.leaves && kAgain.musicAfter == 3U);
    // With a state all of it is heeded anew.
    RAWFRAME_EXPECT(kNothing(kHeed(false, false, 4)));
    RAWFRAME_EXPECT(kHeed(false, true, 4).musicAfter == 0U && kNothing(kHeed(false, true, 4)));
    // A World that goes away altogether is left once too.
    RAWFRAME_EXPECT(attendance.heed({}).leaves && !attendance.heed({}).leaves);
    RAWFRAME_EXPECT(kHeed(false, true, 4).musicAfter == 0U);
}

RAWFRAME_TEST(WhatAWorldMadeHeardFadesAsItGoes) {
    Rig rig;
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    rig.spawn(Emitter{.sound = kHum, .playing = true}, std::nullopt, 0);
    // One that is gone, whose sound was left to its end.
    const auto kGone =
        rig.spawn(Emitter{.sound = kClick, .playing = true, .despawn = kDetachToCompletion}, std::nullopt, 0);
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.world.destroy(kGone).has_value());
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(std::abs(rig.frame().first) > 0.1F);
    rig.heard->leave(0.02F);
    std::vector<float> out(960 * 3);
    rig.mixer->render(out);
    rig.sounds->update(0.03F);
    RAWFRAME_EXPECT(out.back() == 0 && out[out.size() - 2] == 0);
    // Another World, or this one again, begins anew.
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(std::abs(rig.frame().first) > 0.1F);
}

RAWFRAME_TEST(TwoEmittersOnOneEntityAreHeardApart) {
    // A replicated emitter and a client's own on one player, each
    // with its own cue count and continuous sound.
    Rig rig;
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    const auto kPlayer = rig.spawn(Emitter{.sound = kHum, .cue = 5, .playing = true}, std::nullopt, 0);
    Emitter own{.sound = kClick};
    RAWFRAME_EXPECT(rig.world.insertErased(kPlayer, *rig.schema->find(kOwnEmitterId), &own).has_value());
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.heard->statistics().cues == 0);
    static_cast<Emitter*>(rig.world.writeErased(kPlayer, *rig.schema->find(kOwnEmitterId)))->cue = 1;
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.heard->statistics().cues == 1 &&
                    (rig.heard->statistics().emitterCues == std::vector<std::uint64_t>{0, 1}));
    // The replicated one stops; the hum goes and the client's stays quiet.
    rig.emitterOf(kPlayer).playing = false;
    for (int frame = 0; frame < 20; ++frame) {
        static_cast<void>(rig.frame());
    }
    RAWFRAME_EXPECT(rig.frame() == std::pair(0.0F, 0.0F) && rig.heard->statistics().cues == 1);
}

RAWFRAME_TEST(DespawnPoliciesDoWhatTheyName) {
    const auto kSilentAfter = [](std::uint8_t policy, bool loop) {
        Rig rig;
        rig.spawn(std::nullopt, Listener{.active = true}, 0);
        const auto kEmitter =
            rig.spawn(Emitter{.sound = loop ? kHum : kClick, .playing = true, .despawn = policy}, std::nullopt, 0);
        static_cast<void>(rig.frame());
        RAWFRAME_EXPECT(rig.world.destroy(kEmitter).has_value());
        // Frames until it is silent, at most a second.
        for (int frame = 1; frame <= 100; ++frame) {
            if (rig.frame() == std::pair(0.0F, 0.0F)) {
                return frame;
            }
        }
        return 101;
    };
    // Stop: at once (the shortest fade). Fade out: a quarter second.
    RAWFRAME_EXPECT(kSilentAfter(kStop, true) == 1);
    const int kFade = kSilentAfter(kFadeOut, true);
    RAWFRAME_EXPECT(kFade >= 24 && kFade <= 27);
    // Detached, a tenth-second sound plays out its tenth; a loop fades.
    const int kDetached = kSilentAfter(kDetachToCompletion, false);
    RAWFRAME_EXPECT(kDetached >= 8 && kDetached <= 11);
    RAWFRAME_EXPECT(kSilentAfter(kDetachToCompletion, true) == kFade);
}

RAWFRAME_TEST(TwoActiveListenersHearNothing) {
    Rig rig;
    const auto kFirst = rig.spawn(std::nullopt, Listener{.active = true}, 0);
    rig.spawn(std::nullopt, Listener{.active = true}, 5);
    rig.spawn(Emitter{.sound = kHum, .playing = true}, std::nullopt, 0);
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.frame() == std::pair(0.0F, 0.0F) && rig.heard->statistics().listenerConflicts == 2);
    // One steps down: heard again.
    static_cast<Listener*>(rig.world.writeErased(kFirst, *rig.schema->find(kListenerId)))->active = false;
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.frame().first > 0);
}

RAWFRAME_TEST(AQuietEmitterCountsItsCuesAndABoundListenerHears) {
    Rig rig;
    // Two active listener components, which alone hear nothing; bound to an
    // entity, the binding hears.
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    rig.spawn(std::nullopt, Listener{.active = true}, 0);
    const auto kOwn = rig.spawn(std::nullopt, std::nullopt, 0);
    rig.heard->bindListener(kOwn);
    // Named no sound yet, first seen at cue nought: its first cue, with the
    // sound it names, plays.
    const auto kShooter = rig.spawn(Emitter{}, std::nullopt, 0);
    static_cast<void>(rig.frame());
    rig.emitterOf(kShooter) = Emitter{.sound = kClick, .cue = 1};
    const auto [kLeft, kRight] = rig.frame();
    RAWFRAME_EXPECT(near(kLeft, 0.1F / std::sqrt(2.0F)) && rig.heard->statistics().cues == 1 &&
                    rig.heard->statistics().unknownSounds == 0 && rig.heard->statistics().listenerConflicts == 0);
    // Bound to an entity that is gone: nothing spatial is heard.
    RAWFRAME_EXPECT(rig.world.destroy(kOwn).has_value());
    rig.emitterOf(kShooter).cue = 2;
    static_cast<void>(rig.frame());
    RAWFRAME_EXPECT(rig.frame() == std::pair(0.0F, 0.0F));
}

RAWFRAME_TEST(AZoneBringsItsSnapshotInWhileTheListenerIsInIt) {
    Rig rig;
    // Three snapshots with identities, and one brought in by name alone.
    audio::Layout mixes = layout();
    for (const auto& [kId, kName] :
         {std::pair<std::uint64_t, std::string>{0xe1, "hall"}, {0xe2, "cave"}, {0xe3, "open"}}) {
        mixes.snapshots.push_back(
            audio::Snapshot{.id = kId, .name = kName, .buses = {audio::SnapshotBus{.bus = 0, .volume = -6}}});
    }
    mixes.snapshots.push_back(
        audio::Snapshot{.name = "paused", .buses = {audio::SnapshotBus{.bus = 0, .volume = -20}}});
    audio::Snapshots snapshots{mixes};
    auto made = WorldAudio::create(*rig.schema,
                                   *rig.sounds,
                                   {.emitters = {kEmitterId},
                                    .listener = kListenerId,
                                    .zone = kZoneId,
                                    .snapshots = &snapshots,
                                    .snapshotNames = {{0xe1, "hall"}, {0xe2, "cave"}, {0xe3, "open"}}});
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    WorldAudio& heard = **made;
    const auto kZone = [&rig](Zone zone) {
        const world::EntityHandle kEntity = *rig.world.create();
        RAWFRAME_EXPECT(rig.world.insertErased(kEntity, *rig.schema->find(kZoneId), &zone).has_value());
        return kEntity;
    };
    const auto kStep = [&](float seconds) {
        heard.update(rig.world, seconds, seconds);
        snapshots.update(seconds, *rig.mixer);
    };
    const auto kWeight = [&snapshots](std::string_view name) {
        return *snapshots.weight(name);
    };
    // Outdoors, the whole World's, under every other.
    static_cast<void>(kZone(Zone{.snapshot = 0xe3, .fade = 1, .priority = -1}));
    // A hall ten meters off, five meters by two turned a quarter round, so
    // that it runs along Z; and a cave inside it.
    const auto kHall = kZone(Zone{.snapshot = 0xe1, .halfX = 5, .halfY = 3, .halfZ = 2, .fade = 0.5F});
    const float kQuarter = std::sqrt(0.5F);
    RAWFRAME_EXPECT(rig.world
                        .insert(kHall,
                                *rig.schema->key<physics3d::Pose3D>(),
                                physics3d::Pose3D{.x = 10, .qy = kQuarter, .qw = kQuarter})
                        .has_value());
    const auto kCave = kZone(Zone{.snapshot = 0xe2, .halfX = 1, .halfY = 1, .halfZ = 1, .priority = 1});
    RAWFRAME_EXPECT(
        rig.world.insert(kCave, *rig.schema->key<physics3d::Pose3D>(), physics3d::Pose3D{.x = 10, .z = 4, .qw = 1})
            .has_value());
    const auto kListener = *rig.world.create();
    Listener active{.active = true};
    RAWFRAME_EXPECT(rig.world.insertErased(kListener, *rig.schema->find(kListenerId), &active).has_value());
    RAWFRAME_EXPECT(
        rig.world.insert(kListener, *rig.schema->key<physics3d::Pose3D>(), physics3d::Pose3D{.qw = 1}).has_value());
    const auto kMoveTo = [&](double x, double z) {
        rig.world.get(kListener, *rig.schema->key<physics3d::Pose3D>())->x = x;
        rig.world.get(kListener, *rig.schema->key<physics3d::Pose3D>())->z = z;
    };
    // At the origin, outdoors: half in after half its second.
    kStep(0.5F);
    RAWFRAME_EXPECT(near(kWeight("open"), 0.5F) && kWeight("hall") == 0 && kWeight("cave") == 0);
    // Four meters along the hall, which unturned would not hold it: the
    // hall comes in over its half second, outdoors goes out over its one.
    kMoveTo(10, -4);
    kStep(0.25F);
    RAWFRAME_EXPECT(near(kWeight("hall"), 0.5F) && near(kWeight("open"), 0.25F));
    // In the cave, inside the hall: the cave at once, the hall going out.
    kMoveTo(10, 4);
    kStep(0.125F);
    RAWFRAME_EXPECT(kWeight("cave") == 1 && near(kWeight("hall"), 0.25F) && near(kWeight("open"), 0.125F));
    // The cave of no snapshot keeps the hall under it out.
    static_cast<Zone*>(rig.world.writeErased(kCave, *rig.schema->find(kZoneId)))->snapshot = 0;
    kStep(0.125F);
    RAWFRAME_EXPECT(kWeight("cave") == 0 && kWeight("hall") == 0 && kWeight("open") == 0);
    // Of a snapshot the mixer lacks, it is no zone: the hall again.
    static_cast<Zone*>(rig.world.writeErased(kCave, *rig.schema->find(kZoneId)))->snapshot = 0x99;
    kStep(0.25F);
    RAWFRAME_EXPECT(near(kWeight("hall"), 0.5F) && heard.statistics().unknownZoneSnapshots == 1);
    // No listener, no zone.
    static_cast<Listener*>(rig.world.writeErased(kListener, *rig.schema->find(kListenerId)))->active = false;
    kStep(0.25F);
    RAWFRAME_EXPECT(kWeight("hall") == 0 && kWeight("open") == 0 && heard.statistics().zoneChanges == 6);
    // A 2D listener in a rectangle turned a quarter round, three meters by
    // one along Y; unturned, it is outdoors again.
    const auto kFlat = rig.spawn(std::nullopt, Listener{.active = true}, 20);
    rig.world.get(kFlat, *rig.schema->key<physics2d::Pose2D>())->y = 2.5;
    const auto kRoom = kZone(Zone{.snapshot = 0xe2, .halfX = 3, .halfY = 1, .priority = 5});
    RAWFRAME_EXPECT(
        rig.world.insert(kRoom, *rig.schema->key<physics2d::Pose2D>(), physics2d::Pose2D{.x = 20, .c = 0, .s = 1})
            .has_value());
    kStep(0.5F);
    RAWFRAME_EXPECT(kWeight("cave") == 1 && kWeight("open") == 0);
    rig.world.get(kRoom, *rig.schema->key<physics2d::Pose2D>())->c = 1;
    rig.world.get(kRoom, *rig.schema->key<physics2d::Pose2D>())->s = 0;
    kStep(0.5F);
    RAWFRAME_EXPECT(kWeight("cave") == 0 && near(kWeight("open"), 0.5F) && kWeight("paused") == 0 &&
                    heard.statistics().zoneChanges == 8);
}

RAWFRAME_TEST(AControlReadsItsNumberFromTheWorld) {
    Rig rig;
    audio::Layout mixes = layout();
    mixes.controls.push_back(audio::Control{
        .name = "speed", .value = 7, .source = audio::ControlSource{.component = kTrainId.value, .field = "speed"}});
    mixes.controls.push_back(
        audio::Control{.name = "coaches",
                       .value = -1,
                       .source = audio::ControlSource{.component = kTrainId.value, .field = "coaches"}});
    audio::Controls controls{mixes};
    const auto kMade = [&](schema::ComponentTypeId component) {
        return *WorldAudio::create(
            *rig.schema,
            *rig.sounds,
            {.emitters = {kEmitterId},
             .listener = kListenerId,
             .controlFields = {{.control = 0,
                                .component = component,
                                .offset = offsetof(Train, speed),
                                .kind = kest::FieldKind::F64},
                               {.control = 1, .component = component, .kind = kest::FieldKind::I32}},
             .controls = &controls});
    };
    const std::unique_ptr<WorldAudio> kHeard = kMade(kTrainId);
    const auto kAre = [&](float speed, float coaches) {
        kHeard->update(rig.world, 0.01F, 0.01);
        controls.update(0, *rig.mixer);
        return controls.value("speed") == speed && controls.value("coaches") == coaches;
    };
    const auto kTrain = [&rig](world::EntityHandle entity, Train train) {
        RAWFRAME_EXPECT(rig.world.insertErased(entity, *rig.schema->find(kTrainId), &train).has_value());
    };
    // No train yet: the controls' own. One, wherever it is: its.
    const world::EntityHandle kEar = rig.spawn(std::nullopt, Listener{.active = true}, 0);
    RAWFRAME_EXPECT(kAre(7, -1) && kHeard->statistics().undecidedControls == 0);
    const world::EntityHandle kFirst = rig.spawn(std::nullopt, std::nullopt, 50);
    kTrain(kFirst, {.coaches = 3, .speed = 18});
    RAWFRAME_EXPECT(kAre(18, 3) && kHeard->statistics().undecidedControls == 0);
    // Of two, neither, until the listener rides one, by way of its seat; then its own.
    const world::EntityHandle kSecond = rig.spawn(std::nullopt, std::nullopt, 90);
    kTrain(kSecond, {.coaches = 5, .speed = 31.5});
    RAWFRAME_EXPECT(kAre(7, -1) && kHeard->statistics().undecidedControls == 2);
    const world::EntityHandle kSeat = rig.spawn(std::nullopt, std::nullopt, 90);
    const auto kAttach = *rig.schema->key<physics2d::Attach2D>();
    RAWFRAME_EXPECT(rig.world.insert(kSeat, kAttach, physics2d::Attach2D{.parent = kSecond}).has_value() &&
                    rig.world.insert(kEar, kAttach, physics2d::Attach2D{.parent = kSeat}).has_value());
    RAWFRAME_EXPECT(kAre(31.5F, 5));
    kTrain(kEar, {.coaches = 1, .speed = 2});
    RAWFRAME_EXPECT(kAre(2, 1) && kHeard->statistics().undecidedControls == 2);
    // A component this World has none of by its type.
    const std::unique_ptr<WorldAudio> kNowhere = kMade(schema::ComponentTypeId{base::Bits128{.high = 1, .low = 1}});
    kNowhere->update(rig.world, 0.01F, 0.01);
    RAWFRAME_EXPECT(kNowhere->statistics().undecidedControls == 2);
}

namespace {

/// The audio of a game of the program `source` and `components`, its files held in
/// memory, as a web client holds them.
result::Result<GameAudio>
audioOf(std::string_view source, std::string_view components, std::string_view controls = {}) {
    std::vector<std::pair<std::string, std::string>> held;
    const auto kWrite = [&held](std::string_view name, std::string_view text) {
        held.emplace_back(std::string{name}, std::string{text});
    };
    kWrite("heard.kest", source);
    kWrite("heard.game",
           "program heard.kest\n" + std::string{components} +
               "mixer heard.mixer\nsound 00000000000000a2 click.sound\n");
    kWrite("heard.mixer",
           "{\n  \"kind\": \"audio.mixer\",\n  \"formatVersion\": 1,\n  \"master\": {\n    \"busId\": "
           "\"0000000000000001\",\n    \"name\": \"master\",\n    \"role\": \"master\"\n  }" +
               std::string{controls} + "\n}\n");
    kWrite("click.sound",
           "{\n  \"kind\": \"audio.sound\",\n  \"formatVersion\": 1,\n  \"variants\": [\n    {\n      "
           "\"resource\": \"000000000000000000000000000000c1\"\n    }\n  ],\n  \"bus\": \"0000000000000001\"\n}\n");
    RAWFRAME_TRY_ASSIGN(const world_kest::GameFiles kFiles,
                        world_kest::GameFiles::fromHeld("heard.game", std::move(held)));
    std::string report;
    auto program = kFiles.compile("heard.kest", {}, &report);
    if (!program.has_value()) {
        std::fprintf(stderr, "%s\n", report.c_str());
        return std::unexpected<result::Error>{std::move(program).error()};
    }
    return loadGameAudio(kFiles, **program);
}

} // namespace

RAWFRAME_TEST(AClientIsQuietOnceItsWindowHasStoodInTheBackgroundForHalfASecond) {
    using composition::Shown;
    const auto kConfigured = [](std::string_view text) {
        return backgroundOf({.unfocused = -6, .minimized = -80}, *composition::Configuration::parse(text));
    };
    // The game's, and the player's before it.
    const auto kGames = kConfigured("");
    const auto kPlayers = kConfigured("audio.unfocused = -12\naudio.minimized = 0\n");
    RAWFRAME_EXPECT(kGames.has_value() && kGames->unfocused == -6 && kGames->minimized == -80);
    RAWFRAME_EXPECT(kPlayers.has_value() && kPlayers->unfocused == -12 && kPlayers->minimized == 0);
    for (const std::string_view kWrong : {"silent", "3", "-81", "-6.5", "--6"}) {
        RAWFRAME_EXPECT(!kConfigured("audio.minimized = " + std::string{kWrong} + "\n").has_value());
    }
    BackgroundWatch watch{*kGames};
    const auto kAt = [&watch](Shown shown, std::int64_t milliseconds) {
        return watch.heed(shown, execution::MonotonicInstant{milliseconds * 1'000'000});
    };
    // A quick look elsewhere: nothing. Then left, minimized, and come back to.
    RAWFRAME_EXPECT(kAt(Shown::InFront, 0) == 0 && kAt(Shown::Minimized, 100) == 0 && kAt(Shown::Minimized, 590) == 0 &&
                    kAt(Shown::InFront, 595) == 0 && kAt(Shown::Minimized, 700) == 0 && kAt(Shown::Behind, 1'100) == 0);
    RAWFRAME_EXPECT(kAt(Shown::Behind, 1'200) == -6 && kAt(Shown::Minimized, 1'300) == -6 &&
                    kAt(Shown::Minimized, 1'800) == -80 && kAt(Shown::Behind, 1'810) == -6 &&
                    kAt(Shown::InFront, 1'820) == 0);
    // One minimized before there was anything to hear.
    BackgroundWatch away{{.unfocused = 0, .minimized = -80}};
    RAWFRAME_EXPECT(away.heed(Shown::Minimized, {}) == -80);
}

RAWFRAME_TEST(AGamesAudioLoadsAgainstItsProgram) {
    const auto kAudio =
        audioOf("module heard\n\nimport rawframe.sound\n\n// A Kest type is laid out when a function uses it.\nfn "
                "hear(count: i32, emitters: [sound.Emitter], listeners: [sound.Listener], zones: [sound.Zone], "
                "given: [sound.Parameters]) {\n}\n",
                "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n"
                "component 9e4b7c21-6d0a-4f38-b5e2-7a1c3d9f8b06 heard.listener rawframe.sound.Listener\n"
                "component 2f6b8d13-7c4e-4a91-b0d5-3e9a1c7f5b24 heard.zone rawframe.sound.Zone\n"
                "component 6a1d4f82-0c5e-4b37-9e28-f3b7c6d05a14 heard.parameters rawframe.sound.Parameters\n"
                "component c4e81b36-9f27-4d50-86ab-2b7d3f0e9c15 heard.own rawframe.sound.Parameters\n");
    const std::vector kBoth = {kParametersId, kOwnParametersId};
    RAWFRAME_EXPECT(kAudio.has_value() && kAudio->emitters == std::vector{kEmitterId} &&
                    kAudio->listener == kListenerId && kAudio->zone == kZoneId && kAudio->parameters == kBoth &&
                    kAudio->sounds.size() == 1 && kAudio->sounds[0].first == kClick &&
                    kAudio->sounds[0].second.variants.size() == 1 &&
                    kAudio->sounds[0].second.variants[0].resource == kClickClip && kAudio->layout.buses.size() == 1);
}

RAWFRAME_TEST(ASecondListenerZoneOrSurfaceIsRefused) {
    for (const std::string_view kType : {"Listener", "Zone", "Surface"}) {
        const std::string kLine = " rawframe.sound." + std::string{kType} + "\n";
        const std::string kOne = "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n"
                                 "component 9e4b7c21-6d0a-4f38-b5e2-7a1c3d9f8b06 heard.one" +
                                 kLine;
        const std::string kSource = "module heard\n\nimport rawframe.sound\n\nfn hear(count: i32, emitters: "
                                    "[sound.Emitter], given: [sound." +
                                    std::string{kType} + "]) {\n}\n";
        RAWFRAME_EXPECT(audioOf(kSource, kOne).has_value());
        const auto kTwo = audioOf(kSource, kOne + "component 2f6b8d13-7c4e-4a91-b0d5-3e9a1c7f5b24 heard.two" + kLine);
        RAWFRAME_EXPECT(!kTwo.has_value() && kTwo.error().description().contains("as one component"));
    }
}

RAWFRAME_TEST(AControlsSourceIsANumberOfAComponentOfTheGames) {
    const auto kAudio = [](std::string_view component, std::string_view field) {
        return audioOf(
            "module heard\n\nimport rawframe.sound\n\nstruct Place {\n    bore: f64\n}\n\nenum Gear {\n    "
            "idle\n    driven\n}\n\nstruct Way {\n    coaches: i32\n    gear: Gear\n    where: Place\n}\n\nfn "
            "hear(count: i32, emitters: [sound.Emitter], ways: [Way]) {\n}\n",
            "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n"
            "component 51a3c0de-4444-4a2b-8c3d-4e5f60718293 heard.way Way\n",
            ",\n  \"controls\": [\n    {\n      \"name\": \"bore\",\n      \"source\": {\n        "
            "\"component\": \"" +
                std::string{component} + "\",\n        \"field\": \"" + std::string{field} +
                "\"\n      },\n      \"drives\": [\n        {\n          \"bus\": \"0000000000000001\",\n"
                "          \"parameter\": \"volume\",\n          \"curve\": [\n            {\n"
                "              \"value\": 0,\n              \"result\": 0\n            },\n            {\n"
                "              \"value\": 1,\n              \"result\": -6\n            }\n          ]\n"
                "        }\n      ]\n    }\n  ]");
    };
    constexpr std::string_view kWay = "51a3c0de44444a2b8c3d4e5f60718293";
    const auto kRead = kAudio(kWay, "where.bore");
    RAWFRAME_EXPECT(kRead.has_value());
    if (kRead.has_value()) {
        RAWFRAME_EXPECT(kRead->controlFields.size() == 1 && kRead->controlFields[0].control == 0 &&
                        kRead->controlFields[0].component == kTrainId && kRead->controlFields[0].offset == 8 &&
                        kRead->controlFields[0].kind == kest::FieldKind::F64);
    }
    // No such field, one that is no number, and a component the game does not declare.
    for (const auto& [kComponent, kField] :
         {std::pair{kWay, std::string_view{"speed"}},
          std::pair{kWay, std::string_view{"gear"}},
          std::pair{std::string_view{"51a3c0de44444a2b8c3d4e5f60718294"}, std::string_view{"where.bore"}}}) {
        const auto kRefused = kAudio(kComponent, kField);
        RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().description().contains("a control's source"));
    }
}

RAWFRAME_TEST(AGamesOwnTypeCalledListenerStandsBesideTheSounds) {
    // Declared before the sound's own, or after it.
    const std::string kEmitter = "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n";
    const std::string kOwn = "component 2f6b8d13-7c4e-4a91-b0d5-3e9a1c7f5b24 heard.own Listener\n";
    const std::string kEars = "component 9e4b7c21-6d0a-4f38-b5e2-7a1c3d9f8b06 heard.listener rawframe.sound.Listener\n";
    for (const std::string& kBoth : {kOwn + kEars, kEars + kOwn}) {
        const auto kAudio = audioOf("module heard\n\nimport rawframe.sound\n\nstruct Listener {\n    owner: i32\n}\n\n"
                                    "fn hear(count: i32, emitters: [sound.Emitter], ears: [sound.Listener], owns: "
                                    "[Listener]) {\n}\n",
                                    kEmitter + kBoth);
        RAWFRAME_EXPECT(kAudio.has_value() && kAudio->listener == kListenerId);
    }
}

RAWFRAME_TEST(AGamesOwnTypeCalledZoneIsNoSoundZone) {
    const auto kAudio = audioOf("module heard\n\nimport rawframe.sound\n\nstruct Zone {\n    owner: i32\n}\n\nfn "
                                "hear(count: i32, emitters: [sound.Emitter], zones: [Zone]) {\n}\n",
                                "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n"
                                "component 2f6b8d13-7c4e-4a91-b0d5-3e9a1c7f5b24 heard.zone Zone\n");
    RAWFRAME_EXPECT(kAudio.has_value() && kAudio->emitters == std::vector{kEmitterId} && !kAudio->zone.has_value());
}

RAWFRAME_TEST(TheGroundSurfacesOfANavigatingGameAreNoSoundSurfaces) {
    // A game that names kinds of ground has rawframe.navigation.surface, a
    // Surface too.
    const auto kAudio = audioOf("module heard\n\nimport rawframe.sound\n\nfn hear(count: i32, emitters: "
                                "[sound.Emitter]) {\n}\n",
                                "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n"
                                "physics3d gravity 0 -9.81 0\nnavigation\narea mud 3\n");
    RAWFRAME_EXPECT(kAudio.has_value() && kAudio->emitters == std::vector{kEmitterId} && !kAudio->surface.has_value());
}

RAWFRAME_TEST(AGamesMusicLoadsWithTheSoundsItNames) {
    // A music line whose stem is the declared click loads; one naming a
    // sound the game does not declare is refused.
    const auto kLoad = [](std::string_view stem) -> std::optional<result::Result<GameAudio>> {
        std::vector<std::pair<std::string, std::string>> held;
        held.emplace_back("heard.kest",
                          "module heard\n\nimport rawframe.sound\n\nfn hear(count: i32, emitters: "
                          "[sound.Emitter], listeners: [sound.Listener]) {\n}\n");
        held.emplace_back("heard.game",
                          "program heard.kest\n"
                          "component 3c1f0a8e-5b2d-4e7a-9f64-1d8c2b7a0e53 heard.emitter Emitter\n"
                          "component 9e4b7c21-6d0a-4f38-b5e2-7a1c3d9f8b06 heard.listener rawframe.sound.Listener\n"
                          "mixer heard.mixer\nsound 00000000000000a2 click.sound\nmusic heard.music\n");
        held.emplace_back("heard.mixer",
                          "{\n  \"kind\": \"audio.mixer\",\n  \"formatVersion\": 1,\n  \"master\": {\n    "
                          "\"busId\": \"0000000000000001\",\n    \"name\": \"master\",\n    \"role\": "
                          "\"master\"\n  }\n}\n");
        held.emplace_back("click.sound",
                          "{\n  \"kind\": \"audio.sound\",\n  \"formatVersion\": 1,\n  \"variants\": [\n    "
                          "{\n      \"resource\": \"000000000000000000000000000000c1\"\n    }\n  ],\n  \"bus\": "
                          "\"0000000000000001\"\n}\n");
        held.emplace_back("heard.music",
                          "{\n  \"kind\": \"audio.music\",\n  \"formatVersion\": 1,\n  \"clips\": [\n    {\n"
                          "      \"name\": \"calm\",\n      \"tempo\": 120,\n      \"bars\": 1,\n      "
                          "\"stems\": [\n        {\n          \"name\": \"click\",\n          \"sound\": \"" +
                              std::string{stem} + "\"\n        }\n      ]\n    }\n  ]\n}\n");
        const auto kFiles = world_kest::GameFiles::fromHeld("heard.game", std::move(held));
        if (!kFiles.has_value()) {
            return std::nullopt;
        }
        std::string report;
        const auto kProgram = kFiles->compile("heard.kest", {}, &report);
        if (!kProgram.has_value()) {
            std::fprintf(stderr, "%s\n", report.c_str());
            return std::nullopt;
        }
        return loadGameAudio(*kFiles, **kProgram);
    };
    const auto kScored = kLoad("00000000000000a2");
    RAWFRAME_EXPECT(kScored.has_value() && kScored->has_value() && (*kScored)->music.has_value() &&
                    (*kScored)->music->clips.size() == 1 && (*kScored)->music->clips[0].stems[0].sound == kClick);
    const auto kStranger = kLoad("00000000000000a3");
    RAWFRAME_EXPECT(kStranger.has_value() && !kStranger->has_value());
}

namespace {

std::vector<std::byte> waveOf(std::size_t frames, float value) {
    audio::Clip clip;
    clip.channels = 1;
    clip.rate = 48'000;
    clip.samples.assign(frames, value);
    return audio::encodeWav(clip);
}

content::ManifestEntry entryOf(std::uint64_t id, const std::string& locator, const std::vector<std::byte>& bytes) {
    return content::ManifestEntry{.id = content::ResourceId{base::Bits128{.high = 0, .low = id}},
                                  .type = content::ResourceTypeId{audio::kSoundClipType},
                                  .representation = *content::RepresentationId::parse("rawframe.audio.wave"),
                                  .byteLength = bytes.size(),
                                  .digest = content::ContentDigest::of(bytes),
                                  .locator = locator};
}

audio::SoundDeclaration declared(std::vector<std::uint64_t> resources, audio::Loading loading) {
    audio::SoundDeclaration declaration;
    for (const std::uint64_t kResource : resources) {
        declaration.variants.push_back(audio::Variant{.resource = base::Bits128{.high = 0, .low = kResource}});
    }
    declaration.loading = loading;
    return declaration;
}

/// A content store over three cooked clips, as a client composes it from a
/// game's cooked output: 1 and 2 decode, 3's bytes are no clip at all. File
/// `d` holds a new revision for a later catalog to name.
struct Content {
    execution::ManualClock clock;
    execution::CancellationScope root{clock};
    execution::Executor io{execution::ExecutorSettings{.kind = execution::ExecutorKind::BlockingIo, .workers = 1}};
    execution::Executor cpu{execution::ExecutorSettings{.kind = execution::ExecutorKind::Cpu, .workers = 1}};
    std::unique_ptr<content::ContentStore> store;

    Content() {
        RAWFRAME_EXPECT(io.admitOwner(execution::OwnerId{1}, {.maximumPendingTasks = 16}).has_value());
        RAWFRAME_EXPECT(cpu.admitOwner(execution::OwnerId{1}, {.maximumPendingTasks = 16}).has_value());
        const std::vector<std::byte> kShort = waveOf(2, 0.5F);
        const std::vector<std::byte> kLong = waveOf(6, 0.25F);
        const std::vector<std::byte> kNoClip(16, std::byte{7});
        const std::string kTones = test::readFile(std::string{RAWFRAME_AUDIO_DATA} + "tones.rfopus");
        const auto kRead = std::as_bytes(std::span{kTones});
        RAWFRAME_EXPECT(kRead.size() > 4);
        const std::vector<std::byte> kOpus{kRead.begin(), kRead.end()};
        const std::vector<std::byte> kCut{kRead.begin(), kRead.end() - std::min<std::ptrdiff_t>(4, std::ssize(kRead))};
        const std::string kSet = test::readFile(RAWFRAME_HRTF_SET);
        const auto kSetBytes = std::as_bytes(std::span{kSet});
        const std::vector<std::byte> kEars{kSetBytes.begin(), kSetBytes.end()};
        std::vector<content::ContentSource> sources;
        sources.push_back(std::move(*content::ContentSource::memory({{"a", kShort},
                                                                     {"b", kLong},
                                                                     {"c", kNoClip},
                                                                     {"d", waveOf(4, 0.125F)},
                                                                     {"opus", kOpus},
                                                                     {"cut", kCut},
                                                                     {"ears", kEars}})));
        store = std::move(*content::ContentStore::create(io, execution::OwnerId{1}, root, clock, std::move(sources)));
        entries = {entryOf(1, "a", kShort),
                   entryOf(2, "b", kLong),
                   entryOf(3, "c", kNoClip),
                   entryOf(5, "opus", kOpus),
                   entryOf(6, "cut", kCut),
                   entryOf(7, "ears", kEars),
                   entryOf(8, "c", kNoClip)};
        for (std::size_t at = entries.size() - 2; at < entries.size(); ++at) {
            entries[at].type = hrtfRepresentation().type;
            entries[at].representation = hrtfRepresentation().representation;
        }
        publish(1);
    }

    /// What the catalog holds, as `publish` last built it.
    std::vector<content::ManifestEntry> entries;

    void publish(std::uint64_t generation) const {
        const std::vector<content::BoundManifest> kManifests = {{.entries = entries, .source = 0}};
        std::vector<content::AdmittedRepresentation> admitted = soundRepresentations();
        admitted.push_back(hrtfRepresentation());
        store->publish(*content::ContentCatalog::build(kManifests, admitted, generation, generation));
    }
    ~Content() {
        store.reset();
        cpu.stop();
        io.stop();
    }
    Content(const Content&) = delete;
    Content& operator=(const Content&) = delete;

    /// Lets the loads go on: a worker's turn, or, without workers, the
    /// queued work run here as a Host would run it.
    void pause() {
#if RAWFRAME_THREADS
        std::this_thread::yield();
#else
        while (io.runOne() || cpu.runOne()) {
        }
#endif
    }

    result::Result<std::unique_ptr<SoundLoader>>
    loader(std::vector<std::pair<std::uint64_t, audio::SoundDeclaration>> sounds,
           std::uint64_t held = audio::kHeldSoundBytes) {
        return SoundLoader::create(*store, cpu, execution::OwnerId{1}, root, clock, std::move(sounds), held);
    }
};

/// Updates `loader` until it is ready, within ten seconds.
bool settle(Content& content, SoundLoader& loader) {
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (;;) {
        if (loader.update(1)) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= kDeadline) {
            return false;
        }
        content.pause();
    }
}

} // namespace

RAWFRAME_TEST(SoundsAreReadByIdentityFromCookedContent) {
    Content content;
    {
        // A preloaded sound of two variants decodes each; a streamed one
        // keeps its cooked bytes as they are.
        auto loader = content.loader(
            {{kHum, declared({1, 2}, audio::Loading::Preload)}, {kClick, declared({2}, audio::Loading::Stream)}});
        RAWFRAME_EXPECT(loader.has_value());
        if (!loader.has_value()) {
            return;
        }
        RAWFRAME_EXPECT(settle(content, **loader));
        const auto kSounds = (*loader)->sounds(1);
        RAWFRAME_EXPECT(kSounds.has_value() && kSounds->size() == 2);
        if (kSounds.has_value() && kSounds->size() == 2) {
            const audio::LoadedSound& hum = (*kSounds)[0].second;
            const audio::LoadedSound& click = (*kSounds)[1].second;
            RAWFRAME_EXPECT((*kSounds)[0].first == kHum && hum.clips.size() == 2 && hum.cooked.empty() &&
                            hum.clips[0]->frames() == 2 && hum.clips[1]->frames() == 6 &&
                            std::abs(hum.clips[1]->samples[0] - 0.25F) < 1e-3F);
            RAWFRAME_EXPECT((*kSounds)[1].first == kClick && click.clips.empty() && click.cooked.size() == 1 &&
                            click.cooked[0]->size() == waveOf(6, 0.25F).size());
        }
    }
    // A variant the content does not hold is refused when asked for.
    RAWFRAME_EXPECT(!content.loader({{kHum, declared({9}, audio::Loading::Preload)}}).has_value());
    {
        // A sound with a variant that is no clip goes unheard, told once, and
        // so does one the mixer refuses once it is read: a streamed clip that is
        // not Opus, or whose Opus lacks its last bytes, and a loop that ends past
        // its wave. The others play.
        audio::SoundDeclaration past = declared({2}, audio::Loading::Preload);
        past.loop = true;
        past.loopStart = 0;
        past.loopEnd = 9;
        auto loader = content.loader({{kHum, declared({1, 3}, audio::Loading::Preload)},
                                      {kClick, declared({2}, audio::Loading::Preload)},
                                      {0xa3, declared({1}, audio::Loading::Stream)},
                                      {0xa4, past},
                                      {0xa5, declared({5}, audio::Loading::Stream)},
                                      {0xa6, declared({6}, audio::Loading::Stream)}});
        RAWFRAME_EXPECT(loader.has_value());
        if (!loader.has_value()) {
            return;
        }
        RAWFRAME_EXPECT(settle(content, **loader));
        auto mixer = *audio::Mixer::create(layout(), {});
        audio::Streamer streamer;
        auto sounds = *audio::Sounds::create(*mixer, layout(), {.streamer = &streamer});
        const auto kAdded = (*loader)->addTo(*sounds, 1);
        RAWFRAME_EXPECT(kAdded.has_value() && kAdded->size() == 6 && (*kAdded)[1].first == kClick &&
                        (*kAdded)[1].second == 1);
        for (std::size_t sound = 0; sound < 6; ++sound) {
            RAWFRAME_EXPECT(sounds->play(sound).has_value() == (sound == 1 || sound == 4));
        }
        const Served kServed = (*loader)->serve(*sounds, 2);
        const std::vector<std::pair<std::size_t, result::ErrorCode>> kRefused = {
            {0, code(assets::AssetError::DecodeFailed)},
            {2, code(audio::AudioError::BadSound)},
            {3, code(audio::AudioError::BadPlay)},
            {5, code(audio::AudioError::BadSound)}};
        RAWFRAME_EXPECT(std::ranges::equal(kServed.unread, kRefused, [](const auto& told, const auto& refused) {
            return told.first == refused.first && told.second.code() == refused.second;
        }));
        RAWFRAME_EXPECT((*loader)->serve(*sounds, 3).unread.empty() && (*loader)->clipStatistics().resident == 1);
    }
}

RAWFRAME_TEST(SoundsTakeTheirRoomInTheOrderTheyAreDeclared) {
    // Clip 1 takes 8 bytes decoded and clip 2 takes 24, of 28: the first sound
    // wants both and finds no room, the second fits, and the third does not. The
    // last streams, and takes none.
    Content content;
    for (int start = 0; start < 5; ++start) {
        auto loader = content.loader({{0xa1, declared({1, 2}, audio::Loading::Preload)},
                                      {0xa2, declared({2}, audio::Loading::Preload)},
                                      {0xa3, declared({1}, audio::Loading::Preload)},
                                      {0xa4, declared({1}, audio::Loading::Stream)}},
                                     28);
        RAWFRAME_EXPECT(loader.has_value());
        if (!loader.has_value()) {
            return;
        }
        RAWFRAME_EXPECT(settle(content, **loader));
        // Nothing was ever decoded that there is no room for.
        RAWFRAME_EXPECT((*loader)->clipStatistics().loads == 1 && (*loader)->clipStatistics().residentBytes == 24);
        const auto kMade = (*loader)->sounds(1);
        RAWFRAME_EXPECT(kMade.has_value() && kMade->size() == 4 && (*kMade)[0].second.clips[0] == nullptr &&
                        (*kMade)[1].second.clips[0] != nullptr && (*kMade)[2].second.clips[0] == nullptr &&
                        (*kMade)[3].second.cooked.size() == 1);
        auto mixer = *audio::Mixer::create(layout(), {});
        auto sounds = *audio::Sounds::create(*mixer, layout(), {});
        const Served kServed = (*loader)->serve(*sounds, 2);
        RAWFRAME_EXPECT(kServed.unread.size() == 2 && kServed.unread[0].first == 0 && kServed.unread[1].first == 2 &&
                        kServed.unread[1].second.code() == code(WorldAudioError::NoRoom));
    }
}

RAWFRAME_TEST(OnDemandSoundsAreReadWhenFirstWanted) {
    Content content;
    // Nothing on demand is asked for up front: not even a resource the
    // content lacks.
    auto loader = content.loader({{kHum, declared({1, 2}, audio::Loading::OnDemand)},
                                  {kClick, declared({3}, audio::Loading::OnDemand)},
                                  {0xa3, declared({9}, audio::Loading::OnDemand)},
                                  {0xa4, declared({1}, audio::Loading::Preload)}});
    RAWFRAME_EXPECT(loader.has_value());
    if (!loader.has_value()) {
        return;
    }
    SoundLoader& sounds = **loader;
    RAWFRAME_EXPECT(settle(content, sounds));
    const auto kMade = sounds.sounds(1);
    RAWFRAME_EXPECT(kMade.has_value() && kMade->size() == 4 && (*kMade)[0].second.clips.size() == 2 &&
                    (*kMade)[0].second.clips[0] == nullptr && (*kMade)[3].second.clips[0] != nullptr);
    RAWFRAME_EXPECT(sounds.arrivals(1).arrived.empty());

    // Wanted: both variants arrive, once; asking again asks for nothing.
    RAWFRAME_EXPECT(sounds.demand(0).has_value() && sounds.demand(0).has_value());
    RAWFRAME_EXPECT(sounds.demand(1).has_value());
    std::vector<Arrival> arrived;
    std::vector<std::size_t> failed;
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while ((arrived.size() < 2 || failed.empty()) && std::chrono::steady_clock::now() < kDeadline) {
        static_cast<void>(sounds.update(2));
        Arrivals each = sounds.arrivals(2);
        std::ranges::move(each.arrived, std::back_inserter(arrived));
        for (const auto& [kSound, kError] : each.failed) {
            RAWFRAME_EXPECT(kError.code() == code(assets::AssetError::DecodeFailed));
            failed.push_back(kSound);
        }
        content.pause();
    }
    RAWFRAME_EXPECT(arrived.size() == 2 && arrived[0].sound == 0 && arrived[0].variant == 0 &&
                    arrived[0].clip->frames() == 2 && arrived[1].variant == 1 && arrived[1].clip->frames() == 6);
    // The sound that is no clip fails, once.
    RAWFRAME_EXPECT(failed == std::vector<std::size_t>{1});
    const Arrivals kLater = sounds.arrivals(3);
    RAWFRAME_EXPECT(kLater.arrived.empty() && kLater.failed.empty());
    // A resource the content lacks is refused when wanted; a sound that is
    // not on demand is never asked for on demand.
    RAWFRAME_EXPECT(!sounds.demand(2).has_value() && !sounds.demand(3).has_value() && !sounds.demand(4).has_value());
}

RAWFRAME_TEST(AMixerHearsAnOnDemandSoundOnceServed) {
    Content content;
    auto loader = content.loader(
        {{kHum, declared({1, 2}, audio::Loading::OnDemand)}, {kClick, declared({3}, audio::Loading::OnDemand)}});
    RAWFRAME_EXPECT(loader.has_value() && settle(content, **loader));
    if (!loader.has_value()) {
        return;
    }
    auto mixer = *audio::Mixer::create(layout(), {});
    auto sounds = *audio::Sounds::create(*mixer, layout(), {});
    auto made = (*loader)->sounds(1);
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    for (auto& [kId, sound] : *made) {
        RAWFRAME_EXPECT(sounds->add(std::move(sound)).has_value());
    }
    // The first plays are missed; served frame by frame, the hum is heard
    // and the click, which is no clip, is named unread once.
    RAWFRAME_EXPECT(!sounds->play(0).has_value() && !sounds->play(1).has_value());
    std::vector<std::size_t> unread;
    bool heard = false;
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (std::uint64_t tick = 2; !heard && std::chrono::steady_clock::now() < kDeadline; ++tick) {
        static_cast<void>((*loader)->update(tick));
        for (const auto& [kSound, kError] : (*loader)->serve(*sounds, tick).unread) {
            unread.push_back(kSound);
        }
        heard = sounds->play(0).has_value();
        content.pause();
    }
    std::vector<float> out(4);
    mixer->render(out);
    RAWFRAME_EXPECT(heard && out[0] > 0.3F);
    // The click's failure may land after the hum is heard.
    for (std::uint64_t tick = 0; unread.empty() && std::chrono::steady_clock::now() < kDeadline; ++tick) {
        static_cast<void>((*loader)->update(100 + tick));
        for (const auto& [kSound, kError] : (*loader)->serve(*sounds, 100 + tick).unread) {
            unread.push_back(kSound);
        }
        content.pause();
    }
    RAWFRAME_EXPECT(unread == std::vector<std::size_t>{1} && !sounds->play(1).has_value() &&
                    (*loader)->serve(*sounds, 999).unread.empty());
}

RAWFRAME_TEST(AReloadedSoundPlaysItsNewRevision) {
    Content content;
    auto loader = content.loader(
        {{kHum, declared({1}, audio::Loading::Preload)}, {kClick, declared({2}, audio::Loading::Preload)}});
    RAWFRAME_EXPECT(loader.has_value() && settle(content, **loader));
    if (!loader.has_value()) {
        return;
    }
    auto mixer = *audio::Mixer::create(layout(), {});
    auto sounds = *audio::Sounds::create(*mixer, layout(), {});
    auto made = (*loader)->sounds(1);
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    for (auto& [kId, sound] : *made) {
        RAWFRAME_EXPECT(sounds->add(std::move(sound)).has_value());
    }
    const auto kFirst = [&mixer, &sounds](std::size_t sound) {
        RAWFRAME_EXPECT(sounds->play(sound).has_value());
        std::vector<float> out(4);
        mixer->render(out);
        return out[0];
    };
    const float kCentre = 1.0F / std::sqrt(2.0F);
    RAWFRAME_EXPECT(std::abs(kFirst(0) - (0.5F * kCentre)) < 1e-5F);

    // 1 now names file d; 2 names bytes that are no clip.
    content.entries[0] = entryOf(1, "d", waveOf(4, 0.125F));
    content.entries[1] = entryOf(2, "c", std::vector<std::byte>(16, std::byte{7}));
    content.publish(2);
    std::vector<std::size_t> reloaded;
    std::vector<std::size_t> notReloaded;
    const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (std::uint64_t tick = 2; reloaded.empty() && std::chrono::steady_clock::now() < kDeadline; ++tick) {
        static_cast<void>((*loader)->update(tick));
        Served served = (*loader)->serve(*sounds, tick);
        reloaded.insert(reloaded.end(), served.reloaded.begin(), served.reloaded.end());
        for (const auto& [kSound, kError] : served.notReloaded) {
            RAWFRAME_EXPECT(kError.code() == code(assets::AssetError::DecodeFailed));
            notReloaded.push_back(kSound);
        }
        content.pause();
    }
    RAWFRAME_EXPECT(reloaded == std::vector<std::size_t>{0} && notReloaded == std::vector<std::size_t>{1});
    // The next play of 1 is its new revision; 2 plays on as it was.
    std::vector<float> quiet(9'600);
    mixer->render(quiet);
    RAWFRAME_EXPECT(std::abs(kFirst(0) - (0.125F * kCentre)) < 1e-5F);
    mixer->render(quiet);
    RAWFRAME_EXPECT(std::abs(kFirst(1) - (0.25F * kCentre)) < 1e-5F);
}

RAWFRAME_TEST(AnIdleOnDemandSoundIsReleasedAndReadAgain) {
    Content content;
    auto loader = content.loader({{kHum, declared({1}, audio::Loading::OnDemand)}});
    RAWFRAME_EXPECT(loader.has_value() && settle(content, **loader));
    if (!loader.has_value()) {
        return;
    }
    auto mixer = *audio::Mixer::create(layout(), {});
    auto sounds = *audio::Sounds::create(*mixer, layout(), {.onDemandIdleSeconds = 0.5F});
    auto made = (*loader)->sounds(1);
    RAWFRAME_EXPECT(made.has_value());
    if (!made.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(sounds->add(std::move((*made)[0].second)).has_value());
    // Played until heard, served each frame.
    std::vector<float> out(96);
    const auto kPlayUntilHeard = [&](std::uint64_t first) {
        const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        for (std::uint64_t tick = first; std::chrono::steady_clock::now() < kDeadline; ++tick) {
            static_cast<void>((*loader)->update(tick));
            static_cast<void>((*loader)->serve(*sounds, tick));
            if (sounds->play(0).has_value()) {
                return true;
            }
            content.pause();
        }
        return false;
    };
    RAWFRAME_EXPECT(kPlayUntilHeard(2));
    // A second of nothing: let go, and its form is evictable.
    for (std::uint64_t tick = 100; tick < 200; ++tick) {
        mixer->render(out);
        sounds->update(0.01F);
        static_cast<void>((*loader)->update(tick));
        static_cast<void>((*loader)->serve(*sounds, tick));
    }
    RAWFRAME_EXPECT(sounds->statistics().idled == 1 && (*loader)->clipStatistics().evictable == 1 &&
                    (*loader)->clipStatistics().resident == 0);
    // Wanted again: asked for anew, and heard again.
    RAWFRAME_EXPECT(!sounds->play(0).has_value() && kPlayUntilHeard(300));
}

RAWFRAME_TEST(HeadphonesAreReadOnceAPlayerPutsThemOn) {
    Content content;
    const auto kOf = [&content](std::uint64_t resource) {
        return Headphones::create(*content.store,
                                  content.cpu,
                                  execution::OwnerId{1},
                                  content.root,
                                  content.clock,
                                  base::Bits128{.high = 0, .low = resource});
    };
    auto mixer = *audio::Mixer::create(layout(), {.rate = 44'100});
    // Updated for as long as nothing comes of it, ten seconds at the most.
    std::uint64_t tick = 0;
    const auto kPutOn = [&](Headphones& headphones) {
        const auto kDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        result::Status told;
        while (told.has_value() && !mixer->binaural() && std::chrono::steady_clock::now() < kDeadline) {
            told = headphones.update(*mixer, true, ++tick);
            content.pause();
        }
        return told;
    };
    // A set that does not read is told once.
    auto broken = *kOf(8);
    RAWFRAME_EXPECT(!kPutOn(*broken).has_value() && broken->update(*mixer, true, ++tick).has_value());
    // Loudspeakers ask for nothing, not even one that is not there.
    auto absent = *kOf(9);
    RAWFRAME_EXPECT(absent->update(*mixer, false, ++tick).has_value() &&
                    !absent->update(*mixer, true, ++tick).has_value() && !mixer->binaural());
    auto headphones = *kOf(7);
    RAWFRAME_EXPECT(kPutOn(*headphones).has_value() && mixer->binaural());
    RAWFRAME_EXPECT(headphones->update(*mixer, false, ++tick).has_value() && !mixer->binaural());
    RAWFRAME_EXPECT(headphones->update(*mixer, true, ++tick).has_value() && mixer->binaural());
}
