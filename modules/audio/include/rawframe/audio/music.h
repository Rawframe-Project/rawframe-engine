#pragma once

// Interactive music (the `audio.music` document): clips of layered stems
// on a grid of bars and beats, the transitions between them (at once, on
// the next beat, on the next bar, or at the clip's end, with fades and a
// clip played through on the way), and playlists. `Music` plays a document
// on the mixer's clock, so every stem and every change lands on its frame.
// Presentation only: a client plays it, and nothing here reaches a World.

#include "rawframe/audio/mixer.h"
#include "rawframe/audio/sounds.h"
#include "rawframe/result/result.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::audio {

/// One layer of a clip: a declared sound, by the identity the game's
/// `sound` line gives it, started with its clip; `volume` in decibels
/// trims it. Stems of one name in different clips share the level a game
/// sets for that name.
struct MusicStem {
    std::string name;
    std::uint64_t sound = 0;
    float volume = 0;
};

/// A clip on its grid: `bars` bars of `beatsPerBar` beats at `tempo` beats
/// a minute, its length whatever its stems' tails.
struct MusicClip {
    std::string name;
    double tempo = 120;
    std::uint32_t beatsPerBar = 4;
    std::uint32_t bars = 1;
    std::vector<MusicStem> stems;
};

/// When a change lands: at once, on the next beat, on the next bar, or at
/// the end of the clip playing.
enum class MusicOn : std::uint8_t {
    Now,
    Beat,
    Bar,
    End
};

/// How the music goes from clip `from` (any, for none) to `to`, a clip or
/// a playlist by its place among the names: on `on`, the clip playing
/// fading out over `fadeOut` seconds; then clip `through`, if any, played
/// to its end; then `to`, fading in over `fadeIn` seconds.
struct MusicTransition {
    std::optional<std::size_t> from;
    std::size_t to = 0;
    MusicOn on = MusicOn::Now;
    float fadeOut = 0;
    float fadeIn = 0;
    std::optional<std::size_t> through;
};

/// Clips played one after another, each from the last one's end, round
/// and round; shuffled anew each round when `shuffle`.
struct MusicPlaylist {
    std::string name;
    std::vector<std::size_t> clips;
    bool shuffle = false;
};

/// A read `audio.music` document. A transition's and a playlist's clips are
/// places in `clips`; a transition's `to` is a place in `clips` and then
/// `playlists` after them.
struct MusicDeclaration {
    std::vector<MusicClip> clips;
    std::vector<MusicTransition> transitions;
    std::vector<MusicPlaylist> playlists;
    /// Whether the music goes back to the World's bars where it has parted from
    /// them by more than a clip's start is moved, into the middle of a clip.
    bool resync = false;
};

struct MusicLimits {
    std::size_t maximumClips = 64;
    std::size_t maximumStems = 8;
    std::size_t maximumTransitions = 256;
    std::size_t maximumPlaylists = 32;
    std::size_t maximumPlaylistClips = 64;
    std::size_t maximumNameLength = 64;
    std::uint32_t maximumBars = 1024;
    std::uint32_t maximumBeatsPerBar = 32;
    double lowestTempo = 20;
    double highestTempo = 400;
    float longestFade = 60;
};

/// Reads an `audio.music` document of format version 1 in its declared
/// order. Refusals are `rawframe.document` errors naming the field by its
/// path.
[[nodiscard]] result::Result<MusicDeclaration> readMusic(std::string_view text, const MusicLimits& limits = {});

/// Whether a stem may be `sound`: heard flat, all there when its clip begins and
/// in step with it, so neither spatial nor on demand, whose first play is missed,
/// nor begun anywhere in its wave, nor at a drawn pitch.
[[nodiscard]] bool playsAsStem(const SoundDeclaration& sound) noexcept;

/// Where the music is: the clip sounding, and in it the bar and the beat in
/// the bar, from nought, and how far into that beat, nought to one.
struct MusicPosition {
    std::optional<std::size_t> clip;
    std::uint64_t bar = 0;
    std::uint32_t beat = 0;
    double fraction = 0;
};

struct MusicSettings {
    /// How far ahead of the mixer's clock a change is handed to the mixer:
    /// more than an update's seconds and the output's buffer.
    float leadSeconds = 0.2F;
    /// A change asked for lands no sooner than this after the clock, so
    /// every stem it starts reaches the mixer before its frame.
    float marginSeconds = 0.05F;
};

struct MusicStatistics {
    /// Clips begun, through clips among them.
    std::uint64_t clips = 0;
    /// Times a clip was taken up at the World's place.
    std::uint64_t takenUp = 0;
    /// Stem plays the Sounds refused (no voice, a full concurrency set).
    std::uint64_t refused = 0;
};

class Music {
public:
    /// Plays `declaration` through `sounds` on `mixer`'s clock, each stem
    /// the sound at its place in `stems`: every clip's stems in order, then
    /// the next clip's. Refuses a stem's sound the Sounds lack or one no stem
    /// may be (`playsAsStem`), and a count of stems unlike the declaration's.
    [[nodiscard]] static result::Result<std::unique_ptr<Music>> create(Sounds& sounds,
                                                                       Mixer& mixer,
                                                                       MusicDeclaration declaration,
                                                                       std::span<const std::size_t> stems,
                                                                       const MusicSettings& settings = {});

    Music(const Music&) = delete;
    Music& operator=(const Music&) = delete;
    ~Music();

    // The music goes to one thing at a time: the clip or the playlist that
    // plays, or that a through clip leads to, or silence. A change waits
    // for its frame beside it, one at most. What is asked, against both:
    //
    //                  asked for        asked for        asked for   silence
    //                  where it goes    where the change  another
    //                                   goes
    //   silent         nothing          nothing          begins      nothing
    //   silent, a      the start is     nothing          the start   the start is
    //    start waits    dropped                           is another  dropped
    //   goes to A      nothing          -                by A's way  fades out
    //   goes to A, a   the change is    nothing          the change  fades out
    //    change waits   dropped                           is another
    //
    // A change whose frame went by unhanded, and a clip whose end did, as
    // after a stall, land on the next of what they were to land on: missed
    // clips are not played, and the bars go on as if they had been.
    //
    // The World's bars. The mixer's clock and the World's are two, and the World
    // may stand while the music plays. So a clip that begins within 30 ms of the
    // World's bar, in its own tempo, begins on it (one within 5 ms is left where
    // the clip before it ends). Music further off, by its transition or a pause,
    // keeps its own bars; that of a document with `resync` begins a clip as far
    // into its first bar as the World is, and a clip that plays is taken up on
    // the next beat where the World is by now.

    /// Goes to the clip or the playlist `name` by the transition from the
    /// clip playing to it (the first naming that clip, then the first
    /// naming none), or at once without fades if no transition names it;
    /// with nothing playing, it begins at once, fading in as the transition
    /// says, through no clip on the way; and given `from`, the World's time in
    /// seconds its bars begin at, on the next of them, the first at the soonest,
    /// in the bars of the first clip it plays. Asked for what a change already
    /// goes to, or for what plays, it goes on, by the bars from `from`, and a
    /// change that waited beside what plays is dropped. False for a name the
    /// document lacks.
    bool play(std::string_view name, std::optional<double> from = std::nullopt);
    /// The World's time now, in seconds, as the player is shown it: once a frame,
    /// before `play`. Without it the music keeps its own bars.
    void worldAt(double seconds);
    /// Fades the music out over `fade` seconds, on `on`; a start from
    /// silence that waits is dropped.
    void stop(float fade, MusicOn on = MusicOn::Now);
    /// Every stem named `stem`, now and in clips to come, moves to
    /// `decibels` (at most +24, silence at -80 and below) over `seconds`, in a
    /// straight line of gain. False for a name no stem has.
    bool setLevel(std::string_view stem, float decibels, float seconds);

    /// Once a frame, after the Sounds' update: hands the mixer what lands
    /// within the lead, and moves levels and fades on.
    void update(float seconds);

    /// Where the music is by the mixer's clock.
    [[nodiscard]] MusicPosition position() const;
    [[nodiscard]] const MusicStatistics& statistics() const noexcept;

private:
    struct State;
    explicit Music(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::audio
