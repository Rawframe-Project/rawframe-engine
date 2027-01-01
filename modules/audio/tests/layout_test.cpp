// Mixer layouts: the `audio.mixer` documents read into one bus tree
// with sends, every rule refused at its field, and a mix order in which
// every bus follows what feeds it.

#include "rawframe/audio/layout.h"
#include "rawframe/document/errors.h"
#include "rawframe/document/json.h"
#include "rawframe/test/mutations.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

constexpr std::string_view kLayout = R"({
  "kind": "audio.mixer",
  "formatVersion": 1,
  "master": {
    "busId": "0000000000000001",
    "name": "master",
    "role": "master",
    "effects": [
      {
        "type": "rawframe/gain@1",
        "level": -3
      }
    ],
    "children": [
      {
        "busId": "0000000000000002",
        "name": "music",
        "role": "music",
        "volume": -6
      },
      {
        "busId": "0000000000000003",
        "name": "effects",
        "role": "sfx",
        "sends": [
          {
            "target": "0000000000000005",
            "level": -12,
            "position": "pre_fader"
          }
        ],
        "children": [
          {
            "busId": "0000000000000004",
            "name": "footsteps",
            "effects": [
              {
                "type": "rawframe/filter@1",
                "shape": "high_pass",
                "cutoff": 80,
                "slope": 24
              }
            ]
          }
        ]
      },
      {
        "busId": "0000000000000005",
        "name": "echoes",
        "muted": true,
        "effects": [
          {
            "type": "rawframe/delay@1",
            "bypass": true,
            "time": 0.25,
            "feedback": 0.5,
            "offset": 0.125
          }
        ]
      }
    ]
  },
  "concurrency": [
    {
      "name": "steps",
      "maximumInstances": 4,
      "resolution": "stop_oldest"
    },
    {
      "name": "shots",
      "maximumInstances": 16
    }
  ]
}
)";

/// The three effects with parameters: an equalizer and a limiter on the
/// master, music ducked under the voice, and a room's reverb; and two
/// snapshots moving their faders and values.
constexpr std::string_view kEffects = R"({
  "kind": "audio.mixer",
  "formatVersion": 1,
  "master": {
    "busId": "0000000000000001",
    "name": "master",
    "role": "master",
    "effects": [
      {
        "type": "rawframe/parametric_eq@1",
        "bands": [
          {
            "shape": "low_shelf",
            "frequency": 120,
            "gain": -6
          },
          {
            "shape": "peak",
            "frequency": 2500,
            "gain": 3,
            "q": 2
          },
          {
            "shape": "notch",
            "frequency": 60,
            "q": 8
          }
        ]
      },
      {
        "type": "rawframe/dynamics@1",
        "processor": "limiter",
        "threshold": -1,
        "knee": 2
      }
    ],
    "children": [
      {
        "busId": "0000000000000002",
        "name": "music",
        "role": "music",
        "effects": [
          {
            "type": "rawframe/dynamics@1",
            "processor": "compressor",
            "threshold": -24,
            "ratio": 3,
            "attack": 0.005,
            "release": 0.25,
            "makeup": 4,
            "key": "0000000000000003"
          }
        ]
      },
      {
        "busId": "0000000000000003",
        "name": "voice",
        "role": "voice"
      },
      {
        "busId": "0000000000000004",
        "name": "room",
        "effects": [
          {
            "type": "rawframe/reverb@1",
            "decay": 2.5,
            "preDelay": 0.03,
            "damping": 0.25,
            "mix": 1
          }
        ]
      }
    ]
  },
  "snapshots": [
    {
      "name": "paused",
      "buses": [
        {
          "bus": "0000000000000002",
          "volume": -20
        }
      ],
      "effects": [
        {
          "bus": "0000000000000001",
          "band": 1,
          "parameter": "gain",
          "value": -3
        },
        {
          "bus": "0000000000000004",
          "parameter": "mix",
          "value": 0.5
        }
      ]
    },
    {
      "snapshotId": "00000000000000b1",
      "name": "muffled",
      "effects": [
        {
          "bus": "0000000000000002",
          "parameter": "threshold",
          "value": -40
        }
      ]
    }
  ],
  "headphones": "000000000000000000000000000000f4"
}
)";

/// A chain of every effect that colors a sound: modulation, distortion,
/// and a pitch shift.
constexpr std::string_view kColors = R"({
  "kind": "audio.mixer",
  "formatVersion": 1,
  "master": {
    "busId": "0000000000000001",
    "name": "master",
    "role": "master",
    "effects": [
      {
        "type": "rawframe/chorus@1",
        "rate": 0.8,
        "depth": 0.3,
        "delay": 0.025,
        "feedback": 0.2,
        "mix": 0.4
      },
      {
        "type": "rawframe/flanger@1",
        "feedback": -0.7
      },
      {
        "type": "rawframe/phaser@1",
        "rate": 0.25,
        "center": 1200,
        "stages": 6,
        "feedback": 0.5
      },
      {
        "type": "rawframe/tremolo@1",
        "rate": 6,
        "depth": 0.75
      },
      {
        "type": "rawframe/distortion@1",
        "shape": "fold",
        "drive": 18,
        "level": -6,
        "mix": 0.75
      },
      {
        "type": "rawframe/waveshaper@1",
        "curve": [
          -1,
          -0.25,
          0.25,
          1
        ]
      },
      {
        "type": "rawframe/bitcrusher@1",
        "bits": 4,
        "sampleRate": 12000
      },
      {
        "type": "rawframe/pitch_shift@1",
        "semitones": -5,
        "window": 4096,
        "mix": 0.5
      }
    ]
  },
  "snapshots": [
    {
      "name": "warped",
      "effects": [
        {
          "bus": "0000000000000001",
          "effect": 7,
          "parameter": "semitones",
          "value": 7
        },
        {
          "bus": "0000000000000001",
          "effect": 4,
          "parameter": "drive",
          "value": 30
        }
      ]
    }
  ]
}
)";

/// Music behind a low-pass filter and an engine bus with an exhaust under
/// it. Tension glides the music up from -12 dB and opens its filter; the World's
/// speed pitches the engine and, past 100, takes the music down. A snapshot moves
/// the filter's resonance, which no control may then drive.
constexpr std::string_view kControls = R"({
  "kind": "audio.mixer",
  "formatVersion": 1,
  "master": {
    "busId": "0000000000000001",
    "name": "master",
    "role": "master",
    "children": [
      {
        "busId": "0000000000000002",
        "name": "music",
        "role": "music",
        "effects": [
          {
            "type": "rawframe/filter@1",
            "shape": "low_pass",
            "cutoff": 8000
          }
        ]
      },
      {
        "busId": "0000000000000003",
        "name": "engine",
        "role": "sfx",
        "children": [
          {
            "busId": "0000000000000004",
            "name": "exhaust"
          }
        ]
      }
    ]
  },
  "snapshots": [
    {
      "name": "paused",
      "effects": [
        {
          "bus": "0000000000000002",
          "parameter": "resonance",
          "value": 2
        }
      ]
    }
  ],
  "controls": [
    {
      "name": "tension",
      "glide": 0.5,
      "drives": [
        {
          "bus": "0000000000000002",
          "parameter": "volume",
          "curve": [
            {
              "value": 0,
              "result": -12
            },
            {
              "value": 1,
              "result": 0
            }
          ]
        },
        {
          "bus": "0000000000000002",
          "parameter": "cutoff",
          "curve": [
            {
              "value": 0,
              "result": 500
            },
            {
              "value": 0.5,
              "result": 2000
            },
            {
              "value": 1,
              "result": 12000
            }
          ]
        }
      ]
    },
    {
      "name": "speed",
      "value": 20,
      "source": {
        "component": "51a3c0de44444a2b8c3d4e5f60718293",
        "field": "speed"
      },
      "drives": [
        {
          "bus": "0000000000000003",
          "parameter": "pitch",
          "curve": [
            {
              "value": 0,
              "result": 0.5
            },
            {
              "value": 300,
              "result": 2
            }
          ]
        },
        {
          "bus": "0000000000000002",
          "parameter": "volume",
          "curve": [
            {
              "value": 100,
              "result": 0
            },
            {
              "value": 300,
              "result": -6
            }
          ]
        }
      ]
    }
  ]
}
)";

std::string with(std::string_view from, std::string_view to, std::string_view base = kLayout) {
    std::string text{base};
    const std::size_t kAt = text.find(from);
    RAWFRAME_EXPECT(kAt != std::string::npos);
    if (kAt != std::string::npos) {
        text.replace(kAt, from.size(), to);
    }
    return text;
}

std::pair<document::DocumentError, std::string> refusalOf(const std::string& text, const LayoutLimits& limits = {}) {
    const auto kRead = readLayout(text, limits);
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

RAWFRAME_TEST(ALayoutReads) {
    const auto kRead = readLayout(kLayout);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    const Layout& layout = *kRead;
    RAWFRAME_EXPECT(layout.buses.size() == 5);
    // Parents before children, in document order.
    RAWFRAME_EXPECT(layout.buses[0].name == "master" && layout.buses[0].parent == 0 &&
                    layout.buses[3].name == "footsteps" && layout.buses[3].parent == 2);
    RAWFRAME_EXPECT(layout.busWithRole(Role::Music) == 1 && layout.busWithRole(Role::Sfx) == 2 &&
                    !layout.busWithRole(Role::Voice).has_value());
    RAWFRAME_EXPECT(layout.buses[1].volume == -6 && layout.buses[4].muted && !layout.buses[1].muted);
    RAWFRAME_EXPECT(layout.buses[0].effects[0].type == EffectType::Gain && layout.buses[0].effects[0].level == -3);
    const Effect& filter = layout.buses[3].effects[0];
    RAWFRAME_EXPECT(filter.type == EffectType::Filter && filter.shape == FilterShape::HighPass && filter.cutoff == 80 &&
                    filter.slope == 24 && std::abs(filter.resonance - 0.7071F) < 1e-6F);
    const Effect& delay = layout.buses[4].effects[0];
    RAWFRAME_EXPECT(delay.bypass && delay.time == 0.25F && delay.feedback == 0.5F && delay.mix == 0.5F &&
                    delay.offset == 0.125F);
    RAWFRAME_EXPECT(layout.buses[2].sends.size() == 1 && layout.buses[2].sends[0].target == 4 &&
                    layout.buses[2].sends[0].level == -12 &&
                    layout.buses[2].sends[0].position == SendPosition::PreFader);
    RAWFRAME_EXPECT(layout.concurrency.size() == 2 && layout.concurrency[0].resolution == Resolution::StopOldest &&
                    layout.concurrency[1].resolution == Resolution::StopFarthestThenOldest &&
                    layout.concurrency[1].maximumInstances == 16);
    // Every bus is mixed after what feeds it: footsteps before effects,
    // effects before echoes (its send) and master, master last.
    const std::vector<std::size_t> kOrder = layout.mixOrder();
    const auto kAt = [&kOrder](std::size_t bus) {
        return std::ranges::find(kOrder, bus) - kOrder.begin();
    };
    RAWFRAME_EXPECT(kOrder.size() == 5 && kOrder.back() == 0 && kAt(3) < kAt(2) && kAt(2) < kAt(4));
    RAWFRAME_EXPECT(std::abs(gainOf(-6) - 0.501187F) < 1e-5F && gainOf(0) == 1.0F);
}

RAWFRAME_TEST(EveryLayoutRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"formatVersion\": 1", "\"formatVersion\": 2", DocumentError::Invalid, "formatVersion"},
        {"\"audio.mixer\"", "\"audio.sound\"", DocumentError::Invalid, "$.kind"},
        {"\"name\": \"master\",\n    \"role\": \"master\",",
         "\"name\": \"master\",",
         DocumentError::Invalid,
         "$.master.role"},
        {"\"role\": \"master\"", "\"role\": \"music\"", DocumentError::Invalid, "$.master.role"},
        {"\"role\": \"music\"", "\"role\": \"master\"", DocumentError::Invalid, "$.master.children[0].role"},
        {"\"role\": \"sfx\"", "\"role\": \"music\"", DocumentError::Invalid, "$.master.children[1].role"},
        {"\"role\": \"sfx\"", "\"role\": \"none\"", DocumentError::NotCanonical, "$.master.children[1].role"},
        {"\"role\": \"sfx\"", "\"role\": \"effects\"", DocumentError::Invalid, "$.master.children[1].role"},
        {"\"0000000000000004\"",
         "\"0000000000000002\"",
         DocumentError::Invalid,
         "$.master.children[1].children[0].busId"},
        {"\"name\": \"echoes\"", "\"name\": \"music\"", DocumentError::Invalid, "$.master.children[2].name"},
        {"\"volume\": -6", "\"volume\": 30", DocumentError::Invalid, "$.master.children[0].volume"},
        {"\"volume\": -6", "\"volume\": 0", DocumentError::NotCanonical, "$.master.children[0].volume"},
        {"\"rawframe/gain@1\"", "\"rawframe/vocoder@1\"", DocumentError::Invalid, "$.master.effects[0].type"},
        {"\"cutoff\": 80",
         "\"cutoff\": 5",
         DocumentError::Invalid,
         "$.master.children[1].children[0].effects[0].cutoff"},
        {"\"slope\": 24", "\"slope\": 18", DocumentError::Invalid, "$.master.children[1].children[0].effects[0].slope"},
        {"\"shape\": \"high_pass\"",
         "\"shape\": \"notch\"",
         DocumentError::Invalid,
         "$.master.children[1].children[0].effects[0].shape"},
        {"\"feedback\": 0.5", "\"feedback\": 1", DocumentError::Invalid, "$.master.children[2].effects[0]"},
        {"\"time\": 0.25", "\"time\": 1.9375", DocumentError::Invalid, "$.master.children[2].effects[0]"},
        {"\"target\": \"0000000000000005\"",
         "\"target\": \"0000000000000009\"",
         DocumentError::Invalid,
         "$.master.children[1].sends[0].target"},
        {"\"target\": \"0000000000000005\"",
         "\"target\": \"0000000000000003\"",
         DocumentError::Invalid,
         "$.master.children[1].sends[0].target"},
        // A send down into its own child: the child feeds it through the
        // tree, so it would feed itself.
        {"\"target\": \"0000000000000005\"", "\"target\": \"0000000000000004\"", DocumentError::Invalid, "$.master"},
        {"\"position\": \"pre_fader\"",
         "\"position\": \"post_fader\"",
         DocumentError::NotCanonical,
         "$.master.children[1].sends[0].position"},
        {"\"maximumInstances\": 4",
         "\"maximumInstances\": 0",
         DocumentError::Invalid,
         "$.concurrency[0].maximumInstances"},
        {"\"name\": \"shots\"", "\"name\": \"steps\"", DocumentError::Invalid, "$.concurrency[1].name"},
        {"\"resolution\": \"stop_oldest\"",
         "\"resolution\": \"newest_wins\"",
         DocumentError::Invalid,
         "$.concurrency[0].resolution"},
    };
    RAWFRAME_EXPECT(refusalOf(std::string{kLayout}) == std::pair(DocumentError{}, std::string{}));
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

RAWFRAME_TEST(HowLoudAGameIsInTheBackgroundIsRead) {
    const auto kRead = [](std::string_view background, std::string_view plays) {
        std::string text{kLayout};
        text.replace(text.rfind("\n}\n"), 3, ",\n  \"background\": " + std::string{background} + "\n}\n");
        const std::string_view kMuted = "\"muted\": true,\n";
        text.insert(text.find(kMuted) + kMuted.size(), plays);
        return readLayout(text);
    };
    const auto kSet =
        kRead("{\n    \"unfocused\": -12,\n    \"minimized\": 0\n  }", "        \"playsInBackground\": true,\n");
    RAWFRAME_EXPECT(kSet.has_value() && kSet->background.unfocused == -12 && kSet->background.minimized == 0 &&
                    kSet->buses[4].playsInBackground && !kSet->buses[0].playsInBackground);
    const auto kUnsaid = readLayout(kLayout);
    RAWFRAME_EXPECT(kUnsaid.has_value() && kUnsaid->background.unfocused == 0 && kUnsaid->background.minimized == -80);
    for (const std::string_view kWrong :
         {"{\n    \"unfocused\": 3\n  }", "{\n    \"minimized\": -81\n  }", "{\n    \"minimized\": -80\n  }", "{}"}) {
        RAWFRAME_EXPECT(!kRead(kWrong, "").has_value());
    }
}

RAWFRAME_TEST(EqualizersDynamicsAndReverbsAreRead) {
    const auto kRead = readLayout(kEffects);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    const Layout& layout = *kRead;
    const Effect& eq = layout.buses[0].effects[0];
    RAWFRAME_EXPECT(eq.type == EffectType::ParametricEq && eq.bands.size() == 3);
    RAWFRAME_EXPECT(eq.bands[0].shape == BandShape::LowShelf && eq.bands[0].frequency == 120 &&
                    eq.bands[0].gain == -6 && std::abs(eq.bands[0].q - 0.7071F) < 1e-6F);
    RAWFRAME_EXPECT(eq.bands[1].shape == BandShape::Peak && eq.bands[1].q == 2);
    RAWFRAME_EXPECT(eq.bands[2].shape == BandShape::Notch && eq.bands[2].gain == 0 && eq.bands[2].q == 8);
    const Dynamics& limiter = layout.buses[0].effects[1].dynamics;
    RAWFRAME_EXPECT(limiter.processor == Processor::Limiter && limiter.threshold == -1 && limiter.knee == 2 &&
                    !limiter.key.has_value());
    const Dynamics& ducker = layout.buses[1].effects[0].dynamics;
    RAWFRAME_EXPECT(ducker.processor == Processor::Compressor && ducker.threshold == -24 && ducker.ratio == 3 &&
                    ducker.attack == 0.005F && ducker.release == 0.25F && ducker.makeup == 4 && ducker.key == 2U);
    const Reverb& room = layout.buses[3].effects[0].reverb;
    RAWFRAME_EXPECT(layout.buses[3].effects[0].type == EffectType::Reverb && room.decay == 2.5F &&
                    room.preDelay == 0.03F && room.early == -6 && room.late == 0 && room.damping == 0.25F &&
                    room.mix == 1);
    // The voice keys the music, so it is mixed first.
    const std::vector<std::size_t> kOrder = layout.mixOrder();
    RAWFRAME_EXPECT(kOrder.size() == 4 && kOrder.back() == 0 &&
                    std::ranges::find(kOrder, 2U) < std::ranges::find(kOrder, 1U));
    // The snapshots, their buses by index.
    RAWFRAME_EXPECT(layout.snapshots.size() == 2 && layout.snapshots[0].name == "paused" &&
                    layout.snapshots[0].id == 0 && layout.snapshots[1].name == "muffled" &&
                    layout.snapshots[1].id == 0xb1);
    // The HRTF set it offers, and one that names nothing.
    RAWFRAME_EXPECT((layout.headphones == base::Bits128{.high = 0, .low = 0xf4}));
    RAWFRAME_EXPECT(refusalOf(with("0000f4", "000000", kEffects)) ==
                    std::pair(document::DocumentError::Invalid, std::string{"$.headphones"}));
    if (layout.snapshots.size() == 2) {
        const Snapshot& paused = layout.snapshots[0];
        RAWFRAME_EXPECT(paused.buses.size() == 1 && paused.buses[0].bus == 1 && paused.buses[0].volume == -20);
        RAWFRAME_EXPECT(paused.effects.size() == 2 && paused.effects[0].bus == 0 && paused.effects[0].effect == 0 &&
                        paused.effects[0].band == 1 && paused.effects[0].parameter == EffectParameter::BandGain &&
                        paused.effects[0].value == -3);
        RAWFRAME_EXPECT(paused.effects[1].bus == 3 && paused.effects[1].parameter == EffectParameter::Mix &&
                        paused.effects[1].value == 0.5F);
        const Snapshot& muffled = layout.snapshots[1];
        RAWFRAME_EXPECT(muffled.buses.empty() && muffled.effects.size() == 1 &&
                        muffled.effects[0].parameter == EffectParameter::Threshold && muffled.effects[0].value == -40);
    }
}

RAWFRAME_TEST(EverySnapshotRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"name\": \"paused\"", "\"name\": \"Paused\"", DocumentError::Invalid, "$.snapshots[0].name"},
        {"\"name\": \"muffled\"", "\"name\": \"paused\"", DocumentError::Invalid, "$.snapshots[1].name"},
        {"\"snapshotId\": \"00000000000000b1\"",
         "\"snapshotId\": \"00000000000000B1\"",
         DocumentError::Invalid,
         "$.snapshots[1].snapshotId"},
        {"\"snapshotId\": \"00000000000000b1\"",
         "\"snapshotId\": \"0000000000000000\"",
         DocumentError::Invalid,
         "$.snapshots[1].snapshotId"},
        {"\"name\": \"paused\"",
         "\"snapshotId\": \"00000000000000b1\",\n      \"name\": \"paused\"",
         DocumentError::Invalid,
         "$.snapshots[1].snapshotId"},
        {"\"snapshotId\": \"00000000000000b1\",\n      \"name\": \"muffled\"",
         "\"name\": \"muffled\",\n      \"snapshotId\": \"00000000000000b1\"",
         DocumentError::NotCanonical,
         "$.snapshots[1].snapshotId"},
        {"\"bus\": \"0000000000000002\",\n          \"volume\"",
         "\"bus\": \"0000000000000009\",\n          \"volume\"",
         DocumentError::Invalid,
         "$.snapshots[0].buses[0].bus"},
        {"\"volume\": -20", "\"volume\": 30", DocumentError::Invalid, "$.snapshots[0].buses[0].volume"},
        {"\"volume\": -20", "\"volume\": 0", DocumentError::NotCanonical, "$.snapshots[0].buses[0].volume"},
        {"\"band\": 1", "\"band\": 2", DocumentError::Invalid, "$.snapshots[0].effects[0].parameter"},
        {"\"band\": 1", "\"band\": 3", DocumentError::Invalid, "$.snapshots[0].effects[0].band"},
        {"\"bus\": \"0000000000000001\",\n          \"band\"",
         "\"bus\": \"0000000000000001\",\n          \"effect\": 5,\n          \"band\"",
         DocumentError::Invalid,
         "$.snapshots[0].effects[0].effect"},
        {"\"bus\": \"0000000000000001\",\n          \"band\"",
         "\"bus\": \"0000000000000001\",\n          \"effect\": 1,\n          \"band\"",
         DocumentError::Invalid,
         "$.snapshots[0].effects[0].parameter"},
        {"\"parameter\": \"mix\"",
         "\"parameter\": \"preDelay\"",
         DocumentError::Invalid,
         "$.snapshots[0].effects[1].parameter"},
        {"\"value\": 0.5", "\"value\": 2", DocumentError::Invalid, "$.snapshots[0].effects[1].value"},
        {"\"value\": -40", "\"value\": -90", DocumentError::Invalid, "$.snapshots[1].effects[0].value"},
        {"\"parameter\": \"threshold\",\n          \"value\": -40",
         "\"parameter\": \"mix\",\n          \"value\": 0.5",
         DocumentError::Invalid,
         "$.snapshots[1].effects[0].parameter"},
    };
    for (const Case& kCase : kCases) {
        const auto [kError, kWhere] = refusalOf(with(kCase.from, kCase.to, kEffects));
        RAWFRAME_EXPECT(kError == kCase.error && kWhere == kCase.where);
        if (kError != kCase.error || kWhere != kCase.where) {
            std::printf("  %.*s: got %s\n", static_cast<int>(kCase.to.size()), kCase.to.data(), kWhere.c_str());
        }
    }
    // One snapshot past the limit is refused at the list.
    const auto [kError, kWhere] = refusalOf(std::string{kEffects}, LayoutLimits{.maximumSnapshots = 1});
    RAWFRAME_EXPECT(kError == DocumentError::Invalid && kWhere == "$.snapshots");
}

RAWFRAME_TEST(EveryEffectRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"shape\": \"peak\"", "\"shape\": \"bell\"", DocumentError::Invalid, "$.master.effects[0].bands[1].shape"},
        {"\"frequency\": 2500", "\"frequency\": 5", DocumentError::Invalid, "$.master.effects[0].bands[1].frequency"},
        {"\"gain\": 3", "\"gain\": 30", DocumentError::Invalid, "$.master.effects[0].bands[1].gain"},
        {"\"q\": 2", "\"q\": 0.7071", DocumentError::NotCanonical, "$.master.effects[0].bands[1].q"},
        {"\"frequency\": 60,",
         "\"frequency\": 60,\n            \"gain\": 3,",
         DocumentError::Invalid,
         "$.master.effects[0].bands[2].gain"},
        {"\"processor\": \"limiter\"",
         "\"processor\": \"ducker\"",
         DocumentError::Invalid,
         "$.master.effects[1].processor"},
        {"\"threshold\": -1,",
         "\"threshold\": -1,\n        \"ratio\": 8,",
         DocumentError::Invalid,
         "$.master.effects[1].ratio"},
        {"\"threshold\": -1", "\"threshold\": 3", DocumentError::Invalid, "$.master.effects[1].threshold"},
        {"\"knee\": 2", "\"knee\": 30", DocumentError::Invalid, "$.master.effects[1].knee"},
        {"\"ratio\": 3", "\"ratio\": 4", DocumentError::NotCanonical, "$.master.children[0].effects[0].ratio"},
        {"\"attack\": 0.005", "\"attack\": 2", DocumentError::Invalid, "$.master.children[0].effects[0].attack"},
        {"\"key\": \"0000000000000003\"",
         "\"key\": \"own_input\"",
         DocumentError::NotCanonical,
         "$.master.children[0].effects[0].key"},
        {"\"key\": \"0000000000000003\"",
         "\"key\": \"0000000000000009\"",
         DocumentError::Invalid,
         "$.master.children[0].effects[0].key"},
        {"\"key\": \"0000000000000003\"",
         "\"key\": \"0000000000000002\"",
         DocumentError::Invalid,
         "$.master.children[0].effects[0].key"},
        // Keyed by its parent, which waits on it: a loop.
        {"\"key\": \"0000000000000003\"", "\"key\": \"0000000000000001\"", DocumentError::Invalid, "$.master"},
        {"\"decay\": 2.5", "\"decay\": 0.05", DocumentError::Invalid, "$.master.children[2].effects[0].decay"},
        {"\"decay\": 2.5,\n            ", "", DocumentError::Invalid, "$.master.children[2].effects[0].decay"},
        {"\"preDelay\": 0.03",
         "\"preDelay\": 0.02",
         DocumentError::NotCanonical,
         "$.master.children[2].effects[0].preDelay"},
        {"\"damping\": 0.25", "\"damping\": 1.5", DocumentError::Invalid, "$.master.children[2].effects[0].damping"},
        {"\"mix\": 1", "\"mix\": 0.3", DocumentError::NotCanonical, "$.master.children[2].effects[0].mix"},
        // A field with no name is no field of a reverb's.
        {"\"mix\": 1", "\"mix\": 1,\n            \"\": 1", DocumentError::Invalid, "$.master.children[2].effects[0]."},
    };
    RAWFRAME_EXPECT(refusalOf(std::string{kEffects}) == std::pair(DocumentError{}, std::string{}));
    for (const Case& each : kCases) {
        const auto kRefusal = refusalOf(with(each.from, each.to, kEffects));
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
    const auto kTooMany = refusalOf(std::string{kEffects}, {.maximumEqBands = 2});
    RAWFRAME_EXPECT(kTooMany.first == DocumentError::Invalid && kTooMany.second == "$.master.effects[0].bands");
}

RAWFRAME_TEST(ModulationDistortionAndPitchEffectsAreRead) {
    const auto kRead = readLayout(kColors);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value() || kRead->buses[0].effects.size() != 8) {
        return;
    }
    const std::vector<Effect>& kChain = kRead->buses[0].effects;
    RAWFRAME_EXPECT(kChain[0].type == EffectType::Chorus && kChain[0].rate == 0.8F && kChain[0].depth == 0.3F &&
                    kChain[0].time == 0.025F && kChain[0].feedback == 0.2F && kChain[0].mix == 0.4F);
    // Left out, each takes its default.
    RAWFRAME_EXPECT(kChain[1].type == EffectType::Flanger && kChain[1].rate == 1 && kChain[1].depth == 0.5F &&
                    kChain[1].time == 0.002F && kChain[1].feedback == -0.7F && kChain[1].mix == 0.5F);
    RAWFRAME_EXPECT(kChain[2].type == EffectType::Phaser && kChain[2].center == 1200 && kChain[2].stages == 6 &&
                    kChain[2].feedback == 0.5F);
    RAWFRAME_EXPECT(kChain[3].type == EffectType::Tremolo && kChain[3].rate == 6 && kChain[3].depth == 0.75F);
    RAWFRAME_EXPECT(kChain[4].type == EffectType::Distortion && kChain[4].saturation == Saturation::Fold &&
                    kChain[4].drive == 18 && kChain[4].level == -6 && kChain[4].mix == 0.75F);
    RAWFRAME_EXPECT(kChain[5].type == EffectType::Waveshaper &&
                    (kChain[5].curve == std::vector<float>{-1, -0.25F, 0.25F, 1}) && kChain[5].mix == 1);
    RAWFRAME_EXPECT(kChain[6].type == EffectType::Bitcrusher && kChain[6].bits == 4 && kChain[6].sampleRate == 12000 &&
                    kChain[6].mix == 1);
    RAWFRAME_EXPECT(kChain[7].type == EffectType::PitchShift && kChain[7].semitones == -5 && kChain[7].window == 4096 &&
                    kChain[7].mix == 0.5F);
    RAWFRAME_EXPECT(kRead->snapshots.size() == 1 && kRead->snapshots[0].effects.size() == 2 &&
                    kRead->snapshots[0].effects[0].parameter == EffectParameter::Semitones &&
                    kRead->snapshots[0].effects[1].parameter == EffectParameter::Drive);
}

RAWFRAME_TEST(EveryColoringEffectRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"delay\": 0.025", "\"delay\": 0.2", DocumentError::Invalid, "$.master.effects[0].delay"},
        {"\"rate\": 0.8", "\"rate\": 0", DocumentError::Invalid, "$.master.effects[0].rate"},
        {"\"depth\": 0.3", "\"depth\": 0.5", DocumentError::NotCanonical, "$.master.effects[0].depth"},
        {"\"feedback\": -0.7", "\"feedback\": -0.99", DocumentError::Invalid, "$.master.effects[1].feedback"},
        {"\"stages\": 6", "\"stages\": 5", DocumentError::Invalid, "$.master.effects[2].stages"},
        {"\"stages\": 6", "\"stages\": 4", DocumentError::NotCanonical, "$.master.effects[2].stages"},
        {"\"center\": 1200", "\"center\": 20", DocumentError::Invalid, "$.master.effects[2].center"},
        {"\"rate\": 6", "\"rate\": 30", DocumentError::Invalid, "$.master.effects[3].rate"},
        // A tremolo has no wet share.
        {"\"depth\": 0.75", "\"depth\": 0.75,\n        \"mix\": 1", DocumentError::Invalid, "$.master.effects[3].mix"},
        {"\"shape\": \"fold\"", "\"shape\": \"fuzz\"", DocumentError::Invalid, "$.master.effects[4].shape"},
        {"\"shape\": \"fold\"", "\"shape\": \"soft\"", DocumentError::NotCanonical, "$.master.effects[4].shape"},
        {"\"drive\": 18", "\"drive\": 60", DocumentError::Invalid, "$.master.effects[4].drive"},
        {"          -0.25,", "          -1.5,", DocumentError::Invalid, "$.master.effects[5].curve[1]"},
        {"          -1,\n          -0.25,\n          0.25,\n", "", DocumentError::Invalid, "$.master.effects[5].curve"},
        {"\"bits\": 4", "\"bits\": 30", DocumentError::Invalid, "$.master.effects[6].bits"},
        {"\"sampleRate\": 12000", "\"sampleRate\": 100", DocumentError::Invalid, "$.master.effects[6].sampleRate"},
        {"\"window\": 4096", "\"window\": 3000", DocumentError::Invalid, "$.master.effects[7].window"},
        {"\"window\": 4096", "\"window\": 2048", DocumentError::NotCanonical, "$.master.effects[7].window"},
        {"\"semitones\": -5,\n        ", "", DocumentError::Invalid, "$.master.effects[7].semitones"},
        {"\"semitones\": -5", "\"semitones\": 25", DocumentError::Invalid, "$.master.effects[7].semitones"},
        // A pitch shift has no center to move.
        {"\"parameter\": \"semitones\"",
         "\"parameter\": \"center\"",
         DocumentError::Invalid,
         "$.snapshots[0].effects[0].parameter"},
    };
    RAWFRAME_EXPECT(refusalOf(std::string{kColors}) == std::pair(DocumentError{}, std::string{}));
    for (const Case& each : kCases) {
        const auto kRefusal = refusalOf(with(each.from, each.to, kColors));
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

RAWFRAME_TEST(ControlsAreReadWithTheirCurves) {
    const auto kRead = readLayout(kControls);
    RAWFRAME_EXPECT(kRead.has_value() && kRead->controls.size() == 2);
    if (!kRead.has_value() || kRead->controls.size() != 2) {
        return;
    }
    const Control& kTension = kRead->controls[0];
    RAWFRAME_EXPECT(kTension.name == "tension" && kTension.value == 0 && kTension.glide == 0.5F &&
                    !kTension.source.has_value() && kTension.drives.size() == 2);
    RAWFRAME_EXPECT(kTension.drives[0].target == DriveTarget::Volume && kTension.drives[0].place.bus == 1 &&
                    kTension.drives[0].curve.size() == 2 && kTension.drives[0].curve[0].result == -12);
    RAWFRAME_EXPECT(kTension.drives[1].target == DriveTarget::Effect && kTension.drives[1].place.bus == 1 &&
                    kTension.drives[1].place.parameter == EffectParameter::Cutoff &&
                    kTension.drives[1].curve.size() == 3 && kTension.drives[1].curve[1].value == 0.5F &&
                    kTension.drives[1].curve[2].result == 12000);
    const Control& kSpeed = kRead->controls[1];
    RAWFRAME_EXPECT(kSpeed.value == 20 && kSpeed.glide == 0 && kSpeed.source.has_value() &&
                    (kSpeed.source->component == base::Bits128{0x51a3c0de44444a2b, 0x8c3d4e5f60718293}) &&
                    kSpeed.source->field == "speed" && kSpeed.drives[0].target == DriveTarget::Pitch &&
                    kSpeed.drives[0].place.bus == 2 && kSpeed.drives[1].curve[0].value == 100);
}

RAWFRAME_TEST(EveryControlRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"name\": \"tension\"", "\"name\": \"Tension\"", DocumentError::Invalid, "$.controls[0].name"},
        {"\"name\": \"speed\"", "\"name\": \"tension\"", DocumentError::Invalid, "$.controls[1].name"},
        {"\"glide\": 0.5", "\"glide\": 11", DocumentError::Invalid, "$.controls[0].glide"},
        {"\"glide\": 0.5", "\"glide\": 0", DocumentError::NotCanonical, "$.controls[0].glide"},
        {"\"value\": 20,\n      \"source\"",
         "\"value\": 0,\n      \"source\"",
         DocumentError::NotCanonical,
         "$.controls[1].value"},
        // A source: a component by its identity, and a field of it.
        {"51a3c0de44444a2b8c3d4e5f60718293", "51a3c0de", DocumentError::Invalid, "$.controls[1].source.component"},
        {"\"field\": \"speed\"", "\"field\": \"\"", DocumentError::Invalid, "$.controls[1].source.field"},
        // A curve's values rise, and each result is one its target takes.
        {"\"result\": -12", "\"result\": 30", DocumentError::Invalid, "$.controls[0].drives[0].curve[0].result"},
        {"\"value\": 0.5", "\"value\": 0", DocumentError::Invalid, "$.controls[0].drives[1].curve[1].value"},
        {"12000", "30000", DocumentError::Invalid, "$.controls[0].drives[1].curve[2].result"},
        {"\"value\": 300,\n              \"result\": 2\n",
         "\"value\": 300,\n              \"result\": 9\n",
         DocumentError::Invalid,
         "$.controls[1].drives[0].curve[1].result"},
        // What is driven: a bus there, a volume or pitch once a control and
        // with no effect, an effect the bus has, whose value one control
        // alone drives and no snapshot moves.
        {"\"bus\": \"0000000000000003\",\n          \"parameter\": \"pitch\"",
         "\"bus\": \"0000000000000009\",\n          \"parameter\": \"pitch\"",
         DocumentError::Invalid,
         "$.controls[1].drives[0].bus"},
        {"\"parameter\": \"pitch\"",
         "\"parameter\": \"pitch\",\n          \"effect\": 1",
         DocumentError::Invalid,
         "$.controls[1].drives[0].effect"},
        {"\"parameter\": \"pitch\"",
         "\"parameter\": \"cutoff\"",
         DocumentError::Invalid,
         "$.controls[1].drives[0].effect"},
        {"\"parameter\": \"cutoff\"",
         "\"parameter\": \"volume\"",
         DocumentError::Invalid,
         "$.controls[0].drives[1].parameter"},
        {"\"parameter\": \"cutoff\"",
         "\"parameter\": \"resonance\"",
         DocumentError::Invalid,
         "$.controls[0].drives[1].parameter"},
        {"\"parameter\": \"cutoff\"",
         "\"parameter\": \"semitones\"",
         DocumentError::Invalid,
         "$.controls[0].drives[1].parameter"},
        {"\"parameter\": \"volume\",\n          \"curve\": [\n            {\n              \"value\": 100",
         "\"parameter\": \"cutoff\",\n          \"curve\": [\n            {\n              \"value\": 100",
         DocumentError::Invalid,
         "$.controls[1].drives[1].parameter"},
    };
    RAWFRAME_EXPECT(refusalOf(std::string{kControls}) == std::pair(DocumentError{}, std::string{}));
    for (const Case& kCase : kCases) {
        const auto [kError, kWhere] = refusalOf(with(kCase.from, kCase.to, kControls));
        RAWFRAME_EXPECT(kError == kCase.error && kWhere == kCase.where);
        if (kError != kCase.error || kWhere != kCase.where) {
            std::printf("  %.*s: got %s\n", static_cast<int>(kCase.to.size()), kCase.to.data(), kWhere.c_str());
        }
    }
    // Past each limit, refused at the list.
    const std::string kText{kControls};
    RAWFRAME_EXPECT(refusalOf(kText, LayoutLimits{.maximumControls = 1}) ==
                    std::pair(DocumentError::Invalid, std::string{"$.controls"}));
    RAWFRAME_EXPECT(refusalOf(kText, LayoutLimits{.maximumControlDrives = 1}) ==
                    std::pair(DocumentError::Invalid, std::string{"$.controls[0].drives"}));
    RAWFRAME_EXPECT(refusalOf(kText, LayoutLimits{.maximumControlPoints = 2}) ==
                    std::pair(DocumentError::Invalid, std::string{"$.controls[0].drives[1].curve"}));
}

RAWFRAME_TEST(HostileLayoutsReadOnlyInTheirCanonicalText) {
    // A mixer layout comes with content a client fetched. It has no writer
    // of its own: what it reads is the document's canonical text.
    for (const std::string_view kSeed : {kLayout, kEffects}) {
        const test::WrittenRun kRun = test::readOnlyAsWritten(
            kSeed,
            "\"{}[],:.-0123456789abe_ \n",
            [](std::string_view text) {
                return readLayout(text).transform([text](const Layout&) {
                    return std::string{text};
                });
            },
            [](const std::string& read) {
                return document::write(*document::parse(read));
            });
        RAWFRAME_EXPECT(kRun.read > 0 && kRun.differing == 0);
    }
}
