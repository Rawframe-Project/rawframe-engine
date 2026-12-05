#pragma once

// What Studio tells a scene's preview to show, kept apart
// from the shell, as the preview is told it again whenever one is attached;
// and the game played in the viewport.

#include "rawframe/render/capture.h"
#include "rawframe/texture/texture.h"
#include "rawframe/world_tooling/forwarding.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::studio {

/// Whether `menu` is one of the viewport's pills, and whether the pill
/// lists `command`.
[[nodiscard]] bool isPill(std::string_view menu);
[[nodiscard]] bool pillLists(std::string_view pill, std::string_view command);

struct PreviewShown {
    /// The layers the preview leaves out, and how many times a
    /// preview was told.
    std::vector<std::uint32_t> hiddenLayers;
    std::uint64_t layersHidden = 0;
    /// How the preview draws, by the renderer's name, and how many
    /// times a preview took it.
    std::string viewMode = "lit";
    std::uint64_t modesShown = 0;
    /// Bookmarks kept and gone to.
    std::uint64_t bookmarksKept = 0;
    std::uint64_t bookmarksVisited = 0;
    /// How many views the preview shows, and how many times a preview
    /// split so.
    std::uint8_t views = 1;
    std::uint64_t splitsShown = 0;
    /// The overlays the preview draws, by name, and how many times a
    /// preview took them.
    std::vector<std::string> overlays;
    std::uint64_t overlaysShown = 0;
};

/// The image key the viewport's picture is drawn under.
inline constexpr std::uint64_t kViewportImage = 0x5649455750ULL;
/// The pictures a Play streams before the textures its client shares are
/// opened: the start screen's tile is kept from the twelfth.
inline constexpr std::uint64_t kSharedAfter = 12;

/// The game played in the viewport: whether it plays there,
/// the picture shown, the stream it comes through, and how many were shown; and what lands on the viewport handed to
/// it, how many events, and how many records the preview took.
struct PlayedViewport {
    bool inViewport = false;
    std::shared_ptr<const texture::Texture> picture;
    /// The stream its pictures come through, and the file it reads.
    std::optional<render::PictureStreamReader> stream;
    std::filesystem::path streamed;
    /// The textures its client shares its pictures through, where it does,
    /// followed for the launch they belong to; the picture is drawn from
    /// the one shown rather than from the stream.
    std::optional<render::SharedPicturesReader> shared;
    std::uint64_t sharedPlay = 0;
    int sharedLaunch = 0;
    /// Drops the reader unless it was made for play `play`'s launch
    /// `launch`, and keeps those as the ones a reader made next is for: a
    /// new Play counts its launches from one again, and its client's first
    /// generation is opened anew, never taken for the last client's.
    void keepSharedFor(std::uint64_t play, int launch) noexcept {
        if (sharedPlay != play || sharedLaunch != launch) {
            shared.reset();
        }
        sharedPlay = play;
        sharedLaunch = launch;
    }
    /// The shared pictures shown in all, and why the last generation was
    /// refused, empty for none.
    std::uint64_t sharedShown = 0;
    std::string sharedRefused;
    /// The size of the picture shown, the shared one's where there is one.
    [[nodiscard]] std::optional<std::array<std::uint32_t, 2>> shownSize() const {
        if (const auto kShared = shared.has_value() ? shared->shown() : std::nullopt; kShared.has_value()) {
            return std::array<std::uint32_t, 2>{kShared->width, kShared->height};
        }
        if (picture != nullptr && !picture->levels.empty()) {
            return std::array<std::uint32_t, 2>{picture->levels[0].width, picture->levels[0].height};
        }
        return std::nullopt;
    }
    /// The pictures shown in all, which the viewport's record says; and
    /// those of the Play counted, which the shared textures and the start
    /// screen's tile wait for, counted from nought again for each Play.
    std::uint64_t picturesShown = 0;
    std::uint64_t playPictures = 0;
    std::uint64_t countedPlay = 0;
    /// Play `play`'s pictures shown: nought for one whose pictures are not
    /// those counted.
    [[nodiscard]] std::uint64_t picturesOf(std::uint64_t play) const noexcept {
        return countedPlay == play ? playPictures : 0;
    }
    /// A picture of Play `play` shown.
    void shownOf(std::uint64_t play) noexcept {
        if (countedPlay != play) {
            countedPlay = play;
            playPictures = 0;
        }
        ++playPictures;
        ++picturesShown;
    }
    /// The time its pictures took to read, in all and at the most, in
    /// microseconds: what holds a moving view back.
    std::uint64_t readMicroseconds = 0;
    std::uint64_t slowestReadMicroseconds = 0;
    world_tooling::Forwarding* forwarding = nullptr;
    std::uint64_t inputsForwarded = 0;
    /// Where a right press went down over it, until it moves away or is
    /// let go.
    std::optional<std::array<float, 2>> secondaryAt;
    std::uint64_t inputsTaken = 0;
    /// Whether the played game's World is paused, the tick its server last
    /// said, and how many times it was paused and stepped.
    bool paused = false;
    std::int64_t tick = 0;
    std::uint64_t pauses = 0;
    std::uint64_t steps = 0;
    /// The tick it was paused at, and how many ran while it was, once let
    /// run: those stepped, and no more.
    std::int64_t pausedAt = 0;
    std::int64_t ranPaused = 0;
    /// The other players' clients the last play started.
    std::uint64_t othersStarted = 0;
};

} // namespace rawframe::studio
