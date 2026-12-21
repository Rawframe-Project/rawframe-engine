#pragma once

// The camera a preview shows the World through: an authoring
// client looks at a running game from where its author looks at the scene,
// in place of the first local player's own camera, which still says how
// the picture is exposed and graded. A client host lends one as
// `rawframe.view.preview_camera`; its tooling endpoint sets it, and the
// scene renderer reads it each frame. A press in the window while it looks
// is kept as the ray it makes, which the tooling endpoint tells the author,
// so what they clicked can be found. The scene renderer tells it
// what each frame it drew holds.

#include "rawframe/composition/participant.h"
#include "rawframe/view/flight.h"
#include "rawframe/view/gizmo.h"
#include "rawframe/view/players.h"
#include "rawframe/view/view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawframe::view {

/// The radius in meters of the older mark's ring about its point on the
/// level plane, its turn's handle, which picking finds until it moves onto
/// the gizmo (`view/gizmo.h`).
inline constexpr double kMarkRingRadius = 1.25;

/// How a preview's scene is drawn: lit as the game is, its
/// surfaces' own colors unlit, or their normals as colors. Named by
/// `viewModeNamed`'s names, which are what a tool sends.
enum class ViewMode : std::uint8_t {
    Lit,
    Unlit,
    Normals
};

/// The view mode named `name` ("lit", "unlit", "normals"), none for
/// another.
[[nodiscard]] std::optional<ViewMode> viewModeNamed(std::string_view name) noexcept;

/// The most views a preview's window is split into: its quarters.
inline constexpr std::size_t kMostPreviewViews = 4;

/// Where view `at` of a preview split `count` ways lies in its window:
/// one fills it, two stand side by side, three are its left half
/// and the right half's top and bottom, four its quarters from the top
/// left across. The first is where the preview's own look is drawn,
/// picked in, and moved.
[[nodiscard]] Region previewRegion(std::size_t count, std::size_t at) noexcept;

/// What a preview draws over its scene, a bit each: each body's
/// collider, each light's reach, the ground's grid an editor shows,
/// and the game's own UI, which an editor's view leaves out unless asked.
/// Named by `overlayNamed`'s names, which are what a tool sends.
enum class Overlay : std::uint8_t {
    Colliders = 1,
    Lights = 2,
    Grid = 4,
    Ui = 8
};

/// The overlay named `name` ("colliders", "lights", "grid", "ui"), none
/// for another.
[[nodiscard]] std::optional<Overlay> overlayNamed(std::string_view name) noexcept;

/// One figure of the frame a preview last drew: what the scene
/// renderer counted, by a name it owns ("draws", "lights_culled").
struct FrameFigure {
    std::string_view name;
    std::int64_t value = 0;
};

/// One step of the frame a preview last drew: a pass by the name
/// the scene renderer owns ("opaque", "shadow_cascade"), and what it drew
/// there: a mesh by its identity, a material by its place among the
/// frame's, and how many instances, in the order they were drawn.
struct FrameStep {
    std::string_view pass;
    std::uint64_t mesh = 0;
    std::uint32_t material = 0;
    std::uint32_t instances = 0;
};

/// A pass of the frame a preview last drew, by the scene renderer's name
/// for it, and the nanoseconds the GPU took from its start to its end, all
/// of that name together.
struct PassTiming {
    std::string pass;
    std::uint64_t nanoseconds = 0;
};

/// What one author has chosen, outlined in the preview in their color:
/// the color, red, green, and blue from nought to one, and a box
/// about each chosen thing, its center and then half its sides along x, y,
/// and z, in World meters.
struct Outline {
    std::array<float, 3> color{};
    std::vector<std::array<double, 6>> boxes;
};

/// The most steps a frame's description keeps: a capture of a crowded
/// frame says how many it left out.
inline constexpr std::size_t kMostFrameSteps = 4096;

/// An entity an author holds in a drag, drawn where the drag has it
/// until the World puts it there: its handle's slot and generation, its
/// place in metres, its turn as a unit quaternion x, y, z, w, and which
/// hold it is, counted from one, so a renderer tells a new hold from one
/// it saw met.
struct HeldPose {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
    std::array<double, 3> at{};
    std::array<double, 4> turn{0, 0, 0, 1};
    std::uint64_t serial = 0;
};

/// The older mark's handles as the tooling still names them, a bit each:
/// its axes, drawn as Move's gizmo, and its ring, as Rotate's.
inline constexpr std::uint8_t kMarkAxes = 1;
inline constexpr std::uint8_t kMarkRing = 2;

/// A part of the older mark as the tooling still names it: none, an axis
/// (X, Y, Z), or the ring, drawn as the ring about Y.
enum class MarkPart : std::uint8_t {
    None,
    X,
    Y,
    Z,
    Ring
};

class PreviewCamera {
public:
    PreviewCamera() = default;
    PreviewCamera(const PreviewCamera&) = delete;
    PreviewCamera& operator=(const PreviewCamera&) = delete;

    /// Looks through `view` from now on; none gives the player's camera
    /// back.
    void look(std::optional<Perspective> view) noexcept {
        view_ = view;
    }
    [[nodiscard]] const std::optional<Perspective>& looking() const noexcept {
        return view_;
    }
    /// Drawn in `region` of the frame from now on, as fractions of its
    /// width and height: an editor's viewport among its panels, which are
    /// drawn over the rest, the frame cleared around it to `around` (8-bit
    /// sRGB). A split preview divides the region as it would the frame.
    /// None for the whole frame.
    void placeIn(std::optional<Region> region, std::array<std::uint8_t, 3> around = {}) noexcept {
        region_ = region;
        around_ = around;
    }
    [[nodiscard]] std::array<std::uint8_t, 3> around() const noexcept {
        return around_;
    }
    [[nodiscard]] const std::optional<Region>& placed() const noexcept {
        return region_;
    }
    /// Steered as an editor's viewport camera is: what the input
    /// asks gathered until the next `fly`, which moves the view it looks
    /// through. Counted, with the view as flown, so an editor tells where
    /// it was flown to.
    [[nodiscard]] Steering& steering() noexcept {
        return steering_;
    }
    void fly(double seconds, double height) noexcept {
        if (!view_.has_value() || !steers(steering_)) {
            steering_.turn = {};
            steering_.pan = {};
            steering_.orbit = {};
            steering_.wheel = 0;
            steering_.speedWheel = 0;
            return;
        }
        view_ = view::flown(*view_, flight_, steering_, seconds, height);
        steering_.turn = {};
        steering_.pan = {};
        steering_.orbit = {};
        steering_.wheel = 0;
        steering_.speedWheel = 0;
        ++flights_;
    }
    /// The point orbited about put `distance` meters ahead, as far as what
    /// it was told to look at.
    void aim(double distance) noexcept {
        if (std::isfinite(distance) && distance > 0.25) {
            flight_.pivot = distance;
        }
    }
    [[nodiscard]] std::uint64_t flights() const noexcept {
        return flights_;
    }
    [[nodiscard]] const Flight& flight() const noexcept {
        return flight_;
    }
    /// What the preview marks, where an author chose something: its
    /// tool's gizmo there (`view/gizmo.h`), `lit` the part under the
    /// pointer; none for none. Counted, so a reader tells a new mark.
    void mark(const std::optional<GizmoMark>& marked, GizmoPart lit = GizmoPart::None) noexcept {
        marked_ = marked;
        lit_ = lit;
        ++marks_;
    }
    [[nodiscard]] const std::optional<GizmoMark>& marked() const noexcept {
        return marked_;
    }
    [[nodiscard]] GizmoPart lit() const noexcept {
        return lit_;
    }
    [[nodiscard]] std::uint64_t marks() const noexcept {
        return marks_;
    }

    /// The paths the previewed scene's splines make, each its points in
    /// order, drawn over the scene while it looks; counted, so a
    /// reader tells new ones.
    void showPaths(std::vector<std::vector<std::array<double, 3>>> paths) {
        paths_ = std::move(paths);
        ++pathsShown_;
    }
    [[nodiscard]] const std::vector<std::vector<std::array<double, 3>>>& paths() const noexcept {
        return paths_;
    }
    [[nodiscard]] std::uint64_t pathsShown() const noexcept {
        return pathsShown_;
    }

    /// What each author has chosen, outlined over the scene while it looks,
    /// in place of what was; counted, so a reader tells new ones.
    void showOutlines(std::vector<Outline> outlines) {
        outlines_ = std::move(outlines);
        ++outlinesShown_;
    }
    [[nodiscard]] const std::vector<Outline>& outlines() const noexcept {
        return outlines_;
    }
    [[nodiscard]] std::uint64_t outlinesShown() const noexcept {
        return outlinesShown_;
    }

    /// The layers whose entities the preview leaves out, as
    /// `rawframe.world.layer` numbers them; none hides nothing.
    void hide(std::vector<std::uint32_t> layers) {
        hidden_ = std::move(layers);
    }
    [[nodiscard]] const std::vector<std::uint32_t>& hidden() const noexcept {
        return hidden_;
    }

    /// The entity an author holds in a drag, drawn where `held` has it
    /// until the World puts it there, or none.
    void hold(std::optional<HeldPose> held) noexcept {
        if (held.has_value()) {
            held->serial = ++holds_;
        }
        held_ = held;
    }
    [[nodiscard]] const std::optional<HeldPose>& held() const noexcept {
        return held_;
    }

    /// The looks the preview's window is split to show beside its own,
    /// at most `kMostPreviewViews` in all, drawn in `previewRegion`'s places
    /// after the first; none shows the one look in the whole window.
    void split(std::vector<Perspective> others) {
        others_ = std::move(others);
        if (others_.size() + 1 > kMostPreviewViews) {
            others_.resize(kMostPreviewViews - 1);
        }
    }
    /// Whether it shows an editor's edited World, whose
    /// picture stands while only time moves it: an emitter's particles, a
    /// post process, a program material's time. Its host's to say before
    /// the renderer starts.
    void showEdited(bool edited) noexcept {
        edited_ = edited;
    }
    [[nodiscard]] bool edited() const noexcept {
        return edited_;
    }
    [[nodiscard]] const std::vector<Perspective>& others() const noexcept {
        return others_;
    }

    /// What the preview draws over its scene while it looks, as
    /// `Overlay` bits.
    void overlay(std::uint8_t overlays) noexcept {
        overlays_ = overlays;
    }
    [[nodiscard]] std::uint8_t overlays() const noexcept {
        return overlays_;
    }

    /// How the preview's scene is drawn while it looks.
    void show(ViewMode mode) noexcept {
        mode_ = mode;
    }
    [[nodiscard]] ViewMode mode() const noexcept {
        return mode_;
    }

    /// Where the pointer is while the preview looks, as its ray, none once
    /// it left the window: the handle under it is drawn lit.
    void pointed(const std::optional<Ray>& ray) noexcept {
        pointing_ = ray;
    }
    [[nodiscard]] const std::optional<Ray>& pointing() const noexcept {
        return pointing_;
    }

    /// The wheel turned while the preview looks, detents toward the user
    /// positive, and the pointer carried with the right button held, in
    /// pixels: each kept as a total from the start, so a reader tells what
    /// moved since it last read.
    void wheeled(double detents) noexcept {
        wheel_ += detents;
    }
    void orbited(double x, double y) noexcept {
        orbit_[0] += x;
        orbit_[1] += y;
    }
    [[nodiscard]] double wheel() const noexcept {
        return wheel_;
    }
    [[nodiscard]] const std::array<double, 2>& orbit() const noexcept {
        return orbit_;
    }
    /// The same with Shift held, freelook's: a drag turns the view
    /// about its eye, the wheel flies along it. Totals likewise.
    void looked(double x, double y) noexcept {
        look_[0] += x;
        look_[1] += y;
    }
    void flown(double detents) noexcept {
        fly_ += detents;
    }
    [[nodiscard]] const std::array<double, 2>& look() const noexcept {
        return look_;
    }
    [[nodiscard]] double fly() const noexcept {
        return fly_;
    }

    /// A press in the window while the preview looks, as its ray.
    /// `modifiers` are the window's modifier bits held with the press: a
    /// drag with Shift moves height, with Control turns.
    void clicked(const Ray& ray, std::uint16_t modifiers = 0) noexcept {
        lastClick_ = ray;
        clickModifiers_ = modifiers;
        ++clicks_;
    }
    [[nodiscard]] std::uint16_t clickModifiers() const noexcept {
        return clickModifiers_;
    }
    /// How many presses there have been, so a reader tells a new one, and
    /// the last one's ray; none before the first.
    [[nodiscard]] std::uint64_t clicks() const noexcept {
        return clicks_;
    }
    [[nodiscard]] const std::optional<Ray>& lastClick() const noexcept {
        return lastClick_;
    }
    /// The press let go while the preview looks, as the ray where it was
    /// let go: with the press's, a drag.
    void released(const Ray& ray) noexcept {
        lastRelease_ = ray;
        releases_ = clicks_;
    }
    /// Which press was last let go (its count), and where; none before.
    [[nodiscard]] std::uint64_t releases() const noexcept {
        return releases_;
    }
    [[nodiscard]] const std::optional<Ray>& lastRelease() const noexcept {
        return lastRelease_;
    }
    /// The press held ended with no place it was let go: the window lost
    /// it, or it came up outside the view. It moves and chooses nothing.
    /// Nothing while none is held.
    void callOff() noexcept {
        if (clicks_ != releases_) {
            calledOff_ = clicks_;
        }
    }
    /// Which press was last called off (its count); none before.
    [[nodiscard]] std::uint64_t calledOff() const noexcept {
        return calledOff_;
    }

    /// The scene renderer's description of the frame it last drew from
    /// this preview: its figures and its steps, at most
    /// `kMostFrameSteps`, each in its order; and how many frames it has
    /// described, none before the first.
    void described(std::span<const FrameFigure> figures, std::span<const FrameStep> steps) {
        figures_.assign(figures.begin(), figures.end());
        steps_.assign(steps.begin(),
                      steps.begin() + static_cast<std::ptrdiff_t>(std::min(steps.size(), kMostFrameSteps)));
        ++described_;
    }
    [[nodiscard]] std::span<const FrameFigure> figures() const noexcept {
        return figures_;
    }
    [[nodiscard]] std::span<const FrameStep> steps() const noexcept {
        return steps_;
    }
    [[nodiscard]] std::uint64_t descriptions() const noexcept {
        return described_;
    }
    /// Whether an editor has asked what the preview's frames hold, from
    /// which on their passes are timed on the GPU; asking is a
    /// reader's, so a reader of the frames that changes nothing else may.
    void askTimes() const noexcept {
        timesAsked_ = true;
    }
    [[nodiscard]] bool timesAsked() const noexcept {
        return timesAsked_;
    }
    /// The passes of the last frame the GPU timed, in their order;
    /// none where the device times none.
    void passesTimed(std::vector<PassTiming> passes) {
        timings_ = std::move(passes);
    }
    [[nodiscard]] std::span<const PassTiming> passTimings() const noexcept {
        return timings_;
    }

private:
    std::optional<Perspective> view_;
    std::optional<Region> region_;
    std::array<std::uint8_t, 3> around_{};
    Steering steering_;
    Flight flight_;
    std::uint64_t flights_ = 0;
    std::optional<Ray> lastClick_;
    std::uint64_t clicks_ = 0;
    std::uint16_t clickModifiers_ = 0;
    std::optional<GizmoMark> marked_;
    std::uint64_t marks_ = 0;
    GizmoPart lit_ = GizmoPart::None;
    std::vector<std::vector<std::array<double, 3>>> paths_;
    std::vector<PassTiming> timings_;
    mutable bool timesAsked_ = false;
    std::uint64_t pathsShown_ = 0;
    std::vector<Outline> outlines_;
    std::uint64_t outlinesShown_ = 0;
    std::optional<Ray> pointing_;
    double wheel_ = 0;
    std::array<double, 2> orbit_{};
    std::array<double, 2> look_{};
    double fly_ = 0;
    std::optional<Ray> lastRelease_;
    std::uint64_t releases_ = 0;
    std::uint64_t calledOff_ = 0;
    std::vector<std::uint32_t> hidden_;
    std::optional<HeldPose> held_;
    std::uint64_t holds_ = 0;
    ViewMode mode_ = ViewMode::Lit;
    std::uint8_t overlays_ = 0;
    std::vector<Perspective> others_;
    bool edited_ = false;
    std::vector<FrameFigure> figures_;
    std::vector<FrameStep> steps_;
    std::uint64_t described_ = 0;
};

inline constexpr composition::Capability<PreviewCamera> kPreviewCamera{"rawframe.view.preview_camera"};

} // namespace rawframe::view
