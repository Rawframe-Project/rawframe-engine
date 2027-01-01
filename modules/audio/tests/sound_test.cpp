// Sound declarations: the `audio.sound` documents read against a
// layout, every rule refused at its field, and the falloff presets as the
// curves they name.

#include "rawframe/audio/sound.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

Layout layout() {
    Layout made;
    made.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
    made.buses.push_back(Bus{.id = 0xa2, .name = "sfx", .role = Role::Sfx, .parent = 0});
    made.concurrency.push_back(ConcurrencySet{.name = "steps", .maximumInstances = 4});
    return made;
}

constexpr std::string_view kSound = R"({
  "kind": "audio.sound",
  "formatVersion": 1,
  "variants": [
    {
      "resource": "000000000000000000000000000000c1"
    },
    {
      "resource": "000000000000000000000000000000c2",
      "weight": 3
    }
  ],
  "selection": "random_no_immediate_repeat",
  "volume": {
    "minimum": -3,
    "maximum": 0
  },
  "pitch": {
    "minimum": 0.9375,
    "maximum": 1.0625
  },
  "parameters": [
    {
      "name": "speed",
      "value": 10
    },
    {
      "name": "effort",
      "value": 0
    }
  ],
  "drives": [
    {
      "parameter": "speed",
      "of": "gain",
      "curve": [
        {
          "value": 0,
          "result": 0
        },
        {
          "value": 20,
          "result": 1.5
        }
      ]
    },
    {
      "parameter": "effort",
      "of": "pitch",
      "curve": [
        {
          "value": -1,
          "result": 0.5
        },
        {
          "value": 1,
          "result": 2
        }
      ]
    }
  ],
  "loop": {
    "start": 0.5,
    "end": 1.25,
    "begin": "anywhere"
  },
  "bus": "00000000000000a2",
  "concurrency": "steps",
  "priority": 5,
  "attenuation": {
    "minimumDistance": 2,
    "maximumDistance": 40,
    "falloff": "linear",
    "noListener": "flat_fallback"
  },
  "virtualization": "track_position",
  "despawn": "fade_out"
}
)";

std::string with(std::string_view from, std::string_view to) {
    std::string text{kSound};
    const std::size_t kAt = text.find(from);
    RAWFRAME_EXPECT(kAt != std::string::npos);
    if (kAt != std::string::npos) {
        text.replace(kAt, from.size(), to);
    }
    return text;
}

std::pair<document::DocumentError, std::string> refusalOf(const std::string& text) {
    const auto kRead = readSound(text, layout());
    if (kRead.has_value()) {
        return {document::DocumentError{}, ""};
    }
    std::string where;
    for (const auto& field : kRead.error().context()) {
        if (field.key == "path" || field.key == "line") {
            where = field.value;
        }
    }
    return {static_cast<document::DocumentError>(kRead.error().code().value), where};
}

} // namespace

RAWFRAME_TEST(ASoundDeclarationReads) {
    const auto kRead = readSound(kSound, layout());
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    const SoundDeclaration& sound = *kRead;
    RAWFRAME_EXPECT(sound.variants.size() == 2 && sound.variants[0].weight == 1 && sound.variants[1].weight == 3 &&
                    sound.variants[1].resource.low == 0xc2);
    RAWFRAME_EXPECT(sound.selection == Selection::RandomNoImmediateRepeat && sound.volumeMinimum == -3 &&
                    sound.volumeMaximum == 0 && sound.pitchMinimum == 0.9375F && sound.pitchMaximum == 1.0625F);
    RAWFRAME_EXPECT(sound.loop && sound.loopStart == 0.5F && sound.loopEnd == 1.25F &&
                    sound.loopBegin == LoopBegin::Anywhere);
    // Its drives turn its parameters into gain and pitch, straight from point
    // to point, and hold their ends; what is not given, or no number, is as
    // the sound says.
    const float kNoNumber = std::numeric_limits<float>::quiet_NaN();
    RAWFRAME_EXPECT(driven(sound, Driven::Gain, {}) == 0.75F && driven(sound, Driven::Pitch, {}) == 1.25F);
    RAWFRAME_EXPECT(driven(sound, Driven::Gain, {.given = 1, .values = {90, -7}}) == 1.5F &&
                    driven(sound, Driven::Pitch, {.given = 1, .values = {90, -7}}) == 1.25F &&
                    driven(sound, Driven::Pitch, {.given = 9, .values = {90, -7}}) == 0.5F &&
                    driven(sound, Driven::Gain, {.given = 2, .values = {kNoNumber, 0}}) == 0.75F);
    // Points farther apart than a float holds, and drives that together pass
    // what one may give, up and down.
    SoundDeclaration far;
    far.parameters = {{.name = "far", .value = 1e38F}};
    far.drives = {{.curve = {{-3e38F, 0}, {3e38F, 3}}}};
    RAWFRAME_EXPECT(std::abs(driven(far, Driven::Gain, {}) - 2) < 1e-5F);
    for (const float kEach : {0.125F, 8.0F}) {
        far.drives.assign(8, {.of = Driven::Pitch, .curve = {{0, kEach}, {1, kEach}}});
        RAWFRAME_EXPECT(driven(far, Driven::Pitch, {}) == kEach);
    }
    RAWFRAME_EXPECT(sound.bus == 1 && sound.concurrency == 0 && sound.priority == 5);
    RAWFRAME_EXPECT(sound.attenuation.has_value() && sound.attenuation->minimumDistance == 2 &&
                    sound.attenuation->falloff == Falloff::Linear &&
                    sound.attenuation->noListener == NoListener::FlatFallback);
    RAWFRAME_EXPECT(sound.virtualization == Virtualization::TrackPosition && sound.despawn == Despawn::FadeOut);

    // The least a sound says: one variant and a bus; flat, not looping,
    // sequential, at unity.
    const auto kLeast = readSound(
        "{\n  \"kind\": \"audio.sound\",\n  \"formatVersion\": 1,\n  \"variants\": [\n    {\n      \"resource\": "
        "\"000000000000000000000000000000c3\"\n    }\n  ],\n  \"bus\": \"0000000000000001\"\n}\n",
        layout());
    RAWFRAME_EXPECT(kLeast.has_value() && !kLeast->loop && !kLeast->attenuation && kLeast->pitchMinimum == 1 &&
                    kLeast->selection == Selection::Sequential && kLeast->bus == 0 && !kLeast->concurrency &&
                    kLeast->loading == Loading::Preload);
    // Music streamed, looping whole.
    const auto kMusic = readSound(
        "{\n  \"kind\": \"audio.sound\",\n  \"formatVersion\": 1,\n  \"variants\": [\n    {\n      \"resource\": "
        "\"000000000000000000000000000000c4\"\n    }\n  ],\n  \"loop\": {},\n  \"bus\": \"0000000000000001\",\n  "
        "\"loading\": "
        "\"stream\"\n}\n",
        layout());
    RAWFRAME_EXPECT(kMusic.has_value() && kMusic->loop && !kMusic->loopStart && kMusic->loopBegin == LoopBegin::Start &&
                    kMusic->loading == Loading::Stream);
    // A rare sound read when first played, loop points and all.
    const auto kRare = readSound(
        "{\n  \"kind\": \"audio.sound\",\n  \"formatVersion\": 1,\n  \"variants\": [\n    {\n      \"resource\": "
        "\"000000000000000000000000000000c5\"\n    }\n  ],\n  \"loop\": {\n    \"start\": 0.5,\n    \"end\": 1\n  },\n "
        " \"bus\": "
        "\"0000000000000001\",\n  \"loading\": \"on_demand\"\n}\n",
        layout());
    RAWFRAME_EXPECT(kRare.has_value() && kRare->loopStart == 0.5F && kRare->loading == Loading::OnDemand);
}

RAWFRAME_TEST(EverySoundRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"audio.sound\"", "\"audio.mixer\"", DocumentError::Invalid, "$.kind"},
        {"\"000000000000000000000000000000c1\"", "\"grass.wav\"", DocumentError::Invalid, "$.variants[0].resource"},
        {"\"000000000000000000000000000000c1\"",
         "\"00000000000000000000000000000000\"",
         DocumentError::Invalid,
         "$.variants[0].resource"},
        {"\"weight\": 3", "\"weight\": 1", DocumentError::NotCanonical, "$.variants[1].weight"},
        {"\"weight\": 3", "\"weight\": 0", DocumentError::Invalid, "$.variants[1].weight"},
        {"\"random_no_immediate_repeat\"", "\"shuffle\"", DocumentError::Invalid, "$.selection"},
        {"\"minimum\": -3", "\"minimum\": 3", DocumentError::Invalid, "$.volume"},
        {"\"minimum\": -3", "\"minimum\": 0", DocumentError::NotCanonical, "$.volume"},
        {"\"minimum\": 0.9375", "\"minimum\": 0", DocumentError::Invalid, "$.pitch"},
        {"\"name\": \"effort\"", "\"name\": \"speed\"", DocumentError::Invalid, "$.parameters[1].name"},
        {"\"parameter\": \"speed\"", "\"parameter\": \"rain\"", DocumentError::Invalid, "$.drives[0].parameter"},
        {"\"of\": \"gain\"", "\"of\": \"pan\"", DocumentError::Invalid, "$.drives[0].of"},
        {"\"value\": 20", "\"value\": 0", DocumentError::Invalid, "$.drives[0].curve[1].value"},
        {"\"result\": 1.5", "\"result\": 4.5", DocumentError::Invalid, "$.drives[0].curve[1].result"},
        {"\"result\": 0.5", "\"result\": 0", DocumentError::Invalid, "$.drives[1].curve[0].result"},
        {"\"end\": 1.25", "\"end\": 0.25", DocumentError::Invalid, "$.loop"},
        {"\"00000000000000a2\"", "\"00000000000000a3\"", DocumentError::Invalid, "$.bus"},
        {"\"concurrency\": \"steps\"", "\"concurrency\": \"shots\"", DocumentError::Invalid, "$.concurrency"},
        {"\"priority\": 5", "\"priority\": 5000", DocumentError::Invalid, "$.priority"},
        // A stream loops whole, and this sound has loop points.
        {"\"priority\": 5,", "\"priority\": 5,\n  \"loading\": \"stream\",", DocumentError::Invalid, "$.loading"},
        {"\"priority\": 5,", "\"priority\": 5,\n  \"loading\": \"tape\",", DocumentError::Invalid, "$.loading"},
        {"\"priority\": 5,", "\"priority\": 5,\n  \"loading\": \"preload\",", DocumentError::NotCanonical, "$.loading"},
        {"\"maximumDistance\": 40", "\"maximumDistance\": 2", DocumentError::Invalid, "$.attenuation"},
        {"\"falloff\": \"linear\"", "\"falloff\": \"inverse\"", DocumentError::NotCanonical, "$.attenuation.falloff"},
        {"\"falloff\": \"linear\"", "\"falloff\": \"custom\"", DocumentError::Invalid, "$.attenuation.falloff"},
        {"\"virtualization\": \"track_position\"",
         "\"virtualization\": \"seek\"",
         DocumentError::Invalid,
         "$.virtualization"},
        {"\"despawn\": \"fade_out\"", "\"despawn\": \"stop\"", DocumentError::NotCanonical, "$.despawn"},
    };
    RAWFRAME_EXPECT(refusalOf(std::string{kSound}) == std::pair(DocumentError{}, std::string{}));
    for (const Case& each : kCases) {
        const auto kRefusal = refusalOf(with(each.from, each.to));
        RAWFRAME_EXPECT(kRefusal.first == each.error && kRefusal.second == each.where);
        if (kRefusal.first != each.error || kRefusal.second != each.where) {
            std::fprintf(stderr,
                         "  replacing %.*s: code %u at %s\n",
                         static_cast<int>(each.from.size()),
                         each.from.data(),
                         static_cast<unsigned>(kRefusal.first),
                         kRefusal.second.c_str());
        }
    }
}

RAWFRAME_TEST(FalloffsAreTheCurvesTheyName) {
    Attenuation attenuation{.minimumDistance = 2, .maximumDistance = 32};
    const auto kAt = [&attenuation](Falloff falloff, float distance) {
        attenuation.falloff = falloff;
        return attenuate(attenuation, distance);
    };
    for (const Falloff kFalloff : {Falloff::Inverse, Falloff::InverseSquare, Falloff::Linear, Falloff::Logarithmic}) {
        RAWFRAME_EXPECT(kAt(kFalloff, 0) == 1 && kAt(kFalloff, 2) == 1 && kAt(kFalloff, 32) == 0 &&
                        kAt(kFalloff, 100) == 0 && kAt(kFalloff, std::nanf("")) == 0);
        // Falling all the way.
        float last = 1;
        for (float distance = 2.5F; distance < 32; distance += 0.5F) {
            const float kGain = kAt(kFalloff, distance);
            RAWFRAME_EXPECT(kGain < last && kGain > 0);
            last = kGain;
        }
        // And it ends there without a step, however few decibels its law has come down.
        RAWFRAME_EXPECT(kAt(kFalloff, 31.99F) < 0.001F);
    }
    RAWFRAME_EXPECT(kAt(Falloff::Inverse, 8) == 0.25F && kAt(Falloff::InverseSquare, 8) == 0.0625F);
    // To three quarters of the way by the law, to the bit.
    RAWFRAME_EXPECT(kAt(Falloff::Inverse, 24) == 2.0F / 24.0F);
    RAWFRAME_EXPECT(kAt(Falloff::Linear, 17) == 0.5F && std::abs(kAt(Falloff::Logarithmic, 8) - 0.5F) < 1e-6F);
}

RAWFRAME_TEST(ACurveFalloffRunsFromPointToPoint) {
    // Full to five meters, a half at ten, a tenth at twenty, culled at thirty.
    const Attenuation kCurved{
        .minimumDistance = 2,
        .maximumDistance = 30,
        .falloff = Falloff::Curve,
        .curve = {{.distance = 5, .gain = 1}, {.distance = 10, .gain = 0.5F}, {.distance = 20, .gain = 0.1F}}};
    RAWFRAME_EXPECT(attenuate(kCurved, 1) == 1 && attenuate(kCurved, 4) == 1 && attenuate(kCurved, 10) == 0.5F);
    RAWFRAME_EXPECT(attenuate(kCurved, 7.5F) == 0.75F && std::abs(attenuate(kCurved, 15) - 0.3F) < 1e-6F);
    RAWFRAME_EXPECT(attenuate(kCurved, 25) == 0.1F && attenuate(kCurved, 30) == 0 &&
                    attenuate(kCurved, std::nanf("")) == 0);

    // Read from a sound: its points, a curve falloff's and only its.
    const auto kPoint = [](std::string_view distance, std::string_view gain) {
        return "      {\n        \"distance\": " + std::string{distance} + ",\n        \"gain\": " + std::string{gain} +
               "\n      }";
    };
    const auto kPoints = [](std::initializer_list<std::string> points) {
        std::string made = ",\n    \"curve\": [\n";
        bool first = true;
        for (const std::string& kEach : points) {
            made += (first ? "" : ",\n") + kEach;
            first = false;
        }
        return made + "\n    ]";
    };
    const auto kCurve = [](std::string_view falloff, std::string_view points) {
        return with("    \"falloff\": \"linear\",\n    \"noListener\": \"flat_fallback\"\n",
                    "    \"falloff\": \"" + std::string{falloff} + "\",\n    \"noListener\": \"flat_fallback\"" +
                        std::string{points} + "\n");
    };
    const std::string kTwo = kPoints({kPoint("5", "1"), kPoint("20", "0.25")});
    const auto kRead = readSound(kCurve("curve", kTwo), layout());
    RAWFRAME_EXPECT(kRead.has_value() && kRead->attenuation->falloff == Falloff::Curve &&
                    kRead->attenuation->curve.size() == 2 && kRead->attenuation->curve[1].gain == 0.25F);
    // Points without a curve falloff, a curve falloff without points, one
    // point, distances not rising or past the maximum, and a gain past one.
    for (const std::string& kRefused : {kCurve("linear", kTwo),
                                        kCurve("curve", ""),
                                        kCurve("curve", kPoints({kPoint("5", "1")})),
                                        kCurve("curve", kPoints({kPoint("20", "1"), kPoint("5", "0.5")})),
                                        kCurve("curve", kPoints({kPoint("5", "1"), kPoint("50", "0.5")})),
                                        kCurve("curve", kPoints({kPoint("5", "2"), kPoint("10", "0.5")}))}) {
        RAWFRAME_EXPECT(!readSound(kRefused, layout()).has_value());
    }
}

RAWFRAME_TEST(AConeDopplerAirAndOcclusionAreReadAndBounded) {
    const auto kAttenuation = [](std::string_view more) {
        return with("    \"noListener\": \"flat_fallback\"\n",
                    "    \"noListener\": \"flat_fallback\"" + std::string{more} + "\n");
    };
    const auto kCone = [](std::string_view inner, std::string_view outer, std::string_view gain) {
        return ",\n    \"cone\": {\n      \"innerDegrees\": " + std::string{inner} +
               ",\n      \"outerDegrees\": " + std::string{outer} + ",\n      \"outerGain\": " + std::string{gain} +
               "\n    }";
    };
    const auto kRead =
        readSound(kAttenuation(kCone("60", "120", "0.25") + ",\n    \"doppler\": 1,\n    \"air\": 0.5"), layout());
    RAWFRAME_EXPECT(kRead.has_value() && kRead->attenuation->cone.has_value() &&
                    kRead->attenuation->cone->outerDegrees == 120 && kRead->attenuation->doppler == 1 &&
                    kRead->attenuation->air == 0.5F);
    for (const std::string& kRefused : {kAttenuation(kCone("130", "120", "0.25")),
                                        kAttenuation(kCone("60", "400", "0.25")),
                                        kAttenuation(kCone("60", "120", "2")),
                                        kAttenuation(",\n    \"doppler\": 5"),
                                        kAttenuation(",\n    \"air\": 5"),
                                        kAttenuation(",\n    \"air\": -1")}) {
        RAWFRAME_EXPECT(!readSound(kRefused, layout()).has_value());
    }
    // Occlusion: by a volume with its radius, or a ray; a radius only with
    // a volume and within 0.01 to 100 m, and the default never written.
    const auto kOcclusion = [&kAttenuation](std::string_view method, std::string_view radius) {
        std::string more;
        if (!method.empty()) {
            more += ",\n    \"occlusion\": \"" + std::string{method} + "\"";
        }
        if (!radius.empty()) {
            more += ",\n    \"occlusionRadius\": " + std::string{radius};
        }
        return kAttenuation(more);
    };
    const auto kVolume = readSound(kOcclusion("volume", "0.5"), layout());
    RAWFRAME_EXPECT(kVolume.has_value() && kVolume->attenuation->occlusion == OcclusionMethod::Volume &&
                    kVolume->attenuation->occlusionRadius == 0.5F);
    const auto kRay = readSound(kOcclusion("ray", ""), layout());
    RAWFRAME_EXPECT(kRay.has_value() && kRay->attenuation->occlusion == OcclusionMethod::Ray);
    for (const std::string& kRefused : {kOcclusion("volume", ""),
                                        kOcclusion("ray", "0.5"),
                                        kOcclusion("", "0.5"),
                                        kOcclusion("volume", "0"),
                                        kOcclusion("volume", "101"),
                                        kOcclusion("none", ""),
                                        kOcclusion("wall", "")}) {
        RAWFRAME_EXPECT(!readSound(kRefused, layout()).has_value());
    }
    // The gains between: the whole cone's angle, a listener half of it off.
    const Cone kCone90{.innerDegrees = 60, .outerDegrees = 120, .outerGain = 0.25F};
    RAWFRAME_EXPECT(coneGain(kCone90, 0) == 1 && coneGain(kCone90, 30) == 1 && coneGain(kCone90, 60) == 0.25F &&
                    coneGain(kCone90, 45) == 0.625F && coneGain(kCone90, 180) == 0.25F);
    // Doppler held to a half and twice, nothing without it.
    RAWFRAME_EXPECT(dopplerPitch(0, 100, 100) == 1 && dopplerPitch(1, 0, 300) == 2 && dopplerPitch(1, -300, 0) == 0.5F);
}

RAWFRAME_TEST(HostileSoundsReadOnlyInTheirCanonicalText) {
    // A sound declaration comes with content a client fetched.
    const Layout kLayout = layout();
    const test::WrittenRun kRun = test::readOnlyAsWritten(
        kSound,
        "\"{}[],:.-0123456789abe_ \n",
        [&kLayout](std::string_view text) {
            return readSound(text, kLayout).transform([text](const SoundDeclaration&) {
                return std::string{text};
            });
        },
        [](const std::string& read) {
            return document::write(*document::parse(read));
        });
    RAWFRAME_EXPECT(kRun.read > 0 && kRun.differing == 0);
}
