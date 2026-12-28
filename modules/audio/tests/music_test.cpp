// Interactive music: the `audio.music` document read and refused field by
// field, and a player whose stems begin together on their frame, whose
// changes land on the beat, the bar or the clip's end, through a clip on
// the way, with levels, fades and playlists, by the mixer's clock.

#include "rawframe/audio/music.h"
#include "rawframe/document/errors.h"
#include "rawframe/test/test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <optional>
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
    /// How far the World's time is ahead of the mixer's, in seconds.
    std::optional<double> world;

    /// `music` read, its stems constant, or with `change` made to each sound.
    explicit Player(const std::string& text = std::string{kMusic}, void (*change)(LoadedSound&) = nullptr) {
        layout.buses.push_back(Bus{.id = 1, .name = "master", .role = Role::Master, .parent = 0});
        mixer = *Mixer::create(layout, {});
        sounds = *Sounds::create(*mixer, layout, {});
        // A bar at 120 a minute is two seconds: 96,000 frames; a beat
        // 24,000.
        std::vector<std::size_t> stems;
        for (LoadedSound sound :
             {constant(0.2F, 96'000), constant(0.1F, 96'000), constant(0.4F, 96'000), constant(0.8F, 24'000)}) {
            if (change != nullptr) {
                change(sound);
            }
            stems.push_back(*sounds->add(std::move(sound)));
        }
        auto read = readMusic(text);
        RAWFRAME_EXPECT(read.has_value());
        if (read.has_value()) {
            music = *Music::create(*sounds, *mixer, std::move(*read), stems);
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
            show();
            music->update(0.01F);
        }
    }

    /// What the World shows now, to the music.
    void show() const {
        if (world) {
            music->worldAt((static_cast<double>(mixer->clock()) / 48'000) + *world);
        }
    }

    /// The largest step from one sample to the next, `from` one frame `until`
    /// another.
    [[nodiscard]] float steepest(std::size_t from, std::size_t until) const {
        float most = 0;
        for (std::size_t frame = from; frame < until; ++frame) {
            most = std::max(most, std::abs(left[frame + 1] - left[frame]));
        }
        return most;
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
    const auto kShown = [&player](double run) {
        player.world = run - (static_cast<double>(player.mixer->clock()) / 48'000);
        player.show();
    };
    kShown(1.5);
    RAWFRAME_EXPECT(player.music->play("calm", 0));
    player.music->update(0);
    player.run(33'600);
    RAWFRAME_EXPECT(player.left[28'799] == 0 && near(player.left[28'800], heard(0.3F)));
    player.music->stop(0);
    player.run(43'200);
    // 1.99 s in: a bar's start too near for the margin, so the next one.
    kShown(1.99);
    RAWFRAME_EXPECT(player.music->play("calm", 0));
    player.music->update(0);
    player.run(43'200 + 480 + 96'000 + 4800);
    RAWFRAME_EXPECT(player.left[43'200 + 480 + 96'000 - 1] == 0 &&
                    near(player.left[43'200 + 480 + 96'000], heard(0.3F)));
    player.music->stop(0);
    player.run(153'600);
    // More than a bar before the grid begins: calm begins with it. Asked
    // for near its start, before a frame of it sounds, chase takes its place
    // there; and nothing begins of what silence was asked for meanwhile.
    // The World's time is read better as it waits, 20 ms ahead of the first
    // reading, and so is the bar.
    kShown(-2.5);
    RAWFRAME_EXPECT(player.music->play("calm", 0));
    *player.world += 0.02;
    player.run(268'800);
    RAWFRAME_EXPECT(player.music->play("chase"));
    player.run(278'400);
    RAWFRAME_EXPECT(player.left[272'600] == 0 && near(player.left[272'680], heard(0.4F * 0.70795F)));
    // A shuffled playlist begins on the bars of the clip it plays first: 0.3 s
    // into the World's, the hit's next is at half a second, calm's at two.
    std::string shuffled = with("        \"chase\"\n      ]", "        \"hit\"\n      ],\n      \"shuffle\": true");
    Player random{shuffled};
    bool calm = false;
    bool hit = false;
    for (int start = 0; start < 12 && random.music != nullptr; ++start) {
        const std::uint64_t kAsked = random.mixer->clock();
        random.world = 0.3 - (static_cast<double>(kAsked) / 48'000);
        random.show();
        RAWFRAME_EXPECT(random.music->play("round", 0));
        random.music->update(0);
        random.run(kAsked + 105'600);
        const bool kHit = random.left[kAsked + 14'400] != 0;
        (kHit ? hit : calm) = true;
        const std::size_t kFrom = kAsked + (kHit ? 9600 : 81'600);
        RAWFRAME_EXPECT(random.left[kFrom - 1] == 0 && random.left[kFrom + 9600] != 0);
        random.music->stop(0);
        random.run(random.mixer->clock() + 9600);
    }
    RAWFRAME_EXPECT(calm && hit);
}

RAWFRAME_TEST(MusicGoesBackToTheWorldsBars) {
    // Stems that say where in their bar they are: from 0.1 up to 0.9 of what is
    // heard, a step up at each start.
    const auto kSlope = [](LoadedSound& sound) {
        auto clip = std::make_shared<Clip>(*sound.clips[0]);
        for (std::size_t frame = 0; frame < clip->samples.size(); ++frame) {
            clip->samples[frame] = 0.3F * (0.1F + (0.8F * static_cast<float>(frame) / 96'000.0F));
        }
        sound.clips[0] = std::move(clip);
    };
    const auto kPlace = [](const Player& player, std::uint64_t frame) {
        return ((player.left[frame] / heard(0.6F)) - 0.1F) / 0.8F * 96'000.0F;
    };
    for (const bool kResync : {false, true}) {
        Player player{kResync ? with("\"clips\": [\n        \"calm\",\n        \"chase\"\n      ]\n    }\n  ]",
                                     "\"clips\": [\n        \"calm\",\n        \"chase\"\n      ]\n    }\n  ],\n  "
                                     "\"resync\": true")
                              : std::string{kMusic},
                      kSlope};
        if (player.music == nullptr) {
            return;
        }
        // Bars at frames 0, 96,000 and so on.
        player.world = 0;
        player.run(4800);
        RAWFRAME_EXPECT(player.music->play("calm", 0));
        player.run(200'000);
        RAWFRAME_EXPECT(std::abs(kPlace(player, 199'000) - 7000) < 20);
        // The World 10 ms ahead, as two clocks come to be: the next clip begins
        // so much sooner.
        player.world = 0.01;
        player.run(300'000);
        RAWFRAME_EXPECT(std::abs(kPlace(player, 299'000) - 11'480) < 240);
        // The World stood for 0.7 s, the music did not. It plays on by its own
        // bars, unless its document has it go back: then on the next beat, a
        // second after the World went on, where the World is.
        for (int step = 0; step < 70; ++step) {
            player.run(player.mixer->clock() + 480);
            *player.world -= 0.01;
        }
        const std::uint64_t kWentOn = player.mixer->clock();
        player.run(kWentOn + 87'000);
        const auto kFrame = static_cast<double>(player.mixer->clock() - 1);
        const double kWorld = std::fmod(kFrame + (*player.world * 48'000), 96'000);
        const double kOwn = std::fmod(kFrame + 480, 96'000);
        const float kHeard = kPlace(player, player.mixer->clock() - 1);
        std::printf("resync %d: heard at %.0f, the World at %.0f, its own bars at %.0f\n",
                    kResync ? 1 : 0,
                    static_cast<double>(kHeard),
                    kWorld,
                    kOwn);
        RAWFRAME_EXPECT(std::abs(kHeard - (kResync ? kWorld : kOwn)) < 240);
        RAWFRAME_EXPECT(player.music->statistics().takenUp == (kResync ? 1 : 0));
        // Between one start of the clip and the next it fell where it was and rose where it went,
        // with no click.
        RAWFRAME_EXPECT(player.steepest(kWentOn + 55'000, kWentOn + 83'000) < 0.002F);
    }
}

RAWFRAME_TEST(NoStemStepsWhereItsClipGoesRound) {
    // Stems that loop, as music's do, in clips of two seconds.
    const auto kLoops = [](LoadedSound& sound) {
        sound.declaration.loop = true;
    };
    Player player{with("\"fadeIn\": 0.5", "\"fadeIn\": 4"), kLoops};
    if (player.music == nullptr) {
        return;
    }
    // A fade in longer than its first clip goes on through the next: half way
    // at the first one's end.
    RAWFRAME_EXPECT(player.music->play("round"));
    player.music->update(0);
    player.run(2400 + 192'000 + 9600);
    RAWFRAME_EXPECT(std::abs(player.left[2400 + 96'000 + 960] - heard(0.4F * 0.70795F * 0.505F)) < 0.003F &&
                    player.steepest(2401, 2400 + 95'900) < 0.001F);
    // Calm, from 194,400 to 290,400: its pads fade over a second across its
    // end, and go no faster there.
    player.run(271'200);
    RAWFRAME_EXPECT(player.music->play("calm"));
    player.run(300'000);
    player.run(460'800);
    RAWFRAME_EXPECT(player.music->position().clip == 0);
    const auto kEnd = [&player] {
        const MusicPosition kAt = player.music->position();
        return player.mixer->clock() +
               static_cast<std::uint64_t>((4 - static_cast<double>(kAt.beat) - kAt.fraction) * 24'000);
    };
    const std::uint64_t kRound = kEnd();
    player.run(kRound - 24'000);
    RAWFRAME_EXPECT(player.music->setLevel("pads", -80, 1) && player.music->setLevel("drums", -80, 1));
    // A long frame that is over as they are asked for takes nothing of their second.
    player.music->update(0.9F);
    player.run(kRound + 48'000);
    std::printf("the steepest step as the stems go: %.5f; half way %.4f of %.4f\n",
                static_cast<double>(player.steepest(kRound - 24'000, kRound + 28'800)),
                static_cast<double>(player.left[kRound]),
                static_cast<double>(heard(0.3F)));
    RAWFRAME_EXPECT(player.steepest(kRound - 24'000, kRound + 28'800) < 0.003F &&
                    std::abs(player.left[kRound] - heard(0.15F)) < 0.01F && player.left[kRound + 28'800] < 1e-5F);
    // Asked to stop at the end a tenth of a second before it, over half a
    // second: it fades from there, and is not cut.
    RAWFRAME_EXPECT(player.music->setLevel("pads", 0, 0) && player.music->setLevel("drums", 0, 0));
    const std::uint64_t kLast = kEnd();
    player.run(kLast - 4800);
    player.music->stop(0.5F, MusicOn::End);
    player.run(kLast + 48'000);
    RAWFRAME_EXPECT(near(player.left[kLast - 1], heard(0.3F)) &&
                    std::abs(player.left[kLast + 12'000] - heard(0.15F)) < 0.002F && player.left[kLast + 24'100] == 0);
}

RAWFRAME_TEST(ALoopIsCutOnlyWhereItsWaveGoesOn) {
    // Loops of calm's two seconds, each a tone that goes round without a step and
    // stands at a height of its own at the clip's end: a cut there is a step from
    // that to the wave's start, silence.
    struct Loop {
        std::string_view name;
        /// Its wave's frames, and the tone's rounds a second.
        std::size_t frames;
        double tone;
        std::optional<float> from;
        std::optional<float> to;
        /// The first of two variants begins at its height, the second at silence.
        bool variants = false;
    };
    for (const Loop& loop : {Loop{"goes in twice", 48'000, 98, std::nullopt, std::nullopt},
                             Loop{"goes in two times and two thirds", 36'000, 74 / 0.75, std::nullopt, std::nullopt},
                             Loop{"loops from within", 96'000, 74 / 0.75, 0.25F, 1.0F},
                             Loop{"has two variants", 48'000, 98, std::nullopt, std::nullopt, true}}) {
        static const Loop* made = nullptr;
        made = &loop;
        Player player{
            std::string{kMusic}, [](LoadedSound& sound) {
                const auto kTone = [](double turned) {
                    auto clip = std::make_shared<Clip>();
                    for (std::size_t frame = 0; frame < made->frames; ++frame) {
                        const double kTurns = (static_cast<double>(frame) / 48'000 * made->tone) + turned;
                        clip->samples.push_back(0.2F * static_cast<float>(std::sin(2 * std::numbers::pi * kTurns)));
                    }
                    return clip;
                };
                sound.clips = {kTone(made->variants ? 0.25 : 0)};
                sound.declaration.loop = true;
                sound.declaration.loopStart = made->from;
                sound.declaration.loopEnd = made->to;
                if (made->variants) {
                    sound.clips.push_back(kTone(0));
                    sound.declaration.variants.push_back(Variant{.resource = base::Bits128{.high = 0, .low = 2}});
                    sound.declaration.selection = Selection::Sequential;
                }
            }};
        if (player.music == nullptr) {
            return;
        }
        RAWFRAME_EXPECT(player.music->play("calm"));
        player.music->update(0);
        player.run(110'400);
        const float kStep = player.steepest(97'000, 100'000);
        std::printf("a loop that %.*s: the largest step at the clip's end %.4f\n",
                    static_cast<int>(loop.name.size()),
                    loop.name.data(),
                    static_cast<double>(kStep));
        // The tone itself moves by 0.0037 a sample, twice that where one fades
        // under the other.
        RAWFRAME_EXPECT(kStep < 0.009F);
    }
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
    LoadedSound anywhere = constant(0.5F, 100);
    anywhere.declaration.loop = true;
    anywhere.declaration.loopBegin = LoopBegin::Anywhere;
    const std::vector<std::size_t> kWithAnywhere = {kFlat, *sounds->add(std::move(anywhere)), kFlat, kFlat};
    RAWFRAME_EXPECT(!Music::create(*sounds, *mixer, *kRead, kShort).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kWithSpatial).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kWithLate).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kMissing).has_value() &&
                    !Music::create(*sounds, *mixer, *kRead, kWithAnywhere).has_value());
}
