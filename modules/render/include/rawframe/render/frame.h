#pragma once

// The frame, owned by the device's module: one frame a Host
// iteration, which every bridge (the scene, the canvas) records into, then
// submitted and displayed once. The frame begins, the view's picture is
// declared, and each recorder declares its resources and passes in its
// order (the per-view composition: the scene, then the canvas);
// the picture is shown on a window's surface or read back; the frame
// compiles, each recorder records what it declared, and the frame is
// submitted. The GPU has one frame at a time or two
// (`render.frames_in_flight`): a frame asked for while as many as may be
// still run is not made.

#include "rawframe/composition/participant.h"
#include "rawframe/render/device.h"
#include "rawframe/render/loading.h"
#include "rawframe/render/parts.h"
#include "rawframe/render/uploads.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::render {

/// The most passes one frame times on the GPU.
inline constexpr std::size_t kMostTimedPasses = 64;

/// The open frame as a recorder sees it (the `record`).
struct Frame {
    Device* device = nullptr;
    /// What the frame may upload, which every recorder's meshes and
    /// textures take from as it declares; always there.
    UploadBudget* uploads = nullptr;
    /// The parts that failed and that this frame is made without: a recorder
    /// asks before it declares one of its own. None where a frame is asked for
    /// by itself, whose every failure is the caller's to judge.
    const PartsLeftOut* leftOut = nullptr;
    [[nodiscard]] bool without(std::string_view part) const noexcept {
        return leftOut != nullptr && leftOut->has(part);
    }
    /// The view's size in pixels.
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    /// The view's picture, a texture of the frame named as `requestKey`
    /// names ids: RGBA8 sRGB, blended in linear light, what is shown or
    /// read back.
    std::uint64_t picture = 0;
    /// Whether a pass drawing into the picture clears it (to black): the
    /// first to ask does, and those after keep what is there. Asked once
    /// for each such pass, as it is declared.
    [[nodiscard]] bool clearsPicture() noexcept {
        return !std::exchange(drawn, true);
    }
    bool drawn = false;
    /// What the picture is, in linear light, where nothing draws into it: black
    /// unless a recorder that cannot draw yet says its own as it declares.
    std::array<float, 3> empty{};
    /// What drew into the picture first, under all after it, told by the
    /// recorder `clearsPicture` answered true if it cares: the canvas's
    /// local players learn from it whether theirs is the views' ground.
    const void* ground = nullptr;
    /// What covers each image the target names (`FrameTarget::images`), in
    /// their order, as a recorder tells it while it declares: a texture of
    /// the frame drawn over `viewport` (left, top, width, height in the
    /// image's pixels, as far past its edges as it reaches), a headset's
    /// eye drawn from its own pose. An image nothing covers gets the
    /// picture placed whole.
    struct Cover {
        std::uint64_t picture = 0;
        std::array<float, 4> viewport{};
    };
    std::vector<std::optional<Cover>> covers;
    /// Where the target shows the UI apart (`FrameTarget::panel`, a
    /// headset's panel): a texture of the frame of the panel's size,
    /// clear where nothing is drawn, which the UI draws into instead of
    /// the picture and which is placed into the panel's image; 0 for none.
    std::uint64_t panel = 0;
    std::uint32_t panelWidth = 0;
    std::uint32_t panelHeight = 0;
    /// As `clearsPicture`, for the panel: to clear.
    [[nodiscard]] bool clearsPanel() noexcept {
        return !std::exchange(panelDrawn, true);
    }
    bool panelDrawn = false;
    /// Each of the target's asides (`FrameTarget::asides`, in their
    /// order): its window, a texture of the frame of its size (RGBA8 sRGB,
    /// as the picture) which is shown on its surface, black where nothing
    /// is drawn; and whether a pass drew in it, which the first to draw
    /// asks as the picture's (`clearsAside`).
    struct Aside {
        std::uint64_t window = 0;
        std::uint64_t picture = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool drawn = false;
    };
    std::vector<Aside> asides;
    [[nodiscard]] bool clearsAside(std::size_t at) noexcept {
        return at < asides.size() && !std::exchange(asides[at].drawn, true);
    }
    /// The frame's timestamps: a query set named as `requestKey`
    /// names ids, 0 where the frame does not time its passes; and the
    /// passes timed, by name, in their order. `time`, asked as a graphics
    /// pass is declared, gives the query its start is written to, its end
    /// the next; none where the frame does not time, or has timed its
    /// most.
    std::uint64_t timestamps = 0;
    std::vector<std::string> timed;
    [[nodiscard]] std::optional<std::uint32_t> time(std::string_view pass);
    /// Words the device works out in this frame that a recorder wants to know:
    /// each the first of a buffer of the frame, named as `requestKey` names
    /// ids, written by a pass declared before. It is put where `into` points
    /// once the frame is seen done, some frames later, whether or not its
    /// recorder is still there; a frame that is dropped puts nothing, nor does
    /// one whose picture is read back and takes more than half of what the
    /// device keeps for that (`Device::readbackBytes`). What stands there
    /// already, its recorder's own answer, is left. A recorder that draws
    /// others in frames of their own hands on what those ask here.
    struct Told {
        std::uint64_t buffer = 0;
        std::shared_ptr<std::optional<std::uint32_t>> into;
    };
    std::vector<Told> told;
};

/// A pass of a frame as the GPU timed it, from its start to its end.
struct PassTime {
    std::string pass;
    std::uint64_t nanoseconds = 0;
};

/// An 8-bit sRGB channel in linear light, what a pass clearing an sRGB
/// target to that color is given (a constrained view's bars).
[[nodiscard]] float linearOf(std::uint8_t encoded) noexcept;

/// A bridge's part of each frame (the scene's, the canvas's).
class FrameRecorder {
public:
    FrameRecorder() = default;
    FrameRecorder(const FrameRecorder&) = delete;
    FrameRecorder& operator=(const FrameRecorder&) = delete;
    virtual ~FrameRecorder() = default;

    /// Before any recorder declares: every byte the frame it is about to
    /// declare into writes whatever room there is, said to `uploads`
    /// (`UploadBudget::needs`), so that what can wait, which each takes as it
    /// declares, takes only what is truly left. Nothing for a frame it has
    /// nothing in. `height` is that of the frame's picture in pixels.
    virtual void plan(UploadBudget& uploads, std::uint32_t height) = 0;
    /// Before the frame compiles: what it records, declared (resources,
    /// then passes in order), its draws into the picture after those of
    /// the recorders before it; nothing for a frame it has nothing in. An
    /// error drops the frame.
    [[nodiscard]] virtual result::Status declare(Frame& frame) = 0;
    /// After the frame compiled: what it declared, recorded.
    [[nodiscard]] virtual result::Status record(Frame& frame) = 0;
    /// The frame it declared into was submitted, or dropped (`false`):
    /// what it uploaded is there only once submitted.
    virtual void ended(bool submitted) noexcept = 0;
};

/// Where a frame's picture goes.
struct FrameTarget {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    /// Whether the picture's pixels are read back (`Framer::pixels`).
    bool readBack = false;
    /// The prepared surface it is shown on; none for a picture nothing
    /// shows.
    std::optional<std::uint64_t> surface;
    /// Adopted images (`Device::adopt`) the picture is placed into, each
    /// whole, scaled to it: an OpenXR session's views.
    std::vector<std::uint64_t> images;
    /// Of `images`, the one the UI is shown in apart, at its own size
    /// (`Frame::panel`): a headset's panel.
    std::optional<std::size_t> panel;
    /// Whether its passes are timed on the GPU, where the device writes
    /// timestamps: an editor's preview asks.
    bool timed = false;
    /// The parts the frame is made without (`Frame::without`); outlives it.
    const PartsLeftOut* leftOut = nullptr;
    /// Made whole and then refused in the device's place, as one of its limits
    /// would, for a test of what that leaves behind.
    bool refused = false;
    /// Windows beside the one shown, where an editor shows a panel apart:
    /// each one's prepared surface, its size in pixels, and which
    /// window it is (`window::WindowId`'s value). The UI draws each one's
    /// own in its texture (`Frame::asides`), which is shown there.
    struct Aside {
        std::uint64_t surface = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint64_t window = 0;
    };
    std::vector<Aside> asides;
};

/// What a frame takes of each of the device's frame limits, each named
/// after the Maul RHI budget (`mrhiDeviceBudgets`) it is measured against;
/// command bytes count in whole 4 KiB chunks.
struct FrameUsage {
    std::uint32_t resources = 0;
    std::uint32_t passes = 0;
    std::uint32_t accesses = 0;
    std::uint32_t barriers = 0;
    std::uint32_t commandBytes = 0;
    std::uint32_t uploadBytes = 0;
    std::uint32_t indirectDraws = 0;
};

/// The most frames a device draws while more are made: one it draws and one
/// that waits for it. As many as Maul RHI keeps upload memory for unless asked
/// for more.
inline constexpr std::size_t kMostFramesRunning = 2;

/// A frame's picture read back: RGBA8 sRGB, rows top first.
struct FramePicture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::byte> pixels;
};

struct FramerStatistics {
    /// The device's frame limits, and the most of each that any frame
    /// took, a refused one too.
    FrameUsage limits;
    FrameUsage mostUsed;
    /// Frames submitted, those shown on a surface and those that were to be
    /// and were not (no image, or its pipeline being made).
    std::uint64_t frames = 0;
    /// Those of them seen done.
    std::uint64_t framesDone = 0;
    std::uint64_t framesShown = 0;
    std::uint64_t framesNotShown = 0;
    /// Those nothing was drawn in, so all one color, between two that had a
    /// picture: a flash. Not those before the first or after the last.
    std::uint64_t framesEmpty = 0;
    /// Frames asked for while as many as may be were still on the GPU.
    std::uint64_t framesBusy = 0;
    /// The most bytes a frame uploaded that no recorder had named
    /// (`FrameRecorder::plan`) or taken from its share: nought, unless one
    /// writes what it did not say.
    std::uint64_t mostUnnamedBytes = 0;
    /// Pictures placed into adopted images, and those that were to be and
    /// were not (their pipeline being made).
    std::uint64_t imagesPlaced = 0;
    std::uint64_t imagesNotPlaced = 0;
};

/// Makes the frames: the frame owner's machinery, apart from composition
/// so a test drives it.
class Framer {
public:
    /// On a ready `device`, which must outlive it, with at most `most` frames
    /// on the GPU at a time, 1 to `kMostFramesRunning`.
    [[nodiscard]] static result::Result<std::unique_ptr<Framer>> create(Device& device, std::size_t most = 1);

    Framer(const Framer&) = delete;
    Framer& operator=(const Framer&) = delete;
    ~Framer();

    /// One frame of `recorders`, in the order given, into `target`: true
    /// once submitted, false while as many as may be are still on the GPU.
    /// Never waits. `handing` is called once all of it is recorded, right
    /// before it is submitted: whether the frame before still runs then says
    /// whether the device had to wait for this one.
    ///
    /// Given `taken`, the frame is submitted beside what the caller does next
    /// (`Device::beside`), and `taken` is called on that thread once the device
    /// has it. True then says that it was recorded: what became of it, and what
    /// its recorders learn at its end, comes with `settle`, before which none of
    /// them may go. Not for a target with `images`, whose other side waits.
    [[nodiscard]] result::Result<bool> make(std::span<FrameRecorder* const> recorders,
                                            const FrameTarget& target,
                                            const std::function<void()>& handing = {},
                                            std::function<void()> taken = {});
    /// Whether a frame is submitted beside, and `settle` was not called since.
    [[nodiscard]] bool settling() const noexcept;
    /// Waits until the device has the frame submitted beside, if there is one,
    /// and ends it: the error `make` would have given. `make`, `done` and
    /// `finish` do so themselves.
    [[nodiscard]] result::Status settle();
    /// The same for no longer than `kLongestHandingOver`; none while the device
    /// does not have it yet.
    [[nodiscard]] std::optional<result::Status> settleSoon();
    /// Whether there is room for another frame by what is known without asking
    /// the device; where not, `done` says.
    [[nodiscard]] bool hasRoom() const noexcept;

    /// Whether the GPU has room for another frame; with one at a time, whether
    /// the last one is done, its pixels ready if it read them back. Never
    /// waits.
    [[nodiscard]] result::Result<bool> done();
    /// Waits at most `nanoseconds` for the last frame submitted: for
    /// captures, tests, and stopping, never on a frame's path.
    [[nodiscard]] result::Status finish(std::uint64_t nanoseconds);
    /// The picture of the oldest frame done that read it back and was not
    /// taken; each is given once. As many are kept as frames may run.
    [[nodiscard]] std::optional<FramePicture> picture();
    /// The pixels alone of what `picture` gives, for a caller that has one
    /// frame at a time and knows its size.
    [[nodiscard]] std::optional<std::vector<std::byte>> pixels();
    /// The passes of the last frame timed, as the GPU timed them, once it
    /// is done; those of the frame before until then, and none before the
    /// first.
    [[nodiscard]] std::span<const PassTime> passTimes() const noexcept;

    [[nodiscard]] const FramerStatistics& statistics() const noexcept;

    struct State;

private:
    explicit Framer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

/// The frames as the bridges reach them (`rawframe.render.frames`): the
/// frame participant plans one at the start of each `present` and makes it
/// once every recorder that joined is ready.
/// The longest a window that nothing changes in goes undrawn.
inline constexpr execution::MonotonicDuration kLongestUnchanged = execution::MonotonicDuration::fromMilliseconds(250);

/// Whether the platform keeps a window's last picture while another
/// covers it, as a compositor that always runs does: Windows, Apple's
/// systems, Android, and a browser. There an unchanged window is never
/// drawn again for its age; a Linux desktop may run none, so there it is
/// after `kLongestUnchanged`. On a device that draws on the
/// processor, an idle editor redrawn four times a second took four cores.
#if defined(_WIN32) || defined(__APPLE__) || defined(__ANDROID__) || defined(__EMSCRIPTEN__) || defined(__wasi__)
inline constexpr bool kWindowsKeepTheirPictures = true;
#else
inline constexpr bool kWindowsKeepTheirPictures = false;
#endif

/// How the last frame done kept up with the device, as the frames
/// saw it from Host iterations: from its submission, or from the end of the
/// frame before it where that came later, it took at least until the last
/// iteration that found it running, and at most until the first that found it
/// done. Where the frame before it ended is known as roughly, and both bounds
/// allow for it. Its budget is `render.frame_rate`'s period, a
/// sixtieth of a second where there is no limit. `done` counts the frames
/// found done, so a reader takes each once; `submitted` counts those handed
/// to the device, the last at `submittedAt`, so a reader finds when the
/// frame made after something it changed was submitted and when it was done
/// (`doneAt`, the first iteration that found it so). With two frames on the
/// device, `submittedAt` is that of a frame after the one last done.
struct FramePace {
    std::uint64_t done = 0;
    execution::MonotonicDuration atLeast{};
    execution::MonotonicDuration atMost{};
    execution::MonotonicDuration budget{};
    std::uint64_t submitted = 0;
    execution::MonotonicInstant submittedAt{};
    execution::MonotonicInstant doneAt{};
};

/// Who records a frame, as they joined (`Frames::join`, `Frames::joinLast`).
class RecorderOrder {
public:
    void join(FrameRecorder& recorder, std::uint32_t order);
    void joinLast(FrameRecorder& recorder);
    void leave(const FrameRecorder& recorder) noexcept;
    /// In the order they record.
    [[nodiscard]] const std::vector<FrameRecorder*>& recorders() const noexcept {
        return recorders_;
    }

private:
    std::vector<FrameRecorder*> recorders_;
    /// Of all but the one that is last.
    std::vector<std::uint32_t> orders_;
};

/// The frames in a row the device may have no room for.
inline constexpr int kMostRefusedFrames = 24;

class Frames {
public:
    Frames() = default;
    Frames(const Frames&) = delete;
    Frames& operator=(const Frames&) = delete;
    virtual ~Frames() = default;

    /// The device frames are made on, ready; none while there is none.
    [[nodiscard]] virtual Device* device() noexcept = 0;
    /// Whether this Host iteration makes no frame because the device has as
    /// many as it may, the frame limit is not up, or the window of a loaded
    /// game shows nothing, asked by what would prepare one before `planned`
    /// can say. The first answer holds for the whole iteration, so nothing is
    /// planned after it was told to rest.
    [[nodiscard]] virtual bool resting(const composition::HostFrame& frame) noexcept = 0;
    /// The size of the frame this Host iteration makes; none when it makes
    /// none (no device, as many frames running as may be, a window showing
    /// nothing). The first to ask in an iteration waits where the device is
    /// still given the frame before: what needs neither is best done first.
    [[nodiscard]] virtual std::optional<std::pair<std::uint32_t, std::uint32_t>> planned() noexcept = 0;
    /// The size of the planned frame's panel, where it shows the UI apart
    /// (`Frame::panel`): the UI is laid out at it. None for none.
    [[nodiscard]] virtual std::optional<std::pair<std::uint32_t, std::uint32_t>> plannedPanel() noexcept = 0;
    /// The planned frame's asides (`FrameTarget::asides`): the
    /// windows beside the one shown, each one's UI laid out at its size.
    /// None where none is planned.
    [[nodiscard]] virtual std::span<const FrameTarget::Aside> plannedAsides() noexcept = 0;
    /// Joins every frame from the next ready on, recorded in `order`'s
    /// order: the scene is 0, the canvas 1, and the scene's post processes
    /// over the composed picture 2. Of one order, who joined first.
    virtual void join(FrameRecorder& recorder, std::uint32_t order) = 0;
    /// Joins every frame after all that ever join, one alone: it may take what
    /// the others left of the frame.
    virtual void joinLast(FrameRecorder& recorder) = 0;
    /// Leaves the frames, before the recorder ends.
    virtual void leave(FrameRecorder& recorder) noexcept = 0;
    /// The recorder has prepared what it records in the planned frame, or
    /// has nothing: once every one that joined is ready, the frame is made.
    virtual void ready(FrameRecorder& recorder) noexcept = 0;
    /// Ready, and what it prepared draws what it drew in the last frame
    /// made. A frame every recorder says so of, as large as the
    /// last, read back by no one but the stream, is not made, so a
    /// window nothing changes in is not drawn again; where windows may lose
    /// their pictures (`kWindowsKeepTheirPictures`), one is all the same at
    /// least every `kLongestUnchanged`, so what a window lost while covered
    /// is drawn.
    virtual void unchanged(FrameRecorder& recorder) noexcept = 0;
    /// Said in every iteration, planned or not, by each participant that draws a
    /// game, for each view it shows: what that lacks for a whole picture, a World
    /// whose player is not there yet, or meshes still being taken up.
    virtual void lacks(const Lacking& lacking) noexcept = 0;
    /// How far that is, as of the iteration before. `render.tell_frames` counts
    /// from where it is over.
    [[nodiscard]] virtual const Loading& loading() const noexcept = 0;
    /// How the last frame done kept up with the device.
    [[nodiscard]] virtual FramePace pace() const noexcept = 0;
    /// How many of the last frames came to nothing, so what was prepared for them
    /// was never seen. One: the last planned, as the device had no room for it, or
    /// somebody who draws was not ready. Two: the one before as well, submitted
    /// beside what followed and refused only then, when all had taken it for
    /// shown. Who draws begins anew after that, as after a cut. The picture before
    /// them stands. Past `kMostRefusedFrames` in a row that the device had no room
    /// for no more frames are made.
    [[nodiscard]] virtual std::uint32_t lost() const noexcept = 0;
    /// Times the passes of every frame from the next on, or no longer:
    /// an editor's preview asks while it looks.
    virtual void timePasses(bool timed) noexcept = 0;
    /// The passes of the last frame timed, as the GPU timed them.
    [[nodiscard]] virtual std::span<const PassTime> passTimes() const noexcept = 0;
};

inline constexpr composition::Capability<Frames> kFrames{"rawframe.render.frames"};

} // namespace rawframe::render
