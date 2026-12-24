// Visual effect documents: one of every part is read as it is written,
// every rule is refused at its field, and what a hostile edit leaves
// readable is still canonical.

#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"
#include "rawframe/vfx/vfx.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

using namespace rawframe;
using namespace rawframe::vfx;

namespace {

constexpr std::string_view kSteam = R"({
  "kind": "particles.vfx",
  "formatVersion": 1,
  "warmup": 2.5,
  "parameters": [
    {
      "name": "throttle",
      "value": 1
    }
  ],
  "emitters": [
    {
      "name": "puffs",
      "material": "00000000000000a1",
      "capacity": 512,
      "rate": 40,
      "rateOverLoop": [
        {
          "time": 0,
          "value": 2
        },
        {
          "time": 1,
          "value": 0.5
        }
      ],
      "ratePerMeter": 2,
      "stretch": 1.5,
      "rateOverStretch": [
        {
          "time": 0,
          "value": 3
        },
        {
          "time": 0.5
        }
      ],
      "rateParameter": "throttle",
      "bursts": [
        {
          "time": 0.5,
          "minimum": 4,
          "maximum": 8,
          "cycles": 0,
          "interval": 0.25
        }
      ],
      "delay": 0.1,
      "duration": 2,
      "loops": 3,
      "lifetime": {
        "minimum": 4,
        "maximum": 6
      },
      "shape": {
        "kind": "cone",
        "length": 1,
        "angle": 0.3
      },
      "spread": 0.1,
      "speed": {
        "minimum": 6,
        "maximum": 8,
        "parameter": "throttle"
      },
      "inherit": 0.3,
      "gravity": [
        0,
        0.5,
        0
      ],
      "drag": 0.8,
      "forces": [
        {
          "kind": "game_wind",
          "strength": 0.5
        },
        {
          "kind": "turbulence",
          "world": true,
          "strength": 2,
          "strengthParameter": "throttle",
          "frequency": 0.4,
          "octaves": 3
        }
      ],
      "collision": {
        "bounce": 0.2,
        "colliders": [
          {
            "kind": "plane",
            "world": true
          }
        ]
      },
      "size": 0.5,
      "sizeOverLife": [
        {
          "time": 0,
          "value": 1
        },
        {
          "time": 1,
          "value": 6
        }
      ],
      "brightness": 4,
      "brightnessParameter": "throttle",
      "colorOverLife": [
        {
          "time": 0,
          "brightness": 2.5
        },
        {
          "time": 1,
          "color": "ffffff00"
        }
      ],
      "flipbook": {
        "columns": 4,
        "rows": 4
      },
      "wear": {
        "from": 0.1,
        "after": 0.5,
        "scale": 4
      },
      "subsurfaceWeight": 0.4,
      "thickness": 12
    },
    {
      "name": "drops",
      "capacity": 64,
      "from": {
        "emitter": "puffs",
        "event": "collision",
        "minimum": 1,
        "maximum": 2,
        "inherit": 0.5
      },
      "lifetime": 0.5,
      "heading": "outward",
      "speed": 1
    }
  ]
}
)";

/// The document with its first `from` made `to`.
std::string with(std::string_view from, std::string_view to) {
    std::string text{kSteam};
    const std::size_t kAt = text.find(from);
    RAWFRAME_EXPECT(kAt != std::string::npos);
    if (kAt != std::string::npos) {
        text.replace(kAt, from.size(), to);
    }
    return text;
}

} // namespace

RAWFRAME_TEST(AVfxIsReadAsItIsWritten) {
    const auto kRead = readVfx(kSteam);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    RAWFRAME_EXPECT(kRead->warmup == 2.5F && kRead->parameters.size() == 1 && kRead->emitters.size() == 2);
    const Emitter& kPuffs = kRead->emitters[0];
    RAWFRAME_EXPECT(kPuffs.material == 0xa1 && kPuffs.capacity == 512 && !kPuffs.attached);
    RAWFRAME_EXPECT(kPuffs.rate == 40 && kPuffs.ratePerMeter == 2 && kPuffs.rateParameter == 0U);
    RAWFRAME_EXPECT(kPuffs.rateOverLoop == (std::vector<Key>{{.time = 0, .value = 2}, {.time = 1, .value = 0.5F}}));
    RAWFRAME_EXPECT(kPuffs.stretch == 1.5F && kPuffs.rateOverStretch.size() == 2 &&
                    kPuffs.rateOverStretch[0].value == 3);
    RAWFRAME_EXPECT(kPuffs.bursts.size() == 1 && kPuffs.bursts[0].cycles == 0 && kPuffs.bursts[0].maximum == 8);
    RAWFRAME_EXPECT(kPuffs.lifetime.minimum == 4 && kPuffs.lifetime.maximum == 6 && kPuffs.loops == 3);
    RAWFRAME_EXPECT(kPuffs.shape.kind == ShapeKind::Cone && kPuffs.shape.depth == 1);
    RAWFRAME_EXPECT(kPuffs.speed.maximum == 8 && kPuffs.speed.parameter == 0U);
    RAWFRAME_EXPECT(kPuffs.gravity == (Vector{0, 0.5F, 0}) && kPuffs.heading == Heading::Way);
    RAWFRAME_EXPECT(kPuffs.forces.size() == 2 && kPuffs.forces[0].kind == ForceKind::GameWind &&
                    kPuffs.forces[1].world && kPuffs.forces[1].octaves == 3 && kPuffs.forces[1].strength == 2 &&
                    kPuffs.forces[1].strengthParameter == 0U && !kPuffs.forces[0].strengthParameter.has_value());
    RAWFRAME_EXPECT(kPuffs.collision.has_value() && kPuffs.collision->colliders.size() == 1);
    RAWFRAME_EXPECT(kPuffs.sizeOverLife.size() == 2 && kPuffs.colorOverLife[1].color == 0xFFFFFF00);
    RAWFRAME_EXPECT(kPuffs.brightness == 4 && kPuffs.colorOverLife[0].brightness == 2.5F &&
                    kPuffs.colorOverLife[1].brightness == 1 && kPuffs.brightnessParameter == 0U);
    RAWFRAME_EXPECT(kPuffs.columns == 4 && kPuffs.cycles == 1);
    RAWFRAME_EXPECT(kPuffs.subsurfaceWeight == 0.4F && kPuffs.thickness == 12);
    // The least a page gives is taken as it stands there.
    RAWFRAME_EXPECT(vfx::readVfx(with("\"thickness\": 12", "\"thickness\": 0.1")).has_value());
    RAWFRAME_EXPECT(kPuffs.wear == (Wear{.from = 0.1F, .to = 1, .after = 0.5F, .scale = 4}));
    RAWFRAME_EXPECT(kPuffs.wear->at(0.5F) == 0.1F && kPuffs.wear->at(0.75F) == 0.55F && kPuffs.wear->at(1) == 1);
    // At the one end it wears away from its birth on, at the other never.
    RAWFRAME_EXPECT((Wear{.from = 0.5F, .to = 1, .after = 0, .scale = 1}.at(0.5F) == 0.75F) &&
                    (Wear{.from = 0.5F, .to = 1, .after = 1, .scale = 1}.at(1) == 0.5F));
    const Emitter& kDrops = kRead->emitters[1];
    RAWFRAME_EXPECT(kDrops.from.has_value() && kDrops.from->emitter == 0 && kDrops.from->event == Event::Collision);
    RAWFRAME_EXPECT(kDrops.lifetime == (Drawn{.minimum = 0.5F, .maximum = 0.5F, .parameter = std::nullopt}));
}

RAWFRAME_TEST(ARuleBrokenIsRefusedAtItsField) {
    // Each edit, and the field that is named.
    const std::pair<std::string, std::string_view> kEdits[] = {
        {with("\"formatVersion\": 1", "\"formatVersion\": 2"), "formatVersion"},
        {with("\"warmup\": 2.5", "\"warmup\": 31"), "$.warmup"},
        {with("\"name\": \"throttle\"", "\"name\": \"Throttle\""), "$.parameters[0].name"},
        {with("\"name\": \"drops\"", "\"name\": \"puffs\""), "$.emitters[1].name"},
        {with("00000000000000a1", "0000000000000000"), "$.emitters[0].material"},
        {with("\"capacity\": 512", "\"capacity\": 65537"), "$.emitters[0].capacity"},
        {with("\"rateParameter\": \"throttle\"", "\"rateParameter\": \"brake\""), "$.emitters[0].rateParameter"},
        {with("\"maximum\": 8,\n          \"cycles\"", "\"maximum\": 3,\n          \"cycles\""),
         "$.emitters[0].bursts[0].maximum"},
        {with("      \"duration\": 2,\n", ""), "$.emitters[0].rateOverLoop"},
        {with("\"lifetime\": 0.5", "\"loops\": 2,\n      \"lifetime\": 0.5"), "$.emitters[1].loops"},
        {with("\"minimum\": 4,\n        \"maximum\": 6", "\"minimum\": 6,\n        \"maximum\": 4"),
         "$.emitters[0].lifetime"},
        {with("\"minimum\": 4,\n        \"maximum\": 6", "\"minimum\": 4,\n        \"maximum\": 4"),
         "$.emitters[0].lifetime"},
        {with("      \"lifetime\": 0.5,\n", ""), "$.emitters[1].lifetime"},
        {with("\"kind\": \"cone\"", "\"kind\": \"sphere\",\n        \"radius\": 0.2"), "$.emitters[0].shape.length"},
        {with("\"angle\": 0.3", "\"angle\": 1.6"), "$.emitters[0].shape.angle"},
        {with("\"kind\": \"game_wind\"", "\"kind\": \"wind\""), "$.emitters[0].forces[0].vector"},
        {with("\"octaves\": 3", "\"octaves\": 9"), "$.emitters[0].forces[1].octaves"},
        {with("\"bounce\": 0.2", "\"bounce\": 1.5"), "$.emitters[0].collision.bounce"},
        {with("\"time\": 1,\n          \"value\": 6", "\"time\": 0,\n          \"value\": 6"),
         "$.emitters[0].sizeOverLife[1].time"},
        {with("ffffff00", "FFFFFF00"), "$.emitters[0].colorOverLife[1].color"},
        {with("\"size\": 0.5", "\"size\": 1"), "$.emitters[0].size"},
        {with("\"emitter\": \"puffs\"", "\"emitter\": \"drops\""), "$.emitters[1].from.emitter"},
        {with("\"event\": \"collision\"", "\"event\": \"rest\""), "$.emitters[1].from.event"},
        {with("\"brightness\": 4", "\"brightness\": 1001"), "$.emitters[0].brightness"},
        {with("\"brightnessParameter\": \"throttle\"", "\"brightnessParameter\": \"brake\""),
         "$.emitters[0].brightnessParameter"},
        {with("\"value\": 1\n", "\"value\": -1\n"), "$.emitters[0].brightnessParameter"},
        // What plays is within the limits, its parameter and its curve
        // counted: here the throttle is forty thousand.
        {with("\"value\": 1\n", "\"value\": 40000\n"), "$.emitters[0].rateParameter"},
        {with("\"ratePerMeter\": 2", "\"ratePerMeter\": 10001"), "$.emitters[0].ratePerMeter"},
        {with("\"ratePerMeter\": 2", "\"ratePerMeter\": 4000"), "$.emitters[0].rateOverStretch"},
        // A beat goes with the rate it beats, and with how long it lasts.
        {with("      \"rate\": 40,\n", ""), "$.emitters[0].rateOverLoop"},
        {with("      \"ratePerMeter\": 2,\n", ""), "$.emitters[0].stretch"},
        {with("      \"stretch\": 1.5,\n", ""), "$.emitters[0].stretch"},
        {with("\"stretch\": 1.5", "\"stretch\": 0"), "$.emitters[0].stretch"},
        {with("\"stretch\": 1.5", "\"stretch\": 0.009"), "$.emitters[0].stretch"},
        {with("\"size\": 0.5", "\"size\": 20000"), "$.emitters[0].size"},
        {with("\"maximum\": 8,\n          \"cycles\": 0,\n          \"interval\": 0.25",
              "\"maximum\": 1008,\n          \"cycles\": 0,\n          \"interval\": 0.001"),
         "$.emitters[0].bursts"},
        {with("\"columns\": 4,\n        \"rows\": 4",
              "\"columns\": 4,\n        \"rows\": 4,\n        \"cycles\": 1001"),
         "$.emitters[0].flipbook.cycles"},
        {with(",\n        \"scale\": 4", ""), "$.emitters[0].wear.scale"},
        {with("\"after\": 0.5", "\"after\": 1.5"), "$.emitters[0].wear.after"},
        {with("\"subsurfaceWeight\": 0.4", "\"subsurfaceWeight\": 1.5"), "$.emitters[0].subsurfaceWeight"},
        {with("\"thickness\": 12", "\"thickness\": 0"), "$.emitters[0].thickness"},
        {with("      \"wear\"", "      \"streak\": 1,\n      \"wear\""), "$.emitters[0].wear"},
        // What an effect costs: its emitters' particles together, and those
        // it plays through before it is seen.
        {with("\"capacity\": 512", "\"capacity\": 65500"), "$.emitters[1].capacity"},
        {with("\"capacity\": 512", "\"capacity\": 65000"), "$.warmup"},
        // What would say nothing: a burst after its loop, one that never
        // comes again, a place without a reach, the World for the World's
        // own wind, a velocity to one that moves with it, and a way for one
        // of no speed.
        {with("\"time\": 0.5,\n          \"minimum\"", "\"time\": 2,\n          \"minimum\""),
         "$.emitters[0].bursts[0].time"},
        {with("\"interval\": 0.25", "\"interval\": 1.5"), "$.emitters[0].bursts[0].interval"},
        {with("\"strengthParameter\": \"throttle\"",
              "\"strengthParameter\": \"throttle\",\n          \"at\": [\n            0,\n            1,\n            "
              "0\n          ]"),
         "$.emitters[0].forces[1].at"},
        {with("\"kind\": \"game_wind\"", "\"kind\": \"game_wind\",\n          \"world\": true"),
         "$.emitters[0].forces[0].world"},
        {with("\"capacity\": 512", "\"capacity\": 512,\n      \"attached\": true"), "$.emitters[0].inherit"},
        {with(",\n      \"speed\": 1\n", "\n"), "$.emitters[1].heading"},
    };
    for (const auto& [kText, kField] : kEdits) {
        const auto kRead = readVfx(kText);
        RAWFRAME_EXPECT(!kRead.has_value());
        if (kRead.has_value()) {
            continue;
        }
        bool named = false;
        for (const result::ContextField& kContext : kRead.error().context()) {
            named = named || (kContext.key == "path" && kContext.value == kField);
        }
        if (!named) {
            std::printf("not refused at %s: %s\n",
                        std::string{kField}.c_str(),
                        std::string{kRead.error().description()}.c_str());
        }
        RAWFRAME_EXPECT(named);
    }
}

RAWFRAME_TEST(AnEmitterIsNotBornOfItself) {
    // Two born of each other; and one of collisions no particle has.
    std::string round = with("      \"delay\": 0.1,\n",
                             "      \"from\": {\n        \"emitter\": \"drops\",\n        \"event\": \"death\",\n"
                             "        \"minimum\": 1,\n        \"maximum\": 1\n      },\n      \"delay\": 0.1,\n");
    RAWFRAME_EXPECT(!readVfx(round).has_value());
    const std::string kStill = with("      \"collision\": {\n        \"bounce\": 0.2,\n        \"colliders\": [\n"
                                    "          {\n            \"kind\": \"plane\",\n            \"world\": true\n"
                                    "          }\n        ]\n      },\n",
                                    "");
    RAWFRAME_EXPECT(!readVfx(kStill).has_value());
}

RAWFRAME_TEST(HostileVfxReadOnlyInTheirCanonicalText) {
    // An effect comes with content a client fetched.
    const test::WrittenRun kRun = test::readOnlyAsWritten(
        kSteam,
        "\"{}[],:.-0123456789abe_ \n",
        [](std::string_view text) {
            return readVfx(text).transform([text](const Vfx&) {
                return std::string{text};
            });
        },
        [](const std::string& read) {
            return document::write(*document::parse(read));
        });
    RAWFRAME_EXPECT(kRun.read > 0 && kRun.differing == 0);
}
