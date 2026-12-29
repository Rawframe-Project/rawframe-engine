// Declared sounds playing: variants picked as declared, concurrency sets
// resolved by their rule, distance and pan from the listener, virtual
// instances that come back where they would be, streamed sounds playing
// as their preloaded selves, and on-demand sounds that miss their first
// play, ask for their variants, and are let go when idle.

#include "rawframe/audio/acoustic_scene.h"
#include "rawframe/audio/acoustics.h"
#include "rawframe/audio/errors.h"
#include "rawframe/audio/hrtf.h"
#include "rawframe/audio/sounds.h"
#include "rawframe/document/json.h"
#include "rawframe/test/files.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

constexpr std::size_t kSfx = 1;

Layout layout(Resolution resolution = Resolution::StopOldest) {
    Layout made;
    made.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
    made.buses.push_back(Bus{.id = 2, .name = "sfx", .role = Role::Sfx, .parent = 0});
    made.concurrency.push_back(ConcurrencySet{.name = "pair", .maximumInstances = 2, .resolution = resolution});
    return made;
}

/// A mono clip of one value, a second long at 48 kHz unless told.
std::shared_ptr<const Clip> clipOf(float value, std::size_t frames = 48'000) {
    auto clip = std::make_shared<Clip>();
    clip->samples.assign(frames, value);
    return clip;
}

LoadedSound declared(std::vector<float> values, SoundDeclaration declaration) {
    LoadedSound sound{.declaration = std::move(declaration), .clips = {}, .cooked = {}};
    for (const float kValue : values) {
        sound.declaration.variants.push_back(Variant{.resource = base::Bits128{.high = 0, .low = 1}});
        sound.clips.push_back(clipOf(kValue));
    }
    return sound;
}

/// What the mixer plays now, left and right, after a render.
std::pair<float, float> heard(Mixer& mixer) {
    std::vector<float> out(512);
    mixer.render(out);
    return {out[510], out[511]};
}

} // namespace

RAWFRAME_TEST(VariantsArePickedAsDeclared) {
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {.seed = 3});
    const std::size_t kSequential =
        *sounds->add(declared({0.1F, 0.2F, 0.3F}, SoundDeclaration{.selection = Selection::Sequential, .bus = kSfx}));
    std::vector<float> order;
    for (int play = 0; play < 4; ++play) {
        const auto kInstance = sounds->play(kSequential);
        RAWFRAME_EXPECT(kInstance.has_value());
        order.push_back(heard(*mixer).first);
        sounds->stop(*kInstance);
        static_cast<void>(heard(*mixer));
        sounds->update(0.02F);
    }
    const float kCentre = 1.0F / std::sqrt(2.0F);
    RAWFRAME_EXPECT(std::abs(order[0] - (0.1F * kCentre)) < 1e-5F && std::abs(order[2] - (0.3F * kCentre)) < 1e-5F &&
                    std::abs(order[3] - (0.1F * kCentre)) < 1e-5F);

    // Weighted and never the same twice running.
    auto choice =
        declared({0.1F, 0.2F}, SoundDeclaration{.selection = Selection::RandomNoImmediateRepeat, .bus = kSfx});
    choice.declaration.variants[1].weight = 9;
    const std::size_t kNoRepeat = *sounds->add(choice);
    float last = -1;
    for (int play = 0; play < 50; ++play) {
        const auto kInstance = sounds->play(kNoRepeat);
        const float kNow = heard(*mixer).first;
        RAWFRAME_EXPECT(std::abs(kNow - last) > 1e-6F);
        last = kNow;
        sounds->stop(*kInstance);
        static_cast<void>(heard(*mixer));
        sounds->update(0.02F);
    }
}

RAWFRAME_TEST(AFullConcurrencySetFollowsItsRule) {
    // Each as loud as its first parameter says, one where none is given.
    const auto kPlays = [](Resolution resolution,
                           std::vector<std::int32_t> priorities,
                           std::vector<float> distances,
                           std::vector<float> levels = {}) {
        auto mixer = *Mixer::create(layout(resolution), {});
        auto sounds = *Sounds::create(*mixer, layout(resolution), {});
        sounds->setListener(Listener{});
        std::vector<Instance> made;
        std::vector<bool> refused;
        for (std::size_t index = 0; index < priorities.size(); ++index) {
            SoundDeclaration declaration{.bus = kSfx, .concurrency = 0, .priority = priorities[index]};
            declaration.attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 100};
            declaration.parameters = {{.name = "level", .value = 1}};
            declaration.drives = {{.parameter = 0, .of = Driven::Gain, .curve = {{0, 0}, {1, 1}}}};
            const std::size_t kSound = *sounds->add(declared({0.1F}, declaration));
            const GivenParameters kGiven = levels.empty() ? GivenParameters{} : GivenParameters{1, {levels[index]}};
            const auto kPlay = sounds->play(kSound, Position{.x = distances[index]}, std::nullopt, kGiven);
            refused.push_back(!kPlay.has_value());
            made.push_back(kPlay.value_or(Instance{.slot = 999}));
        }
        std::vector<bool> alive;
        for (const Instance& instance : made) {
            alive.push_back(sounds->state(instance) == InstanceState::Playing);
        }
        return std::pair{alive, refused};
    };
    // Oldest out.
    RAWFRAME_EXPECT(kPlays(Resolution::StopOldest, {0, 0, 0}, {1, 1, 1}).first ==
                    std::vector<bool>({false, true, true}));
    // None in.
    const auto kPrevent = kPlays(Resolution::PreventNew, {0, 0, 0}, {1, 1, 1});
    RAWFRAME_EXPECT(kPrevent.first == std::vector<bool>({true, true, false}) && kPrevent.second[2]);
    // The farthest out, the newcomer too when it is the farthest.
    RAWFRAME_EXPECT(kPlays(Resolution::StopFarthestThenOldest, {0, 0, 0}, {5, 30, 10}).first ==
                    std::vector<bool>({true, false, true}));
    RAWFRAME_EXPECT(kPlays(Resolution::StopFarthestThenOldest, {0, 0, 0}, {5, 3, 50}).second[2]);
    // The lowest priority out; equals, the oldest.
    RAWFRAME_EXPECT(kPlays(Resolution::StopLowestPriorityThenOldest, {5, 1, 3}, {1, 1, 1}).first ==
                    std::vector<bool>({true, false, true}));
    RAWFRAME_EXPECT(kPlays(Resolution::StopLowestPriorityThenOldest, {2, 2, 2}, {1, 1, 1}).first ==
                    std::vector<bool>({false, true, true}));
    // The quietest out: the farther one here, as all fall the same way.
    RAWFRAME_EXPECT(kPlays(Resolution::StopQuietest, {0, 0, 0}, {40, 2, 20}).first ==
                    std::vector<bool>({false, true, true}));
    // Or a near one its parameter has made silent, the newcomer too.
    RAWFRAME_EXPECT(kPlays(Resolution::StopQuietest, {0, 0, 0}, {40, 2, 20}, {1, 0, 1}).first ==
                    std::vector<bool>({true, false, true}));
    RAWFRAME_EXPECT(kPlays(Resolution::StopQuietest, {0, 0, 0}, {40, 20, 2}, {1, 1, 0}).second[2]);
}

RAWFRAME_TEST(AConeAndDopplerShapeHowASpatialSoundIsHeard) {
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    SoundDeclaration declaration{.loop = true, .bus = kSfx, .virtualization = Virtualization::TrackPosition};
    declaration.attenuation = Attenuation{.minimumDistance = 1,
                                          .maximumDistance = 100,
                                          .falloff = Falloff::Linear,
                                          .cone = Cone{.innerDegrees = 60, .outerDegrees = 120, .outerGain = 0.25F},
                                          .doppler = 1,
                                          .air = 2};
    const std::size_t kSound = *sounds->add(declared({0.5F}, declaration));
    sounds->setListener(Listener{});
    // Ten meters to the listener's right, facing it, facing away, and 45
    // degrees off: the inner cone's full gain, the outer gain, and halfway.
    const auto kToward = *sounds->play(kSound, Position{.x = 10}, Position{.x = -1});
    const auto kAway = *sounds->play(kSound, Position{.x = 10}, Position{.x = 1});
    const auto kAside = *sounds->play(kSound, Position{.x = 10}, Position{.x = -1, .z = -1});
    sounds->update(0.01F);
    const float kDistance = 1.0F - (9.0F / 99.0F);
    RAWFRAME_EXPECT(std::abs(sounds->heardAs(kToward)->gain - kDistance) < 1e-5F);
    RAWFRAME_EXPECT(std::abs(sounds->heardAs(kAway)->gain - (kDistance * 0.25F)) < 1e-5F);
    RAWFRAME_EXPECT(std::abs(sounds->heardAs(kAside)->gain - (kDistance * 0.625F)) < 1e-4F);
    // Its air twice air's: its highs fade over twenty meters.
    RAWFRAME_EXPECT(sounds->heardAs(kToward)->airDistance == 20);
    // Closing on the listener at 34.3 m/s, a tenth of sound's speed: a
    // ninth higher; the others, still, unchanged.
    sounds->move(kToward, Position{.x = 10.0F - 0.343F});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(std::abs(sounds->heardAs(kToward)->pitch - (343.0F / (343.0F - 34.3F))) < 1e-3F);
    RAWFRAME_EXPECT(sounds->heardAs(kAway)->pitch == 1 && sounds->heardAs(kAside)->pitch == 1);
    // Held still again, the pitch comes back.
    sounds->update(0.01F);
    RAWFRAME_EXPECT(sounds->heardAs(kToward)->pitch == 1);
    // Both put nearer without going there, as told: no shift, and none back.
    sounds->move(kToward, Position{.x = 10.0F - 0.686F}, std::nullopt, Position{.x = -0.343F});
    sounds->setListener(Listener{.position = {.x = 0.343F}, .shifted = {.x = 0.343F}});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(std::abs(sounds->heardAs(kToward)->pitch - 1) < 1e-3F);
    sounds->setListener(Listener{.shifted = {.x = -0.343F}});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(std::abs(sounds->heardAs(kToward)->pitch - 1) < 1e-3F);
    // Put ninety meters off (a teleport, so no shift), then closing at
    // 500 m/s, past sound but below a teleport, a jet's speed: the shift held
    // at the clamp, twice, update after update.
    sounds->move(kToward, Position{.x = 90});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(sounds->heardAs(kToward)->pitch == 1);
    for (int update = 1; update <= 3; ++update) {
        sounds->move(kToward, Position{.x = 90.0F - (5.0F * static_cast<float>(update))});
        sounds->update(0.01F);
        RAWFRAME_EXPECT(sounds->heardAs(kToward)->pitch == 2);
    }
    sounds->move(kToward, Position{.x = 10});
    sounds->update(0.01F);
    sounds->update(0.01F);
    // Put a kilometer off in one update, a teleport, not a motion: no blip,
    // and none when the listener is put elsewhere either.
    sounds->move(kToward, Position{.x = 1000});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(sounds->heardAs(kToward)->pitch == 1);
    sounds->setListener(Listener{.position = {.x = 500}});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(sounds->heardAs(kToward)->pitch == 1);
    // An instance never played is heard as nothing.
    RAWFRAME_EXPECT(!sounds->heardAs(Instance{.slot = 1000, .generation = 1}).has_value());
}

RAWFRAME_TEST(AScenesWallsHideASoundAndLetThroughWhatTheirMaterialDoes) {
    // A wall four meters square across the way five meters ahead, of a
    // material that lets through a half of the lows, a quarter of the mids
    // and an eighth of the highs.
    const std::vector<Position> kCorners = {
        {.x = -2, .y = -2, .z = -5}, {.x = 2, .y = -2, .z = -5}, {.x = 2, .y = 2, .z = -5}, {.x = -2, .y = 2, .z = -5}};
    const std::vector<std::uint32_t> kIndices = {0, 1, 2, 0, 2, 3};
    const std::vector<std::uint32_t> kMaterials = {0, 0};
    const std::vector<AcousticMaterial> kWall = {AcousticMaterial{.transmission = {0.5F, 0.25F, 0.125F}}};
    const AcousticMesh kMesh{.vertices = kCorners, .indices = kIndices, .materials = kMaterials};
    auto scene = AcousticScene::create(std::span{&kMesh, 1}, kWall);
    RAWFRAME_EXPECT(scene.has_value() && (*scene)->triangles() == 2);
    if (!scene.has_value()) {
        return;
    }

    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    SoundDeclaration declaration{.loop = true, .bus = kSfx, .virtualization = Virtualization::TrackPosition};
    declaration.attenuation = Attenuation{
        .minimumDistance = 1, .maximumDistance = 101, .falloff = Falloff::Linear, .occlusion = OcclusionMethod::Ray};
    const std::size_t kSound = *sounds->add(declared({0.5F}, declaration));
    SoundDeclaration wide = declaration;
    wide.attenuation->occlusion = OcclusionMethod::Volume;
    wide.attenuation->occlusionRadius = 1;
    const std::size_t kWide = *sounds->add(declared({0.5F}, wide));
    SoundDeclaration open = declaration;
    open.attenuation->occlusion = OcclusionMethod::None;
    const std::size_t kOpen = *sounds->add(declared({0.5F}, open));
    sounds->setListener(Listener{});
    sounds->setScene(std::move(*scene));

    // Behind the wall: hidden whole and heard through it from its first
    // block, over which it rises. A constant is all low, so it comes through at about the lows'
    // half: Maul Audio's band equalizer meets the three bands' targets by a
    // fit, and the mids' quarter lifts the lowest frequencies a little, to
    // 0.534 (measured).
    const auto kBehind = *sounds->play(kSound, Position{.z = -10});
    const auto kHidden = sounds->heardAs(kBehind)->occlusion;
    RAWFRAME_EXPECT(kHidden.hidden == 1 && (kHidden.transmission == std::array{0.5F, 0.25F, 0.125F}));
    const float kThroughWall = 0.534F * 0.5F * (1.0F - (9.0F / 100.0F)) / std::numbers::sqrt2_v<float>;
    RAWFRAME_EXPECT(heard(*mixer).first < kThroughWall + 0.01F);
    const auto [kLeft, kRight] = heard(*mixer);
    RAWFRAME_EXPECT(std::abs(kLeft - kThroughWall) < 1e-3F && std::abs(kRight - kThroughWall) < 1e-3F);
    // A sound without occlusion is heard clear through it.
    const auto kThrough = *sounds->play(kOpen, Position{.z = -10});
    RAWFRAME_EXPECT(sounds->heardAs(kThrough)->occlusion.hidden == 0);
    sounds->stop(kThrough);
    // At the wall's edge, behind it and out again by turns of 10 ms, it is
    // heard as neither. A play beside it does not move it on.
    for (int turn = 0; turn < 20; ++turn) {
        sounds->move(kBehind, Position{.x = turn % 2 == 0 ? 10.0F : 0.0F, .z = -10});
        sounds->update(0.01F);
        sounds->stop(*sounds->play(kSound, Position{.x = 10, .z = -10}));
        RAWFRAME_EXPECT(sounds->heardAs(kBehind)->occlusion.hidden > 0.85F);
    }
    // Moved out for good: heard through the wall less and less, and clear
    // after a tenth of a second.
    sounds->move(kBehind, Position{.x = 10, .z = -10});
    sounds->update(0.05F);
    const auto kLeaving = sounds->heardAs(kBehind)->occlusion;
    RAWFRAME_EXPECT(std::abs(kLeaving.hidden - 0.5F) < 1e-3F &&
                    (kLeaving.transmission == std::array{0.5F, 0.25F, 0.125F}));
    sounds->update(0.06F);
    RAWFRAME_EXPECT(sounds->heardAs(kBehind)->occlusion.hidden == 0);
    // A volume whose middle is behind the wall's edge is partly hidden.
    const auto kEdge = *sounds->play(kWide, Position{.x = 3.5F, .z = -10});
    const float kPartly = sounds->heardAs(kEdge)->occlusion.hidden;
    RAWFRAME_EXPECT(kPartly > 0 && kPartly < 1);
    // Back behind it, then the scene taken away: every path clear.
    sounds->move(kBehind, Position{.z = -10});
    sounds->update(0.1F);
    RAWFRAME_EXPECT(sounds->heardAs(kBehind)->occlusion.hidden == 1);
    sounds->setScene(nullptr);
    sounds->update(0.1F);
    RAWFRAME_EXPECT(sounds->heardAs(kBehind)->occlusion.hidden == 0 && sounds->heardAs(kEdge)->occlusion.hidden == 0);
}

RAWFRAME_TEST(AnAcousticSceneRefusesMeshesAndMaterialsOutOfShape) {
    const std::vector<Position> kCorners = {{.x = 0}, {.x = 1}, {.y = 1}};
    const std::vector<std::uint32_t> kIndices = {0, 1, 2};
    const std::vector<std::uint32_t> kMaterials = {0};
    const std::vector<AcousticMaterial> kOne = {AcousticMaterial{.transmission = {0, 0, 0}}};
    const auto kRefused = [](const AcousticMesh& mesh, std::span<const AcousticMaterial> materials) {
        auto made = AcousticScene::create(std::span{&mesh, 1}, materials);
        return !made.has_value() && made.error().code() == code(AudioError::BadScene);
    };
    const AcousticMesh kGood{.vertices = kCorners, .indices = kIndices, .materials = kMaterials};
    RAWFRAME_EXPECT(AcousticScene::create(std::span{&kGood, 1}, kOne).has_value());
    // Indices not three a triangle, a vertex the mesh lacks, a material a
    // triangle short, and a material the scene lacks.
    const std::vector<std::uint32_t> kFour = {0, 1, 2, 0};
    const std::vector<std::uint32_t> kPast = {0, 1, 3};
    const std::vector<std::uint32_t> kNoMaterial;
    const std::vector<std::uint32_t> kOther = {1};
    RAWFRAME_EXPECT(kRefused({.vertices = kCorners, .indices = kFour, .materials = kMaterials}, kOne));
    RAWFRAME_EXPECT(kRefused({.vertices = kCorners, .indices = kPast, .materials = kMaterials}, kOne));
    RAWFRAME_EXPECT(kRefused({.vertices = kCorners, .indices = kIndices, .materials = kNoMaterial}, kOne));
    RAWFRAME_EXPECT(kRefused({.vertices = kCorners, .indices = kIndices, .materials = kOther}, kOne));
    // A vertex not finite, and materials outside nought to one or too many.
    const std::vector<Position> kNaN = {{.x = std::numeric_limits<float>::quiet_NaN()}, {.x = 1}, {.y = 1}};
    RAWFRAME_EXPECT(kRefused({.vertices = kNaN, .indices = kIndices, .materials = kMaterials}, kOne));
    const std::vector<AcousticMaterial> kAbove = {AcousticMaterial{.transmission = {0, 1.5F, 0}}};
    const std::vector<AcousticMaterial> kNaNMaterial = {
        AcousticMaterial{.transmission = {0, 0, std::numeric_limits<float>::quiet_NaN()}}};
    const std::vector<AcousticMaterial> kMany(kMaximumAcousticMaterials + 1);
    RAWFRAME_EXPECT(kRefused(kGood, kAbove) && kRefused(kGood, kNaNMaterial) && kRefused(kGood, kMany));
    // No meshes at all is a scene that hides nothing.
    auto empty = AcousticScene::create({}, {});
    RAWFRAME_EXPECT(empty.has_value() && (*empty)->triangles() == 0);
}

RAWFRAME_TEST(AnAcousticsDocumentDeclaresItsMaterials) {
    constexpr std::string_view kWalls = R"({
  "kind": "audio.acoustics",
  "formatVersion": 1,
  "materials": [
    {
      "id": "6f2a91c4d3b0e857",
      "transmission": [
        0.1,
        0.03,
        0.01
      ]
    },
    {
      "id": "0b7e5d12a9c3f461",
      "transmission": [
        0.5,
        0.4,
        0
      ]
    }
  ]
}
)";
    const auto kRead = readAcoustics(kWalls);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->size() == 2 && (*kRead)[0].id == 0x6f2a91c4d3b0e857U &&
                    ((*kRead)[1].material.transmission == std::array{0.5F, 0.4F, 0.0F}));
    // Refused: no materials, an identity of nought, one used twice, two
    // bands, a share past one, and another kind.
    const auto kWith = [&kWalls](std::string_view from, std::string_view to) {
        std::string text{kWalls};
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    const std::string kNone = R"({
  "kind": "audio.acoustics",
  "formatVersion": 1,
  "materials": []
}
)";
    for (const std::string& kRefused : {kNone,
                                        kWith("6f2a91c4d3b0e857", "0000000000000000"),
                                        kWith("0b7e5d12a9c3f461", "6f2a91c4d3b0e857"),
                                        kWith("        0.4,\n        0\n", "        0.4\n"),
                                        kWith("0.03", "1.5"),
                                        kWith("audio.acoustics", "audio.mixer")}) {
        RAWFRAME_EXPECT(!readAcoustics(kRefused).has_value());
    }
    // Comes with content a client fetched: only its canonical text reads.
    const test::WrittenRun kRun = test::readOnlyAsWritten(
        kWalls,
        "\"{}[],:.-0123456789abe_ \n",
        [](std::string_view text) {
            return readAcoustics(text).transform([text](const std::vector<DeclaredMaterial>&) {
                return std::string{text};
            });
        },
        [](const std::string& read) {
            return document::write(*document::parse(read));
        });
    RAWFRAME_EXPECT(kRun.read > 0 && kRun.differing == 0);
}

RAWFRAME_TEST(SpatialSoundsFadeWithDistanceAndPanToTheirSide) {
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    SoundDeclaration declaration{.loop = true, .bus = kSfx, .virtualization = Virtualization::TrackPosition};
    declaration.attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 21, .falloff = Falloff::Linear};
    const std::size_t kSound = *sounds->add(declared({0.5F}, declaration));
    // No listener yet: silent, as declared, which it is by going virtual.
    const auto kPlay = *sounds->play(kSound, Position{.x = 11});
    RAWFRAME_EXPECT(heard(*mixer) == std::pair(0.0F, 0.0F) && sounds->state(kPlay) == InstanceState::Virtual);
    // Ten meters to the right, halfway down a linear falloff: all on the
    // right at half level.
    sounds->setListener(Listener{});
    sounds->update(0.01F);
    static_cast<void>(heard(*mixer));
    auto [left, right] = heard(*mixer);
    RAWFRAME_EXPECT(std::abs(right - 0.25F) < 1e-4F && std::abs(left) < 1e-4F);
    // Out of range: virtual, no voice; back in range: playing again.
    sounds->move(kPlay, Position{.x = 0, .y = 0, .z = -30});
    sounds->update(0.01F);
    RAWFRAME_EXPECT(sounds->state(kPlay) == InstanceState::Virtual && sounds->statistics().virtualized == 2);
    // Its voice fades out over 50 ms and is gone.
    for (int frame = 0; frame < 12; ++frame) {
        static_cast<void>(heard(*mixer));
        sounds->update(0.01F);
    }
    RAWFRAME_EXPECT(heard(*mixer) == std::pair(0.0F, 0.0F));
    sounds->move(kPlay, Position{.x = -1});
    sounds->update(0.01F);
    std::tie(left, right) = heard(*mixer);
    RAWFRAME_EXPECT(sounds->state(kPlay) == InstanceState::Playing && sounds->statistics().revived == 2 &&
                    std::abs(left - 0.5F) < 1e-4F);

    // Without virtualization, out of range is the end of it.
    SoundDeclaration once = declaration;
    once.virtualization = Virtualization::Disabled;
    const std::size_t kOnce = *sounds->add(declared({0.5F}, once));
    RAWFRAME_EXPECT(!sounds->play(kOnce, Position{.x = 50}).has_value());
    const auto kCulled = *sounds->play(kOnce, Position{.x = 5});
    sounds->move(kCulled, Position{.x = 50});
    sounds->update(0.01F);
    static_cast<void>(heard(*mixer));
    sounds->update(0.01F);
    RAWFRAME_EXPECT(sounds->state(kCulled) == InstanceState::Finished && sounds->statistics().culled == 1);
}

RAWFRAME_TEST(ABinauralMixerHearsASoundFromWhereTheListenerHasIt) {
    const std::string kRead = test::readFile(RAWFRAME_HRTF_SET);
    const auto kSet = Hrtf::load(std::as_bytes(std::span{kRead.data(), kRead.size()}), 48'000);
    RAWFRAME_EXPECT(kSet.has_value());
    if (!kSet.has_value()) {
        return;
    }
    auto mixer = *Mixer::create(layout(), {.hrtf = *kSet});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    // A 1 kHz tone, looped, five meters to the listener's right.
    auto tone = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < 48'000; ++frame) {
        tone->samples.push_back(
            0.5F * std::sin(2.0F * std::numbers::pi_v<float> * 1'000.0F * static_cast<float>(frame) / 48'000.0F));
    }
    SoundDeclaration declaration{.loop = true, .bus = kSfx, .virtualization = Virtualization::TrackPosition};
    declaration.attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 21, .falloff = Falloff::Linear};
    declaration.variants.push_back(Variant{.resource = base::Bits128{.high = 0, .low = 1}});
    const std::size_t kSound =
        *sounds->add(LoadedSound{.declaration = std::move(declaration), .clips = {tone}, .cooked = {}});
    sounds->setListener(Listener{});
    RAWFRAME_EXPECT(sounds->play(kSound, Position{.x = 5}).has_value());
    const auto kEars = [&mixer, &sounds] {
        sounds->update(0.01F);
        std::vector<float> out(16'384);
        mixer->render(out);
        float left = 0;
        float right = 0;
        for (std::size_t frame = 4'096; frame < 8'192; ++frame) {
            left += out[frame * 2] * out[frame * 2];
            right += out[(frame * 2) + 1] * out[(frame * 2) + 1];
        }
        return std::pair{std::sqrt(left / 4'096.0F), std::sqrt(right / 4'096.0F)};
    };
    // Measured, each held to -50 dB as the mixer's own: on the right, the
    // right ear 6.2 dB above the left at the distance's 0.8 (less than two
    // meters off, where the head's near field parts the ears more).
    const auto kHeld = [](std::pair<float, float> ears, float left, float right) {
        return std::abs(ears.first - left) <= left * 0.0032F && std::abs(ears.second - right) <= right * 0.0032F;
    };
    RAWFRAME_EXPECT(kHeld(kEars(), 0.157118F, 0.319467F));
    // The listener turned half round: the same tone is on its left.
    sounds->setListener(Listener{.right = {.x = -1, .y = 0, .z = 0}, .forward = {.x = 0, .y = 0, .z = 1}});
    static_cast<void>(kEars());
    RAWFRAME_EXPECT(kHeld(kEars(), 0.323478F, 0.163299F));
}

RAWFRAME_TEST(TheLouderSoundHasTheVoice) {
    // Eighteen voices: sixteen heard, two for those that come and go.
    auto mixer = *Mixer::create(layout(), {.voices = 18});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    const auto kAdd = [&sounds](float decibels, bool loop, std::int32_t priority) {
        return *sounds->add(declared(
            {0.01F},
            {.volumeMinimum = decibels, .volumeMaximum = decibels, .loop = loop, .bus = kSfx, .priority = priority}));
    };
    const std::size_t kWheel = kAdd(-20, true, 0);
    const std::size_t kWhistle = kAdd(0, false, 0);
    const std::size_t kStep = kAdd(-18, false, 0);
    const std::size_t kVoice = kAdd(-40, false, 1);
    const auto kFrame = [&] {
        std::vector<float> out(960);
        mixer->render(out);
        sounds->update(0.01F);
    };
    // A hundred endless sounds: sixteen are heard, the others wait, and no voice
    // changes hands while nothing moves.
    std::vector<Instance> wheels;
    for (int wheel = 0; wheel < 100; ++wheel) {
        wheels.push_back(*sounds->play(kWheel));
    }
    const auto kPlaying = [&] {
        return std::ranges::count_if(wheels, [&](Instance each) {
            return sounds->state(each) == InstanceState::Playing;
        });
    };
    for (int frame = 0; frame < 20; ++frame) {
        kFrame();
    }
    RAWFRAME_EXPECT(kPlaying() == 16 && sounds->statistics().waited == 84 && sounds->statistics().yielded == 0);
    // A louder one is heard at once, from its first sample. One a little louder is
    // not, and is lost; one of a higher priority is, however quiet.
    const auto kLoud = sounds->play(kWhistle);
    RAWFRAME_EXPECT(kLoud.has_value() && sounds->state(*kLoud) == InstanceState::Playing && kPlaying() == 15);
    RAWFRAME_EXPECT(!sounds->play(kStep).has_value() && sounds->statistics().unvoiced == 1);
    const auto kSaid = sounds->play(kVoice);
    RAWFRAME_EXPECT(kSaid.has_value() && sounds->state(*kSaid) == InstanceState::Playing && kPlaying() == 14);
    for (int frame = 0; frame < 20; ++frame) {
        kFrame();
    }
    RAWFRAME_EXPECT(sounds->statistics().yielded == 2);
    // Many at once, more than there are voices free: each is heard, none refused.
    std::vector<Instance> loud;
    for (int each = 0; each < 6; ++each) {
        loud.push_back(*sounds->play(kWhistle));
    }
    for (int frame = 0; frame < 12; ++frame) {
        kFrame();
    }
    RAWFRAME_EXPECT(std::ranges::all_of(loud, [&](Instance each) {
        return sounds->state(each) == InstanceState::Playing;
    }));
    RAWFRAME_EXPECT(sounds->statistics().unvoiced == 1);
    // They end, and as many wheels are heard as before.
    for (int frame = 0; frame < 130; ++frame) {
        kFrame();
    }
    RAWFRAME_EXPECT(kPlaying() == 16);
}

RAWFRAME_TEST(AVoiceChangesHandsOnceAsASoundGrows) {
    // Sixteen endless sounds are heard, and a seventeenth grows from the quietest to
    // the loudest: it takes one voice, and who gave it up does not get another.
    auto mixer = *Mixer::create(layout(), {.voices = 18});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    const std::size_t kWheel = *sounds->add(declared({0.01F}, {.loop = true, .bus = kSfx}));
    std::vector<Instance> wheels;
    for (int wheel = 0; wheel < 17; ++wheel) {
        wheels.push_back(*sounds->play(kWheel));
        sounds->setLevel(wheels.back(), wheel == 16 ? -12.0F : static_cast<float>(-wheel) * 0.1F);
    }
    for (int frame = 0; frame < 100; ++frame) {
        sounds->setLevel(wheels.back(), std::min(-12.0F + (static_cast<float>(frame) * 0.5F), 12.0F));
        std::vector<float> out(960);
        mixer->render(out);
        sounds->update(0.01F);
    }
    RAWFRAME_EXPECT(sounds->state(wheels[16]) == InstanceState::Playing &&
                    sounds->state(wheels[15]) == InstanceState::Virtual);
    RAWFRAME_EXPECT(sounds->statistics().yielded == 1 && sounds->statistics().revived == 1);
}

RAWFRAME_TEST(WhereAllPlacesAreTakenWhoWaitsLastGivesItsOwn) {
    auto mixer = *Mixer::create(layout(), {.voices = 2});
    auto sounds = *Sounds::create(*mixer, layout(), {.maximumInstances = 4});
    const std::size_t kWheel = *sounds->add(declared({0.01F}, {.loop = true, .bus = kSfx}));
    const std::size_t kStep = *sounds->add(declared({0.01F}, {.bus = kSfx}));
    const std::size_t kVoice =
        *sounds->add(declared({0.01F}, {.volumeMinimum = -40, .volumeMaximum = -40, .bus = kSfx, .priority = 1}));
    std::vector<Instance> wheels;
    for (int wheel = 0; wheel < 4; ++wheel) {
        wheels.push_back(*sounds->play(kWheel));
    }
    // One no louder is refused, and told; one of a higher priority is heard.
    RAWFRAME_EXPECT(!sounds->play(kStep).has_value() && sounds->statistics().crowded == 1 &&
                    sounds->statistics().unvoiced == 1);
    const auto kSaid = sounds->play(kVoice);
    RAWFRAME_EXPECT(kSaid.has_value() && sounds->state(wheels[3]) == InstanceState::Finished);
    for (int frame = 0; frame < 10; ++frame) {
        std::vector<float> out(960);
        mixer->render(out);
        sounds->update(0.01F);
    }
    RAWFRAME_EXPECT(kSaid.has_value() && sounds->state(*kSaid) == InstanceState::Playing &&
                    sounds->statistics().crowded == 1);
}

RAWFRAME_TEST(ASoundThatWaitedComesInAsDeclaredOrIsCountedLost) {
    auto rising = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < 48'000; ++frame) {
        rising->samples.push_back(static_cast<float>(frame) / 48'000.0F);
    }
    const auto kFrame = [](Mixer& mixer, Sounds& sounds) {
        std::vector<float> out(960);
        mixer.render(out);
        sounds.update(0.01F);
        return out[958];
    };
    // Half a second behind a louder sound: one comes in where it would be, one from
    // its beginning, and the third is over before a voice is free.
    for (const auto& [kHow, kWait, kFrom, kTo] : {std::tuple{Virtualization::TrackPosition, 50, 0.35F, 0.40F},
                                                  std::tuple{Virtualization::Restart, 50, 0.0F, 0.05F},
                                                  std::tuple{Virtualization::TrackPosition, 110, 0.0F, 0.0F}}) {
        auto mixer = *Mixer::create(layout(), {.voices = 1});
        auto sounds = *Sounds::create(*mixer, layout(), {});
        const std::size_t kLoud = *sounds->add(declared({0.0F}, {.loop = true, .bus = kSfx, .priority = 1}));
        LoadedSound waits{.declaration = {.variants = {Variant{}}, .bus = kSfx, .virtualization = kHow},
                          .clips = {rising},
                          .cooked = {}};
        const std::size_t kWaits = *sounds->add(std::move(waits));
        const auto kFirst = *sounds->play(kLoud);
        const auto kSecond = *sounds->play(kWaits);
        for (int frame = 0; frame < kWait; ++frame) {
            static_cast<void>(kFrame(*mixer, *sounds));
        }
        sounds->stop(kFirst);
        float last = 0;
        for (int frame = 0; frame < 3; ++frame) {
            last = kFrame(*mixer, *sounds);
        }
        const bool kLost = kWait > 100;
        RAWFRAME_EXPECT(last >= kFrom && last <= kTo &&
                        sounds->state(kSecond) == (kLost ? InstanceState::Finished : InstanceState::Playing));
        RAWFRAME_EXPECT(sounds->statistics().waited == 1 && sounds->statistics().unvoiced == (kLost ? 1 : 0) &&
                        sounds->statistics().unvoicedPriority == 0);
    }
    // One that takes the only voice begins from its first sample once the other has
    // faded, and is not cut by what the fade took.
    auto mixer = *Mixer::create(layout(), {.voices = 1});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    const std::size_t kHum = *sounds->add(declared({0.0F}, {.loop = true, .bus = kSfx}));
    LoadedSound signal{
        .declaration = {.variants = {Variant{}}, .bus = kSfx, .priority = 1}, .clips = {rising}, .cooked = {}};
    const std::size_t kSignal = *sounds->add(std::move(signal));
    RAWFRAME_EXPECT(sounds->play(kHum).has_value());
    static_cast<void>(kFrame(*mixer, *sounds));
    RAWFRAME_EXPECT(sounds->play(kSignal).has_value());
    float last = 0;
    for (int frame = 0; frame < 10; ++frame) {
        last = kFrame(*mixer, *sounds);
    }
    RAWFRAME_EXPECT(last > 0.01F && last < 0.05F);
}

RAWFRAME_TEST(AStemHeldForAVoiceComesInInStep) {
    auto rising = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < 48'000; ++frame) {
        rising->samples.push_back(static_cast<float>(frame) / 48'000.0F);
    }
    // The only voice fades for 50 ms, 2,400 frames, and an update comes each 480: the
    // stem's frame is past by then, or about then, or still to come.
    for (const std::uint64_t kAhead : {0, 960, 2'200, 2'700, 4'800}) {
        auto mixer = *Mixer::create(layout(), {.voices = 1});
        auto sounds = *Sounds::create(*mixer, layout(), {});
        const std::size_t kHum = *sounds->add(declared({0.0F}, {.loop = true, .bus = kSfx}));
        const std::size_t kStem = *sounds->add(
            LoadedSound{.declaration = {.variants = {Variant{}}, .bus = kSfx}, .clips = {rising}, .cooked = {}});
        RAWFRAME_EXPECT(sounds->play(kHum).has_value());
        const auto kFrame = [&] {
            std::vector<float> out(960);
            mixer->render(out);
            sounds->update(0.01F);
            return out[958];
        };
        static_cast<void>(kFrame());
        const std::uint64_t kOn = mixer->clock() + kAhead;
        RAWFRAME_EXPECT(
            sounds->play(kStem, std::nullopt, std::nullopt, {}, Begin{.on = kAhead == 0 ? 0 : kOn, .keepsTime = true})
                .has_value());
        float last = 0;
        for (int frame = 0; frame < 15; ++frame) {
            last = kFrame();
        }
        const float kIn = static_cast<float>(mixer->clock() - 1 - kOn) / 48'000.0F;
        RAWFRAME_EXPECT(std::abs(last - (kIn / std::sqrt(2.0F))) < 1e-4F);
    }
}

RAWFRAME_TEST(ALongFrameIsNoTimeOfWhatBeginsInIt) {
    // Sounds are played and then the update is told the seconds since the last one,
    // which are over before they began: 0.12 s here.
    auto mixer = *Mixer::create(layout(), {.voices = 2});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    const std::size_t kHum = *sounds->add(declared({0.0F}, {.loop = true, .bus = kSfx}));
    const std::size_t kSignal = *sounds->add(declared({0.0F}, {.bus = kSfx, .priority = 1}));
    auto brief = std::make_shared<Clip>();
    brief->samples.assign(4'800, 0.0F);
    const std::size_t kBrief = *sounds->add(LoadedSound{
        .declaration = {.variants = {Variant{}}, .bus = kSfx, .virtualization = Virtualization::TrackPosition},
        .clips = {brief},
        .cooked = {}});
    const auto kFrame = [&](float seconds) {
        std::vector<float> out(static_cast<std::size_t>(seconds * 48'000.0F) * 2);
        mixer->render(out);
        sounds->update(seconds);
    };
    for (int hum = 0; hum < 2; ++hum) {
        RAWFRAME_EXPECT(sounds->play(kHum).has_value());
    }
    kFrame(0.01F);
    // One takes a voice that fades first, and one a tenth of a second long waits.
    const auto kHeld = *sounds->play(kSignal);
    const auto kWaits = *sounds->play(kBrief);
    sounds->update(0.12F);
    RAWFRAME_EXPECT(sounds->state(kHeld) == InstanceState::Virtual && sounds->state(kWaits) == InstanceState::Virtual);
    for (int frame = 0; frame < 8; ++frame) {
        kFrame(0.01F);
    }
    RAWFRAME_EXPECT(sounds->state(kHeld) == InstanceState::Playing && sounds->statistics().unvoiced == 0);
    for (int frame = 0; frame < 4; ++frame) {
        kFrame(0.01F);
    }
    RAWFRAME_EXPECT(sounds->state(kWaits) == InstanceState::Finished && sounds->statistics().unvoiced == 1);
}

RAWFRAME_TEST(WhatFadesForLongHoldsNoVoiceFromWhatMustBeHeard) {
    // Eighteen voices, sixteen heard, and five of those end over a quarter of a
    // second while others wait, or all of them do, as when a World is left: sounds
    // with a priority are heard all the same.
    for (const std::size_t kEnd : {5, 30}) {
        auto mixer = *Mixer::create(layout(), {.voices = 18});
        auto sounds = *Sounds::create(*mixer, layout(), {});
        const std::size_t kWheel = *sounds->add(declared({0.01F}, {.loop = true, .bus = kSfx}));
        const std::size_t kSignal =
            *sounds->add(declared({0.01F}, {.volumeMinimum = -40, .volumeMaximum = -40, .bus = kSfx, .priority = 1}));
        std::vector<Instance> wheels;
        for (int wheel = 0; wheel < 30; ++wheel) {
            wheels.push_back(*sounds->play(kWheel));
        }
        const auto kFrame = [&] {
            std::vector<float> out(960);
            mixer->render(out);
            sounds->update(0.01F);
        };
        kFrame();
        for (std::size_t wheel = 0; wheel < kEnd; ++wheel) {
            sounds->stop(wheels[wheel], 0.25F);
        }
        kFrame();
        std::vector<Instance> signals;
        for (int each = 0; each < 4; ++each) {
            signals.push_back(*sounds->play(kSignal));
        }
        for (int frame = 0; frame < 8; ++frame) {
            kFrame();
        }
        RAWFRAME_EXPECT(std::ranges::all_of(signals, [&](Instance each) {
            return sounds->state(each) == InstanceState::Playing;
        }));
        RAWFRAME_EXPECT(sounds->statistics().unvoiced == 0);
    }
}

RAWFRAME_TEST(AnInstanceWithoutAVoiceWaitsVirtual) {
    auto mixer = *Mixer::create(layout(), {.voices = 1});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    SoundDeclaration declaration{.bus = kSfx, .virtualization = Virtualization::TrackPosition};
    const std::size_t kSound = *sounds->add(declared({0.25F}, declaration));
    SoundDeclaration flat = declaration;
    flat.virtualization = Virtualization::Disabled;
    const std::size_t kFlat = *sounds->add(declared({0.25F}, flat));
    const auto kFirst = *sounds->play(kSound);
    // No voice: the one that may go virtual does; the other is refused.
    const auto kSecond = *sounds->play(kSound);
    RAWFRAME_EXPECT(sounds->state(kSecond) == InstanceState::Virtual);
    const auto kRefused = sounds->play(kFlat);
    RAWFRAME_EXPECT(!kRefused.has_value() && kRefused.error().code() == code(AudioError::NoVoice));
    // The first stops; the second comes back, a tenth of a second in.
    sounds->stop(kFirst);
    static_cast<void>(heard(*mixer));
    sounds->update(0.1F);
    RAWFRAME_EXPECT(sounds->state(kFirst) == InstanceState::Finished &&
                    sounds->state(kSecond) == InstanceState::Playing && sounds->statistics().revived == 1);
    // A second-long clip, a tenth already gone: it ends before a full
    // second more of updates.
    for (int frame = 0; frame < 100 && sounds->state(kSecond) != InstanceState::Finished; ++frame) {
        std::vector<float> out(960);
        mixer->render(out);
        sounds->update(0.01F);
    }
    RAWFRAME_EXPECT(sounds->state(kSecond) == InstanceState::Finished);
}

namespace {

std::shared_ptr<const std::vector<std::byte>> cookedFixture() {
    const std::string kRead = test::readFile(std::string{RAWFRAME_AUDIO_DATA} + "tones.rfopus");
    auto bytes = std::make_shared<std::vector<std::byte>>(kRead.size());
    std::ranges::transform(kRead, bytes->begin(), [](char each) {
        return static_cast<std::byte>(each);
    });
    return bytes;
}

/// What a sound declared as `declaration` plays over `frames` frames, from
/// its variant held as `loading` asks.
std::vector<float> playedAs(Loading loading, SoundDeclaration declaration, std::size_t frames) {
    Streamer streamer;
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {.streamer = &streamer});
    declaration.loading = loading;
    declaration.variants = {Variant{.resource = base::Bits128{.high = 0, .low = 2}}};
    LoadedSound sound{.declaration = declaration, .clips = {}, .cooked = {}};
    if (loading == Loading::Stream) {
        sound.cooked.push_back(cookedFixture());
    } else {
        sound.clips.push_back(std::make_shared<const Clip>(*decodeCookedOpus(*cookedFixture())));
    }
    const std::size_t kSound = *sounds->add(std::move(sound));
    static_cast<void>(sounds->play(kSound));
    std::vector<float> out(frames * 2);
    for (std::size_t at = 0; at < frames; at += 256) {
        sounds->update(256.0F / 48'000.0F);
        mixer->render(std::span{out}.subspan(at * 2, std::min<std::size_t>(256, frames - at) * 2));
    }
    return out;
}

} // namespace

RAWFRAME_TEST(ALoopThatBeginsAwayFromNoughtRisesAndAnAttackIsKept) {
    for (const bool kLoop : {true, false}) {
        auto mixer = *Mixer::create(layout(), {});
        auto sounds = *Sounds::create(*mixer, layout(), {});
        const std::size_t kSound = *sounds->add(declared({0.5F}, {.loop = kLoop, .bus = kSfx}));
        RAWFRAME_EXPECT(sounds->play(kSound).has_value());
        std::vector<float> out(512);
        mixer->render(out);
        RAWFRAME_EXPECT(kLoop ? out[0] == 0 : out[0] > 0.3F);
        RAWFRAME_EXPECT(out[510] > 0.3F);
    }
}

RAWFRAME_TEST(PlaysOfALoopMayEachBeginAnywhereInIt) {
    // A wave that tells where in it one is, looped over its second half.
    auto rising = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < 48'000; ++frame) {
        rising->samples.push_back(static_cast<float>(frame) / 48'000.0F);
    }
    LoadedSound sound{.declaration =
                          SoundDeclaration{.variants = {Variant{}},
                                           .loop = true,
                                           .loopStart = 0.5F,
                                           .loopEnd = 1.0F,
                                           .loopBegin = LoopBegin::Anywhere,
                                           .bus = kSfx,
                                           .attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 10},
                                           .virtualization = Virtualization::Restart},
                      .clips = {rising},
                      .cooked = {}};
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {.seed = 3});
    const std::size_t kSound = *sounds->add(sound);
    // Played in range, and out of it, where a sound that starts over begins once
    // the listener comes to it.
    for (const bool kNear : {true, false}) {
        std::vector<float> places;
        for (int play = 0; play < 8; ++play) {
            sounds->setListener(Listener{.position = {.x = kNear ? 0.0F : 100.0F, .y = 0, .z = 0}});
            const auto kInstance = sounds->play(kSound, Position{});
            sounds->setListener(Listener{});
            sounds->update(0.001F);
            std::vector<float> out(512);
            mixer->render(out);
            // It rises from silence, wherever in its wave it begins.
            RAWFRAME_EXPECT(out[0] == 0);
            places.push_back(heard(*mixer).first * std::sqrt(2.0F));
            sounds->stop(*kInstance);
            static_cast<void>(heard(*mixer));
            sounds->update(0.02F);
        }
        std::ranges::sort(places);
        RAWFRAME_EXPECT(places.front() > 0.49F && places.back() < 1.0F && places.back() - places.front() > 0.2F &&
                        std::ranges::adjacent_find(places) == places.end());
    }
}

RAWFRAME_TEST(AStreamedSoundPlaysAsItsPreloadedSelf) {
    const SoundDeclaration kOnce{.bus = kSfx};
    RAWFRAME_EXPECT(playedAs(Loading::Stream, kOnce, 80'000) == playedAs(Loading::Preload, kOnce, 80'000));
    const SoundDeclaration kLooped{.loop = true, .bus = kSfx};
    RAWFRAME_EXPECT(playedAs(Loading::Stream, kLooped, 160'000) == playedAs(Loading::Preload, kLooped, 160'000));

    const SoundDeclaration kWithin{.loop = true, .loopBegin = LoopBegin::Anywhere, .bus = kSfx};
    // From the same place in it, but for what the decoder had not yet heard.
    RAWFRAME_EXPECT(std::ranges::equal(playedAs(Loading::Stream, kWithin, 80'000),
                                       playedAs(Loading::Preload, kWithin, 80'000),
                                       [](float streamed, float preloaded) {
                                           return std::abs(streamed - preloaded) < 0.01F;
                                       }));

    // Streamed sounds need a streamer, and cooked variants.
    auto mixer = *Mixer::create(layout(), {});
    auto unstreamed = *Sounds::create(*mixer, layout(), {});
    LoadedSound streamed{.declaration = SoundDeclaration{.bus = kSfx, .loading = Loading::Stream},
                         .clips = {},
                         .cooked = {cookedFixture()}};
    streamed.declaration.variants = {Variant{.resource = base::Bits128{.high = 0, .low = 2}}};
    RAWFRAME_EXPECT(!unstreamed->add(streamed).has_value());
    Streamer streamer;
    auto withStreamer = *Sounds::create(*mixer, layout(), {.streamer = &streamer});
    const auto kStreamed = withStreamer->add(streamed);
    RAWFRAME_EXPECT(kStreamed.has_value());
    // A new revision of its cooked bytes is taken if it opens as a stream,
    // never a clip; bytes that are no stream leave the old one.
    RAWFRAME_EXPECT(withStreamer->supplyCooked(*kStreamed, 0, cookedFixture()).has_value());
    RAWFRAME_EXPECT(!withStreamer->supplyCooked(*kStreamed, 0, std::make_shared<const std::vector<std::byte>>(8)));
    RAWFRAME_EXPECT(!withStreamer->supply(*kStreamed, 0, clipOf(0.5F)).has_value());
    RAWFRAME_EXPECT(withStreamer->play(*kStreamed).has_value());
    streamed.clips.push_back(clipOf(0.5F));
    RAWFRAME_EXPECT(!withStreamer->add(streamed).has_value());
}

namespace {

/// A spatial sound, held as `loading` asks, heard near, then out of range
/// for half a second (virtual), then near again: what the last 0.2 s hold.
std::vector<float> revivedAs(Loading loading) {
    Streamer streamer;
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {.streamer = &streamer});
    SoundDeclaration declaration{.bus = kSfx,
                                 .loading = loading,
                                 .attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 10},
                                 .virtualization = Virtualization::TrackPosition};
    declaration.variants = {Variant{.resource = base::Bits128{.high = 0, .low = 2}}};
    LoadedSound sound{.declaration = declaration, .clips = {}, .cooked = {}};
    if (loading == Loading::Stream) {
        sound.cooked.push_back(cookedFixture());
    } else {
        sound.clips.push_back(std::make_shared<const Clip>(*decodeCookedOpus(*cookedFixture())));
    }
    const std::size_t kSound = *sounds->add(std::move(sound));
    sounds->setListener(Listener{});
    const auto kInstance = sounds->play(kSound, Position{});
    std::vector<float> out(512);
    const auto kRun = [&](std::size_t blocks) {
        for (std::size_t block = 0; block < blocks; ++block) {
            sounds->update(256.0F / 48'000.0F);
            mixer->render(out);
        }
    };
    kRun(20);
    sounds->setListener(Listener{.position = {.x = 100, .y = 0, .z = 0}});
    kRun(94);
    RAWFRAME_EXPECT(kInstance.has_value() && sounds->state(*kInstance) == InstanceState::Virtual);
    sounds->setListener(Listener{});
    kRun(2);
    RAWFRAME_EXPECT(kInstance.has_value() && sounds->state(*kInstance) == InstanceState::Playing);
    std::vector<float> after;
    for (int block = 0; block < 37; ++block) {
        sounds->update(256.0F / 48'000.0F);
        mixer->render(out);
        after.insert(after.end(), out.begin(), out.end());
    }
    return after;
}

} // namespace

RAWFRAME_TEST(AVirtualSoundKeepsTheTimeItsBusDrivesItBy) {
    // Each frame of the wave says where it is, in seconds; one is a second long.
    auto wave = std::make_shared<Clip>();
    for (std::size_t frame = 0; frame < 48'000; ++frame) {
        wave->samples.push_back(static_cast<float>(frame) / 48'000.0F);
    }
    // Half a second out of hearing at half the pitch, then as long at `later`: where it
    // is as it comes back, or below nought where it is over.
    const auto kBack = [&wave](float later) {
        auto mixer = *Mixer::create(layout(), {});
        auto sounds = *Sounds::create(*mixer, layout(), {});
        SoundDeclaration declaration{.bus = kSfx, .virtualization = Virtualization::TrackPosition};
        declaration.attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 21, .falloff = Falloff::Linear};
        LoadedSound sound = declared({0}, declaration);
        sound.clips[0] = wave;
        const std::size_t kSound = *sounds->add(std::move(sound));
        sounds->setListener(Listener{});
        // Driven through the bus above its own.
        mixer->setBusDrive(0, 0, 0.5F);
        sounds->update(0);
        const auto kPlay = *sounds->play(kSound, Position{.x = 50});
        std::vector<float> out(960);
        for (int frame = 0; frame < 100; ++frame) {
            mixer->render(out);
            // The bus's pitch as it will be: what is behind it was at the one before.
            if (frame == 49) {
                mixer->setBusDrive(0, 0, later);
            }
            sounds->update(0.01F);
        }
        sounds->move(kPlay, Position{.x = 1});
        sounds->update(0);
        mixer->render(out);
        // The last frame, once it has risen, less what it went on in this.
        return sounds->state(kPlay) == InstanceState::Playing ? out[959] - (479.0F / 48'000.0F * later) : -1.0F;
    };
    RAWFRAME_EXPECT(std::abs(kBack(0.5F) - 0.5F) < 0.001F);
    RAWFRAME_EXPECT(std::abs(kBack(1) - 0.75F) < 0.001F);
    RAWFRAME_EXPECT(kBack(2) < 0);
}

RAWFRAME_TEST(AVirtualStreamComesBackWhereItWouldBe) {
    const std::vector<float> kStreamed = revivedAs(Loading::Stream);
    const std::vector<float> kPreloaded = revivedAs(Loading::Preload);
    double signal = 0;
    double error = 0;
    for (std::size_t index = 0; index < kPreloaded.size(); ++index) {
        signal += static_cast<double>(kPreloaded[index]) * kPreloaded[index];
        error += static_cast<double>(kStreamed[index] - kPreloaded[index]) * (kStreamed[index] - kPreloaded[index]);
    }
    RAWFRAME_EXPECT(signal > 0 && 10.0 * std::log10(error / signal) < -50);
}

RAWFRAME_TEST(AnOnDemandSoundAsksForItsVariantsOnceAndPlaysWhenTheyAreIn) {
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    LoadedSound rare = declared({0.1F, 0.3F}, SoundDeclaration{.bus = kSfx, .loading = Loading::OnDemand});
    rare.clips = {nullptr, nullptr};
    const std::size_t kRare = *sounds->add(std::move(rare));
    RAWFRAME_EXPECT(sounds->takeWanted().empty());
    // Missed, and asked for once however often it is played.
    for (int play = 0; play < 3; ++play) {
        const auto kMissed = sounds->play(kRare);
        RAWFRAME_EXPECT(!kMissed.has_value() && kMissed.error().code() == code(AudioError::NotLoaded));
    }
    RAWFRAME_EXPECT(sounds->takeWanted() == std::vector<std::size_t>{kRare} && sounds->takeWanted().empty());
    RAWFRAME_EXPECT(sounds->statistics().notLoaded == 3);
    // Half in is not in.
    RAWFRAME_EXPECT(sounds->supply(kRare, 0, clipOf(0.1F)).has_value());
    RAWFRAME_EXPECT(!sounds->play(kRare).has_value());
    // A variant that is no clip, one out of range, and cooked bytes for a
    // sound that does not stream are refused.
    RAWFRAME_EXPECT(!sounds->supply(kRare, 1, clipOf(0.3F, 0)).has_value());
    RAWFRAME_EXPECT(!sounds->supply(kRare, 2, clipOf(0.3F)).has_value());
    RAWFRAME_EXPECT(!sounds->supplyCooked(kRare, 0, nullptr).has_value());
    // All in: it plays its variants in sequence, and is never asked for
    // again.
    RAWFRAME_EXPECT(sounds->supply(kRare, 1, clipOf(0.3F)).has_value());
    const float kCentre = 1.0F / std::sqrt(2.0F);
    RAWFRAME_EXPECT(sounds->play(kRare).has_value());
    RAWFRAME_EXPECT(std::abs(heard(*mixer).first - (0.1F * kCentre)) < 1e-5F);
    RAWFRAME_EXPECT(sounds->play(kRare).has_value());
    RAWFRAME_EXPECT(std::abs(heard(*mixer).first - (0.4F * kCentre)) < 1e-5F);
    RAWFRAME_EXPECT(sounds->takeWanted().empty() && sounds->statistics().notLoaded == 4);
}

RAWFRAME_TEST(AReplacedVariantPlaysFromTheNextPlayOn) {
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {});
    const std::size_t kSound = *sounds->add(declared({0.2F}, SoundDeclaration{.bus = kSfx}));
    const float kCentre = 1.0F / std::sqrt(2.0F);
    RAWFRAME_EXPECT(sounds->play(kSound).has_value());
    RAWFRAME_EXPECT(std::abs(heard(*mixer).first - (0.2F * kCentre)) < 1e-5F);
    // A new revision: the play under way finishes on the old one, the next
    // is the new one.
    RAWFRAME_EXPECT(sounds->supply(kSound, 0, clipOf(0.05F)).has_value());
    RAWFRAME_EXPECT(std::abs(heard(*mixer).first - (0.2F * kCentre)) < 1e-5F);
    RAWFRAME_EXPECT(sounds->play(kSound).has_value());
    RAWFRAME_EXPECT(std::abs(heard(*mixer).first - (0.25F * kCentre)) < 1e-5F);
    // An empty revision is refused and the last good one stays.
    RAWFRAME_EXPECT(!sounds->supply(kSound, 0, clipOf(0.3F, 0)).has_value());
    RAWFRAME_EXPECT(sounds->play(kSound).has_value());
    RAWFRAME_EXPECT(std::abs(heard(*mixer).first - (0.3F * kCentre)) < 1e-5F);
}

RAWFRAME_TEST(AnIdleOnDemandSoundIsLetGoAndAskedForAgain) {
    auto mixer = *Mixer::create(layout(), {});
    auto sounds = *Sounds::create(*mixer, layout(), {.onDemandIdleSeconds = 1});
    LoadedSound rare = declared({0.1F}, SoundDeclaration{.bus = kSfx, .loading = Loading::OnDemand});
    rare.clips = {nullptr};
    const std::size_t kRare = *sounds->add(std::move(rare));
    LoadedSound hum = declared({0.2F}, SoundDeclaration{.loop = true, .bus = kSfx, .loading = Loading::OnDemand});
    hum.clips = {nullptr};
    const std::size_t kHum = *sounds->add(std::move(hum));
    RAWFRAME_EXPECT(sounds->supply(kRare, 0, clipOf(0.1F, 4'800)).has_value());
    RAWFRAME_EXPECT(sounds->supply(kHum, 0, clipOf(0.2F)).has_value());
    // The rare one plays its tenth of a second; the hum loops on.
    RAWFRAME_EXPECT(sounds->play(kRare).has_value() && sounds->play(kHum).has_value());
    std::vector<float> out(960);
    for (int frame = 0; frame < 50; ++frame) {
        mixer->render(out);
        sounds->update(0.01F);
    }
    // Half a second: not yet idle long enough.
    RAWFRAME_EXPECT(sounds->takeIdle().empty() && sounds->play(kRare).has_value());
    for (int frame = 0; frame < 120; ++frame) {
        mixer->render(out);
        sounds->update(0.01F);
    }
    // Idle past a second since its last play ended: let go, and asked for
    // again when next played. The looping hum is never idle.
    RAWFRAME_EXPECT(sounds->takeIdle() == std::vector<std::size_t>{kRare} && sounds->takeIdle().empty());
    RAWFRAME_EXPECT(sounds->statistics().idled == 1);
    const auto kMissed = sounds->play(kRare);
    RAWFRAME_EXPECT(!kMissed.has_value() && kMissed.error().code() == code(AudioError::NotLoaded));
    RAWFRAME_EXPECT(sounds->takeWanted() == std::vector<std::size_t>{kRare});
    RAWFRAME_EXPECT(sounds->supply(kRare, 0, clipOf(0.1F, 4'800)).has_value() && sounds->play(kRare).has_value());
}
