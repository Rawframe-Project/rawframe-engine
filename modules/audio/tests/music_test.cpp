// Interactive music: the `audio.music` document read and refused field by
// field, and a player whose stems begin together on their frame, whose
// changes land on the beat, the bar or the clip's end, through a clip on
// the way, with levels, fades and playlists, by the mixer's clock.

#include "rawframe/audio/music.h"
#include "rawframe/document/errors.h"
#include "rawframe/test/test.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawframe;
using namespace rawframe::audio;

namespace {

constexpr std::string_view kMusic = R"({
  "kind": "audio.music",
  "formatVersion": 1,
  "clips": [
    {
      "name": "calm",
      "tempo": 120,
      "bars": 1,
      "stems": [
        {
          "name": "pads",
          "sound": "00000000000000a1"
        },
        {
          "name": "drums",
          "sound": "00000000000000a2"
        }
      ]
    },
    {
      "name": "chase",
      "tempo": 120,
      "bars": 1,
      "stems": [
        {
          "name": "pads",
          "sound": "00000000000000b1",
          "volume": -3
        }
      ]
    },
    {
      "name": "hit",
      "tempo": 120,
      "beatsPerBar": 1,
      "bars": 1,
      "stems": [
        {
          "name": "hit",
          "sound": "00000000000000c1"
        }
      ]
    }
  ],
  "transitions": [
    {
      "from": "calm",
      "to": "chase",
      "on": "bar"
    },
    {
      "to": "calm",
      "on": "beat",
      "through": "hit"
    },
    {
      "to": "round",
      "fadeIn": 0.5
    }
  ],
  "playlists": [
    {
      "name": "round",
      "clips": [
        "calm",
        "chase"
      ]
    }
  ]
}
)";

std::string with(std::string_view from, std::string_view to) {
    std::string text{kMusic};
    const std::size_t kAt = text.find(from);
    RAWFRAME_EXPECT(kAt != std::string::npos);
    if (kAt != std::string::npos) {
        text.replace(kAt, from.size(), to);
    }
    return text;
}

std::pair<document::DocumentError, std::string> refusalOf(const std::string& text) {
    const auto kRead = readMusic(text);
    if (kRead.has_value()) {
        return {document::DocumentError{}, ""};
    }
    std::string where;
    for (const auto& field : kRead.error().context()) {
        if (field.key == "path") {
            where = field.value;
        }
    }
    return {static_cast<document::DocumentError>(kRead.error().code().value), where};
}

/// A mono clip of one value, `frames` long at 48 kHz.
LoadedSound constant(float value, std::size_t frames) {
    auto clip = std::make_shared<Clip>();
    clip->samples.assign(frames, value);
    LoadedSound sound{.declaration = {}, .clips = {clip}, .cooked = {}};
    sound.declaration.variants.push_back(Variant{.resource = base::Bits128{.high = 0, .low = 1}});
    return sound;
}

/// A mixer, the stems' sounds, and the music, run ten milliseconds at a
/// time, keeping every left sample by its mixer frame.
struct Player {
    Layout layout;
    std::unique_ptr<Mixer> mixer;
    std::unique_ptr<Sounds> sounds;
    std::unique_ptr<Music> music;
    std::vector<float> left;

    Player() {
        layout.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
        mixer = *Mixer::create(layout, {});
        sounds = *Sounds::create(*mixer, layout, {});
        // A bar at 120 a minute is two seconds: 96,000 frames; a beat
        // 24,000.
        const std::vector<std::size_t> kStems = {*sounds->add(constant(0.2F, 96'000)),
                                                 *sounds->add(constant(0.1F, 96'000)),
                                                 *sounds->add(constant(0.4F, 96'000)),
                                                 *sounds->add(constant(0.8F, 24'000))};
        auto read = readMusic(kMusic);
        RAWFRAME_EXPECT(read.has_value());
        if (read.has_value()) {
            music = *Music::create(*sounds, *mixer, std::move(*read), kStems);
            music->update(0);
        }
    }

    void run(std::uint64_t until) {
        std::vector<float> out(960);
        while (mixer->clock() < until) {
            mixer->render(out);
            for (std::size_t frame = 0; frame < out.size() / 2; ++frame) {
                left.push_back(out[frame * 2]);
            }
            sounds->update(0.01F);
            music->update(0.01F);
        }
    }
};

/// A mono value as the left side hears it, panned to the middle.
float heard(float value) {
    return value * std::cos(std::numbers::pi_v<float> / 4.0F);
}

bool near(float value, float expected) {
    return std::abs(value - expected) < 1e-4F;
}

} // namespace

RAWFRAME_TEST(AMusicDocumentReads) {
    const auto kRead = readMusic(kMusic);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    const MusicDeclaration& kDeclared = *kRead;
    RAWFRAME_EXPECT(kDeclared.clips.size() == 3 && kDeclared.clips[0].name == "calm" &&
                    kDeclared.clips[0].tempo == 120 && kDeclared.clips[0].beatsPerBar == 4 &&
                    kDeclared.clips[0].bars == 1 && kDeclared.clips[0].stems.size() == 2 &&
                    kDeclared.clips[0].stems[1].name == "drums" && kDeclared.clips[0].stems[1].sound == 0xa2 &&
                    kDeclared.clips[1].stems[0].volume == -3 && kDeclared.clips[2].beatsPerBar == 1);
    RAWFRAME_EXPECT(kDeclared.transitions.size() == 3 && kDeclared.transitions[0].from == 0 &&
                    kDeclared.transitions[0].to == 1 && kDeclared.transitions[0].on == MusicOn::Bar &&
                    !kDeclared.transitions[1].from && kDeclared.transitions[1].through == 2 &&
                    kDeclared.transitions[1].on == MusicOn::Beat && kDeclared.transitions[2].to == 3 &&
                    kDeclared.transitions[2].fadeIn == 0.5F && kDeclared.transitions[2].on == MusicOn::Now);
    RAWFRAME_EXPECT(kDeclared.playlists.size() == 1 &&
                    (kDeclared.playlists[0].clips == std::vector<std::size_t>{0, 1}) &&
                    !kDeclared.playlists[0].shuffle);
}

RAWFRAME_TEST(EveryMusicRuleIsRefusedAtItsField) {
    using document::DocumentError;
    struct Case {
        std::string_view from;
        std::string_view to;
        DocumentError error;
        std::string_view where;
    };
    const std::vector<Case> kCases = {
        {"\"audio.music\"", "\"audio.sound\"", DocumentError::Invalid, "$.kind"},
        {"\"name\": \"chase\"", "\"name\": \"calm\"", DocumentError::Invalid, "$.clips[1].name"},
        {"\"name\": \"round\"", "\"name\": \"hit\"", DocumentError::Invalid, "$.playlists[0].name"},
        {"\"name\": \"calm\"", "\"name\": \"Calm\"", DocumentError::Invalid, "$.clips[0].name"},
        {"\"tempo\": 120,\n      \"bars\": 1,\n      \"stems\": [\n        {\n          \"name\": \"pads\",\n          "
         "\"sound\": \"00000000000000a1\"",
         "\"tempo\": 401,\n      \"bars\": 1,\n      \"stems\": [\n        {\n          \"name\": \"pads\",\n          "
         "\"sound\": \"00000000000000a1\"",
         DocumentError::Invalid,
         "$.clips[0].tempo"},
        {"\"beatsPerBar\": 1", "\"beatsPerBar\": 33", DocumentError::Invalid, "$.clips[2].beatsPerBar"},
        {"\"beatsPerBar\": 1", "\"beatsPerBar\": 4", DocumentError::NotCanonical, "$.clips[2].beatsPerBar"},
        {"\"name\": \"drums\"", "\"name\": \"pads\"", DocumentError::Invalid, "$.clips[0].stems[1].name"},
        {"\"00000000000000a2\"", "\"0000000000000000\"", DocumentError::Invalid, "$.clips[0].stems[1].sound"},
        {"\"volume\": -3", "\"volume\": 30", DocumentError::Invalid, "$.clips[1].stems[0].volume"},
        {"\"volume\": -3", "\"volume\": 0", DocumentError::NotCanonical, "$.clips[1].stems[0].volume"},
        {"\"from\": \"calm\"", "\"from\": \"round\"", DocumentError::Invalid, "$.transitions[0].from"},
        {"\"to\": \"chase\"", "\"to\": \"nowhere\"", DocumentError::Invalid, "$.transitions[0].to"},
        {"\"on\": \"bar\"", "\"on\": \"now\"", DocumentError::NotCanonical, "$.transitions[0].on"},
        {"\"on\": \"bar\"", "\"on\": \"bars\"", DocumentError::Invalid, "$.transitions[0].on"},
        {"\"through\": \"hit\"", "\"through\": \"round\"", DocumentError::Invalid, "$.transitions[1].through"},
        {"\"fadeIn\": 0.5", "\"fadeIn\": 61", DocumentError::Invalid, "$.transitions[2].fadeIn"},
        {"\"to\": \"round\"", "\"to\": \"calm\"", DocumentError::Invalid, "$.transitions[2].to"},
        {"\"calm\",\n        \"chase\"",
         "\"calm\",\n        \"round\"",
         DocumentError::Invalid,
         "$.playlists[0].clips[1]"},
    };
    for (const Case& kCase : kCases) {
        const auto [kError, kWhere] = refusalOf(with(kCase.from, kCase.to));
        RAWFRAME_EXPECT(kError == kCase.error && kWhere == kCase.where);
        if (kError != kCase.error || kWhere != kCase.where) {
            std::printf("  %.*s: got %s\n", static_cast<int>(kCase.to.size()), kCase.to.data(), kWhere.c_str());
        }
    }
}

RAWFRAME_TEST(MusicLandsOnTheFrameTheBeatAndTheBar) {
    Player player;
    if (player.music == nullptr) {
        return;
    }
    // At once: the margin on, 2,400 frames, both stems together.
    RAWFRAME_EXPECT(player.music->play("calm") && !player.music->play("nowhere"));
    player.music->update(0);
    player.run(62'400);
    RAWFRAME_EXPECT(player.left[2399] == 0 && near(player.left[2400], heard(0.3F)));
    // Two and a half beats in.
    const MusicPosition kAt = player.music->position();
    RAWFRAME_EXPECT(kAt.clip == 0 && kAt.bar == 0 && kAt.beat == 2 && std::abs(kAt.fraction - 0.5) < 1e-9);
    // From calm, on the bar: its end, at frame 98,400.
    RAWFRAME_EXPECT(player.music->play("chase"));
    player.run(124'800);
    RAWFRAME_EXPECT(near(player.left[98'399], heard(0.3F)) && near(player.left[98'400], heard(0.4F * 0.70795F)));
    // The pads down 6 dB, in every clip from here on.
    RAWFRAME_EXPECT(player.music->setLevel("pads", -6.0206F, 0) && !player.music->setLevel("bells", 0, 0));
    player.run(129'600);
    RAWFRAME_EXPECT(near(player.left[129'599], heard(0.2F * 0.70795F)));
    // To calm, on the beat (chase's from 98,400: the next is 146,400),
    // through the hit to its end, then calm.
    RAWFRAME_EXPECT(player.music->play("calm"));
    player.run(220'800);
    RAWFRAME_EXPECT(near(player.left[146'399], heard(0.2F * 0.70795F)) && near(player.left[146'641], heard(0.8F)) &&
                    near(player.left[170'399], heard(0.8F)) && near(player.left[170'400], heard(0.2F)));
    const MusicPosition kCalm = player.music->position();
    RAWFRAME_EXPECT(kCalm.clip == 0 && kCalm.bar == 0 && kCalm.beat == 2);
    // Chase asked for and then calm again: calm plays on, with no hit at
    // its next beat, frame 242,400.
    RAWFRAME_EXPECT(player.music->play("chase") && player.music->play("calm"));
    player.run(244'800);
    RAWFRAME_EXPECT(near(player.left[243'600], heard(0.2F)));
    // Stopped at its end: calm's bar, round again from 170,400, ends at
    // 266,400.
    player.music->stop(0, MusicOn::End);
    player.run(288'000);
    RAWFRAME_EXPECT(near(player.left[266'399], heard(0.2F)) && player.left[266'640] == 0 &&
                    !player.music->position().clip);
    RAWFRAME_EXPECT(player.music->statistics().clips == 4 && player.music->statistics().refused == 0);
}

RAWFRAME_TEST(APlaylistFadesInAndGoesRound) {
    Player player;
    if (player.music == nullptr) {
        return;
    }
    // From nothing, at once, fading in over half a second: calm, chase,
    // calm.
    RAWFRAME_EXPECT(player.music->play("round"));
    player.music->update(0);
    player.run(2400 + 192'000 + 4800);
    RAWFRAME_EXPECT(player.left[2400] < heard(0.3F) * 0.01F && player.left[2400 + 4800] > 0 &&
                    player.left[2400 + 4800] < heard(0.3F) * 0.25F && near(player.left[2400 + 95'999], heard(0.3F)) &&
                    near(player.left[2400 + 96'000], heard(0.4F * 0.70795F)) &&
                    near(player.left[2400 + 192'000], heard(0.3F)));
    // Asked for again, it goes on as it is.
    RAWFRAME_EXPECT(player.music->play("round"));
    player.run(2400 + 192'000 + 9600);
    RAWFRAME_EXPECT(near(player.left[2400 + 192'000 + 9599], heard(0.3F)) && player.music->statistics().clips == 3);
    // Not updated for five clips, it plays one of them, from the next bar.
    std::vector<float> out(960);
    while (player.mixer->clock() < 2400 + (8 * 96'000) + 4800) {
        player.mixer->render(out);
    }
    player.left.resize(player.mixer->clock());
    player.run(2400 + (9 * 96'000) + 4800);
    RAWFRAME_EXPECT(player.left[2400 + (9 * 96'000) - 1] == 0 && player.left[2400 + (9 * 96'000)] > 0 &&
                    player.music->statistics().clips == 4);
}

RAWFRAME_TEST(FromSilenceMusicKeepsTheWorldsBar) {
    Player player;
    if (player.music == nullptr) {
        return;
    }
    player.run(4800);
    // The World's grid 1.5 s into a two-second bar: calm begins half a
    // second on, at frame 28,800.
    RAWFRAME_EXPECT(player.music->play("calm", 1.5));
    player.music->update(0);
    player.run(33'600);
    RAWFRAME_EXPECT(player.left[28'799] == 0 && near(player.left[28'800], heard(0.3F)));
    player.music->stop(0);
    player.run(43'200);
    // 1.99 s in: a bar's start too near for the margin, so the next one.
    RAWFRAME_EXPECT(player.music->play("calm", 1.99));
    player.music->update(0);
    player.run(43'200 + 480 + 96'000 + 4800);
    RAWFRAME_EXPECT(player.left[43'200 + 480 + 96'000 - 1] == 0 &&
                    near(player.left[43'200 + 480 + 96'000], heard(0.3F)));
    player.music->stop(0);
    player.run(153'600);
    // More than a bar before the grid begins: calm begins with it. Asked
    // for near its start, before a frame of it sounds, chase takes its place
    // there; and nothing begins of what silence was asked for meanwhile.
    RAWFRAME_EXPECT(player.music->play("calm", -2.5));
    player.run(268'800);
    RAWFRAME_EXPECT(player.music->play("chase"));
    player.run(278'400);
    RAWFRAME_EXPECT(player.left[273'599] == 0 && near(player.left[273'600], heard(0.4F * 0.70795F)));
}

RAWFRAME_TEST(MusicIsRefusedSoundsItCannotPlay) {
    Layout layout;
    layout.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
    auto mixer = *Mixer::create(layout, {});
    auto sounds = *Sounds::create(*mixer, layout, {});
    LoadedSound spatial = constant(0.5F, 100);
    spatial.declaration.attenuation = Attenuation{.minimumDistance = 1, .maximumDistance = 10};
    LoadedSound late = constant(0.5F, 100);
    late.declaration.loading = Loading::OnDemand;
    const std::size_t kLate = *sounds->add(std::move(late));
    const std::size_t kFlat = *sounds->add(constant(0.5F, 100));
    const std::size_t kSpatial = *sounds->add(std::move(spatial));
    const auto kRead = readMusic(kMusic);
    RAWFRAME_EXPECT(kRead.has_value());
    if (!kRead.has_value()) {
        return;
    }
    const std::vector<std::size_t> kShort = {kFlat, kFlat, kFlat};
    const std::vector<std::size_t> kWithSpatial = {kFlat, kSpatial, kFlat, kFlat};
    const std::vector<std::size_t> kWithLate = {kFlat, kLate, kFlat, kFlat};
    const std::vector<std::size_t> kMissing = {kFlat, kFlat, kFlat, 9};
    RAWFRAME_EXPECT(!Music::create(*sounds, *mixer, *kRead, kShort).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kWithSpatial).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kWithLate).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kMissing).has_value());
}
