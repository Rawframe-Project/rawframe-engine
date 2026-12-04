// Mixer snapshots: a fader and an effect value moved over the seconds a
// snapshot comes in, the one activated last laid over the rest, a release
// moving them back, and names and times that are not one refused.

#include "rawframe/audio/layout.h"
#include "rawframe/audio/mixer.h"
#include "rawframe/audio/snapshots.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <string_view>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

/// Music at -6 dB, and effects through a low-pass filter at 1000 Hz:
/// paused takes the music down to -20 and the filter to 500; under water
/// takes the filter to 300 and the effects down to -10.
constexpr std::string_view kLayout = R"({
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
        "volume": -6
      },
      {
        "busId": "0000000000000003",
        "name": "effects",
        "role": "sfx",
        "effects": [
          {
            "type": "rawframe/filter@1",
            "shape": "low_pass",
            "cutoff": 1000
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
          "bus": "0000000000000003",
          "parameter": "cutoff",
          "value": 500
        }
      ]
    },
    {
      "name": "under_water",
      "buses": [
        {
          "bus": "0000000000000003",
          "volume": -10
        }
      ],
      "effects": [
        {
          "bus": "0000000000000003",
          "parameter": "cutoff",
          "value": 300
        }
      ]
    }
  ]
}
)";

bool near(float value, float expected) {
    return std::abs(value - expected) < 1e-4F;
}

std::shared_ptr<const Clip> constant(float value, std::size_t frames) {
    auto clip = std::make_shared<Clip>();
    clip->channels = 1;
    clip->samples.assign(frames, value);
    return clip;
}

void render(Mixer& mixer, std::size_t frames) {
    std::vector<float> out(frames * 2);
    mixer.render(out);
}

} // namespace

RAWFRAME_TEST(SnapshotsMoveTheMixOverTheirTimeTheLastOnTop) {
    const auto kLayoutRead = readLayout(kLayout);
    RAWFRAME_EXPECT(kLayoutRead.has_value());
    if (!kLayoutRead.has_value()) {
        return;
    }
    auto mixer = Mixer::create(*kLayoutRead, {});
    RAWFRAME_EXPECT(mixer.has_value());
    if (!mixer.has_value()) {
        return;
    }
    Snapshots snapshots{*kLayoutRead};
    const auto kCutoff = [&snapshots] {
        return snapshots.effectValue(2, 0, EffectParameter::Cutoff).value_or(-1);
    };
    // The document's mix, before any snapshot.
    RAWFRAME_EXPECT(snapshots.weight("paused") == 0.0F && near(snapshots.busVolume(1), -6) && near(kCutoff(), 1000));
    RAWFRAME_EXPECT(near(snapshots.busVolume(0), 0) && !snapshots.effectValue(0, 0, EffectParameter::Level));

    // Paused over a second: half way at half a second, there at one.
    RAWFRAME_EXPECT(snapshots.activate("paused", 1));
    snapshots.update(0.5F, **mixer);
    RAWFRAME_EXPECT(near(*snapshots.weight("paused"), 0.5F) && near(snapshots.busVolume(1), -13) &&
                    near(kCutoff(), 750));
    snapshots.update(0.5F, **mixer);
    RAWFRAME_EXPECT(near(*snapshots.weight("paused"), 1) && near(snapshots.busVolume(1), -20) && near(kCutoff(), 500));

    // Under water at once, laid over paused: its filter wins, paused's
    // music fader stays.
    RAWFRAME_EXPECT(snapshots.activate("under_water", 0));
    snapshots.update(0.01F, **mixer);
    RAWFRAME_EXPECT(near(kCutoff(), 300) && near(snapshots.busVolume(2), -10) && near(snapshots.busVolume(1), -20));
    // Paused activated again comes to the top.
    RAWFRAME_EXPECT(snapshots.activate("paused", 0));
    snapshots.update(0.01F, **mixer);
    RAWFRAME_EXPECT(near(kCutoff(), 500));

    // Paused released at once: the music back to the document's, the
    // filter under water's. Under water released over two seconds: half
    // way back at one.
    RAWFRAME_EXPECT(snapshots.release("paused", 0));
    snapshots.update(0.01F, **mixer);
    RAWFRAME_EXPECT(near(snapshots.busVolume(1), -6) && near(kCutoff(), 300));
    RAWFRAME_EXPECT(snapshots.release("under_water", 2));
    snapshots.update(1, **mixer);
    RAWFRAME_EXPECT(near(kCutoff(), 650) && near(snapshots.busVolume(2), -5));
    snapshots.update(1, **mixer);
    RAWFRAME_EXPECT(near(kCutoff(), 1000) && near(snapshots.busVolume(2), 0) &&
                    snapshots.weight("under_water") == 0.0F);
    // Every change reached the mixer's queue.
    RAWFRAME_EXPECT((*mixer)->statistics().queueFull == 0);

    // A name no snapshot has, and a time negative or not finite, change
    // nothing.
    RAWFRAME_EXPECT(!snapshots.activate("storm", 1) && !snapshots.release("storm", 1) && !snapshots.weight("storm"));
    RAWFRAME_EXPECT(!snapshots.activate("paused", -1) &&
                    !snapshots.activate("paused", std::numeric_limits<float>::quiet_NaN()) &&
                    !snapshots.release("paused", std::numeric_limits<float>::infinity()));
    snapshots.update(1, **mixer);
    RAWFRAME_EXPECT(snapshots.weight("paused") == 0.0F && near(snapshots.busVolume(1), -6));
}

RAWFRAME_TEST(AWriteTheFullQueueDroppedGoesAgain) {
    const auto kLayoutRead = readLayout(kLayout);
    RAWFRAME_EXPECT(kLayoutRead.has_value());
    if (!kLayoutRead.has_value()) {
        return;
    }
    // A queue of two, filled by a play on the music bus and one fader
    // write before any render takes them.
    auto mixer = Mixer::create(*kLayoutRead, {.commandQueue = 2});
    RAWFRAME_EXPECT(mixer.has_value());
    if (!mixer.has_value()) {
        return;
    }
    Snapshots snapshots{*kLayoutRead};
    RAWFRAME_EXPECT((*mixer)->play(constant(0.5F, 48'000), {.bus = 1}).has_value());
    (*mixer)->setBusVolume(2, 0);
    // Paused at once: its music fader and filter both dropped.
    RAWFRAME_EXPECT(snapshots.activate("paused", 0));
    snapshots.update(0.01F, **mixer);
    const std::uint64_t kDropped = (*mixer)->statistics().queueFull;
    RAWFRAME_EXPECT(kDropped == 2);
    // Once a render took the queue, the next update writes both again,
    // and the music plays at paused's -20 dB.
    render(**mixer, 256);
    snapshots.update(0.01F, **mixer);
    RAWFRAME_EXPECT((*mixer)->statistics().queueFull == kDropped);
    render(**mixer, 256);
    render(**mixer, 256);
    const float kCentre = 0.5F / std::numbers::sqrt2_v<float>;
    RAWFRAME_EXPECT(near((*mixer)->meter(1).peakLeft, gainOf(-20) * kCentre));
    // Written, they are not sent again.
    snapshots.update(0.01F, **mixer);
    RAWFRAME_EXPECT((*mixer)->statistics().queueFull == kDropped);
}
