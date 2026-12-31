#include "mirror.h"

#include "camera.h"
#include "scene_state.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

namespace {

float dot(const Vector& left, const Vector& right) noexcept {
    return (left[0] * right[0]) + (left[1] * right[1]) + (left[2] * right[2]);
}

/// A corner in clip space: across, up, and how far ahead.
using Clip = std::array<float, 3>;

/// The part of `shape` where `inside` is not below nought.
template <typename Inside> std::vector<Clip> cut(const std::vector<Clip>& shape, const Inside& inside) {
    std::vector<Clip> kept;
    for (std::size_t at = 0; at < shape.size(); ++at) {
        const Clip& kHere = shape[at];
        const Clip& kNext = shape[(at + 1) % shape.size()];
        const float kIn = inside(kHere);
        const float kOn = inside(kNext);
        if (kIn >= 0) {
            kept.push_back(kHere);
        }
        if ((kIn >= 0) != (kOn >= 0)) {
            const float kWay = kIn / (kIn - kOn);
            kept.push_back({std::lerp(kHere[0], kNext[0], kWay),
                            std::lerp(kHere[1], kNext[1], kWay),
                            std::lerp(kHere[2], kNext[2], kWay)});
        }
    }
    return kept;
}

/// The side a flat mesh shows where `instance` places it: up in its own
/// axes. None where the mesh is not flat there.
std::optional<FlatSide> sideOf(const ModelInstance& instance, const Bounded& mesh) noexcept {
    const Vector kScale = {instance.model.scaleX, instance.model.scaleY, instance.model.scaleZ};
    const Vector kWide = {mesh.high[0] - mesh.low[0], mesh.high[1] - mesh.low[1], mesh.high[2] - mesh.low[2]};
    // Flat to a thousandth of its length: a mesh's places are floats.
    if (kWide[0] <= 0 || kWide[2] <= 0 || kScale[1] <= 0 ||
        std::abs(kWide[1] * kScale[1]) >
            1e-3F * std::max(std::abs(kWide[0] * kScale[0]), std::abs(kWide[2] * kScale[2]))) {
        return std::nullopt;
    }
    const bool kTurned = std::ranges::any_of(instance.rotation, [](float value) {
        return value != 0;
    });
    const std::array<Vector, 3> kTurn = turnOf(kTurned ? instance.rotation : std::array<float, 4>{0, 0, 0, 1});
    const auto kPlaced = [&](float x, float y, float z) {
        std::array<double, 3> at = instance.position;
        for (std::size_t row = 0; row < 3; ++row) {
            at[row] +=
                (kTurn[0][row] * kScale[0] * x) + (kTurn[1][row] * kScale[1] * y) + (kTurn[2][row] * kScale[2] * z);
        }
        return at;
    };
    const float kUp = (mesh.low[1] + mesh.high[1]) / 2;
    return FlatSide{.place = kPlaced((mesh.low[0] + mesh.high[0]) / 2, kUp, (mesh.low[2] + mesh.high[2]) / 2),
                    .normal = kTurn[1],
                    .corners = {kPlaced(mesh.low[0], kUp, mesh.low[2]),
                                kPlaced(mesh.high[0], kUp, mesh.low[2]),
                                kPlaced(mesh.high[0], kUp, mesh.high[2]),
                                kPlaced(mesh.low[0], kUp, mesh.high[2])}};
}

/// How far `eye` is before `side`, below nought behind it.
float inFront(const FlatSide& side, const std::array<double, 3>& eye) noexcept {
    double away = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        away += (eye[axis] - side.place[axis]) * side.normal[axis];
    }
    return static_cast<float>(away);
}

/// An eye nearer the surface than this looks along it and sees nothing in
/// it.
constexpr float kNearest = 0.01F;

/// The mirror of the frame before is kept until another fills this many
/// times as much, so two alike do not take turns.
constexpr float kKept = 1.25F;

/// How long a mirror takes to come or go where its surface is in view, in
/// seconds.
constexpr float kEased = 0.25F;

/// A surface that fills less of the picture shows nothing worth drawing the
/// scene once more for.
constexpr float kLeast = 1e-3F;

/// How far a bent surface turns what it reflects at most, in radians: twice
/// the lean of its steepest ripples, some eight degrees. What it shows
/// beside its own part of the picture is within this of it.
constexpr float kTurned = 0.3F;

/// What a mirror leaves out where it does not say: a model of a hundredth
/// of half the picture's height, some five pixels tall at a half of 1080.
constexpr float kSmallest = 0.01F;

/// For how many frames in a row a mirror has to be unseen before it rests: more
/// than are asked about before the first of their answers comes.
constexpr std::uint32_t kUnseen = 8;

/// Frames that asked and got no answer are forgotten past so many.
constexpr std::size_t kMostUnanswered = 16;

/// Waves higher than this are no mirror's any more.
constexpr float kHighest = 100;

/// Whether a mirror shows another part of the World than the view looks at:
/// the ways the two look, as headings over the ground, where shadows lie, are
/// more than some 60 degrees apart. A lake, however steep one looks into it,
/// shows what lies ahead; a glass on a wall, what lies behind. The answer
/// `before` is kept a little longer, so the two do not take turns.
bool turnedAway(const Vector& forward, const Vector& shown, bool before) noexcept {
    const float kAcross = std::hypot(forward[0], forward[2]) * std::hypot(shown[0], shown[2]);
    return kAcross > 1e-6F && (forward[0] * shown[0]) + (forward[2] * shown[2]) < kAcross * (before ? 0.55F : 0.5F);
}

/// The part of its picture a mirror is seen in, from where its surface is on
/// the view's, `bounds`: right and left exchanged, and wider by what bent
/// ways reach.
std::array<float, 4> windowOf(const std::array<float, 4>& bounds, const ViewShape& view) noexcept {
    const float kUp = kTurned / std::tan(view.half);
    const float kAside = kUp / view.aspect;
    return {std::max(-bounds[2] - kAside, -1.0F),
            std::max(bounds[1] - kUp, -1.0F),
            std::min(-bounds[0] + kAside, 1.0F),
            std::min(bounds[3] + kUp, 1.0F)};
}

} // namespace

OnPicture onPicture(const FlatSide& side,
                    const std::array<double, 3>& eye,
                    const std::array<Vector, 3>& axes,
                    const ViewShape& view) noexcept {
    if (!view.sees || inFront(side, eye) < kNearest) {
        return {};
    }
    const float kTall = 1 / std::tan(view.half);
    std::vector<Clip> shape;
    for (const std::array<double, 3>& kCorner : side.corners) {
        const Vector kAway = {static_cast<float>(kCorner[0] - eye[0]),
                              static_cast<float>(kCorner[1] - eye[1]),
                              static_cast<float>(kCorner[2] - eye[2])};
        shape.push_back({dot(axes[0], kAway) * kTall / view.aspect, dot(axes[1], kAway) * kTall, dot(axes[2], kAway)});
    }
    shape = cut(shape, [&view](const Clip& at) {
        return at[2] - view.near;
    });
    for (const std::size_t kAxis : {std::size_t{0}, std::size_t{1}}) {
        shape = cut(shape, [kAxis](const Clip& at) {
            return at[2] - at[kAxis];
        });
        shape = cut(shape, [kAxis](const Clip& at) {
            return at[2] + at[kAxis];
        });
    }
    // Its area on the picture, which is two by two.
    float twice = 0;
    OnPicture made{.bounds = {1, 1, -1, -1}};
    for (std::size_t at = 0; at < shape.size(); ++at) {
        const Clip& kHere = shape[at];
        const Clip& kNext = shape[(at + 1) % shape.size()];
        for (const std::size_t kAxis : {std::size_t{0}, std::size_t{1}}) {
            made.bounds.at(kAxis) = std::min(made.bounds.at(kAxis), kHere[kAxis] / kHere[2]);
            made.bounds.at(2 + kAxis) = std::max(made.bounds.at(2 + kAxis), kHere[kAxis] / kHere[2]);
        }
        twice += ((kHere[0] / kHere[2]) * (kNext[1] / kNext[2])) - ((kNext[0] / kNext[2]) * (kHere[1] / kHere[2]));
    }
    made.share = std::min(std::abs(twice) / 8, 1.0F);
    return made;
}

SceneCamera mirrored(const SceneCamera& camera, const FlatSide& side) {
    SceneCamera made{.fovY = camera.fovY,
                     .near = camera.near,
                     .exposure = camera.exposure,
                     .aspect = camera.aspect,
                     .lines = camera.lines,
                     .tonemapper = camera.tonemapper};
    const float kBefore = inFront(side, camera.eye);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        made.eye[axis] = camera.eye[axis] - (2.0 * kBefore * side.normal[axis]);
    }
    const auto kOver = [&side](const Vector& way) {
        const float kAlong = 2 * dot(way, side.normal);
        return Vector{
            way[0] - (kAlong * side.normal[0]), way[1] - (kAlong * side.normal[1]), way[2] - (kAlong * side.normal[2])};
    };
    const auto [kRight, kUp, kForward] = axesOf(camera);
    const Vector kRightOver = kOver(kRight);
    const Vector kForwardOver = kOver(kForward);
    made.orientation = quaternionOf({-kRightOver[0], -kRightOver[1], -kRightOver[2]},
                                    kOver(kUp),
                                    {-kForwardOver[0], -kForwardOver[1], -kForwardOver[2]});
    return made;
}

Matrix clippedAt(const Matrix& projection, const Matrix& view, const Vector& normal, float offset) noexcept {
    // The plane in the eye's axes: the view is a turn, so its normal turns
    // as a way does.
    Vector turned{};
    for (std::size_t row = 0; row < 3; ++row) {
        turned[row] = (view[row] * normal[0]) + (view[4 + row] * normal[1]) + (view[8 + row] * normal[2]);
    }
    // How fast a way goes from the plane, at most, a meter ahead: down the
    // view's corners.
    const float kAcross = std::abs(turned[0]) / projection[0];
    const float kHigh = std::abs(turned[1]) / projection[5];
    const float kMost = kAcross + kHigh - turned[2];
    if (!(kMost > 0) || !std::isfinite(kMost)) {
        return projection;
    }
    // Depth times the distance ahead: the distance ahead itself on the
    // plane, less what a point is before it, scaled so that nothing in view
    // falls below nought.
    Matrix made = projection;
    made[2] = -turned[0] / kMost;
    made[6] = -turned[1] / kMost;
    made[10] = -1 - (turned[2] / kMost);
    made[14] = -offset / kMost;
    return made;
}

Scene::State::Clear Scene::State::seenThrough(const ModelInstance& instance, const Bounded& mesh) const {
    const auto kClear = [this](std::uint64_t material) {
        const auto kPlace = materials.find(material);
        // Water is seen into, and mirrors all the same.
        return kPlace != materials.end() && translucent[kPlace->second] &&
               (frame.programs[kPlace->second] == nullptr || !frame.programs[kPlace->second]->reachesBehind);
    };
    const std::vector<Run>& runs = mesh.runs;
    if (instance.model.material != 0) {
        const bool kAll = kClear(instance.model.material);
        return {.all = kAll, .any = kAll};
    }
    const auto kCount = std::ranges::count_if(runs, [&kClear](const Run& run) {
        return kClear(run.material);
    });
    return {.all = kCount > 0 && std::cmp_equal(kCount, runs.size()), .any = kCount > 0};
}

float Scene::State::glassEnds(const FlatSide& pane,
                              const std::array<double, 3>& eye,
                              const std::array<Vector, 3>& axes,
                              const ViewShape& view) const {
    const auto kAway = [&eye](const std::array<double, 3>& at) {
        return Vector{
            static_cast<float>(at[0] - eye[0]), static_cast<float>(at[1] - eye[1]), static_cast<float>(at[2] - eye[2])};
    };
    float farthest = 0;
    for (const std::array<double, 3>& kCorner : pane.corners) {
        const Vector kTo = kAway(kCorner);
        farthest = std::max(farthest, std::sqrt(dot(kTo, kTo)));
    }
    const float kPlane = dot(kAway(pane.place), pane.normal);
    for (const ModelInstance& kModel : extracted) {
        const auto kMesh = meshes.find(kModel.model.mesh);
        if (kModel.casts.value_or(Casts::Hidden) >= Casts::Unseen || kMesh == meshes.end() || !wellFormed(kModel) ||
            !seenThrough(kModel, kMesh->second).any) {
            continue;
        }
        // By its sphere, wherever a joint or its material puts it within that.
        const Bounded& kBounds = kMesh->second;
        const float kLargest =
            std::max({std::abs(kModel.model.scaleX), std::abs(kModel.model.scaleY), std::abs(kModel.model.scaleZ)});
        const float kRadius = (kLargest * std::sqrt(dot(kBounds.center, kBounds.center))) +
                              reachOf(kBounds, kModel.joints != 0, kLargest);
        const Vector kTo = kAway(kModel.position);
        if (std::abs(dot(kTo, pane.normal) - kPlane) <= kRadius && !outsideView(axes, view, kTo, kRadius)) {
            farthest = std::max(farthest, std::sqrt(dot(kTo, kTo)) + kRadius);
        }
    }
    return farthest;
}

void Scene::State::hearOfMirrors() {
    // A frame that was dropped answers nothing: those before the last that did
    // are done with.
    std::size_t done = 0;
    for (std::size_t at = 0; at < mirrorsAskedIn.size(); ++at) {
        const MirrorsAskedIn& kAsked = mirrorsAskedIn[at];
        if (!kAsked.seen->has_value()) {
            continue;
        }
        done = at + 1;
        for (std::size_t bit = 0; bit < kAsked.mirrors.size(); ++bit) {
            const auto kSight = std::ranges::find(mirrorSights, kAsked.mirrors[bit], &MirrorSight::entity);
            if (kSight != mirrorSights.end()) {
                kSight->unseen = (**kAsked.seen >> bit & 1U) != 0 ? 0 : kSight->unseen + 1;
            }
        }
    }
    done = std::max(done, mirrorsAskedIn.size() - std::min(mirrorsAskedIn.size(), kMostUnanswered));
    mirrorsAskedIn.erase(mirrorsAskedIn.begin(), mirrorsAskedIn.begin() + static_cast<std::ptrdiff_t>(done));
}

void Scene::State::reflect(const SceneCamera& camera) {
    frame.mirror.reset();
    frame.mirrorsAsked.clear();
    frame.mirrorsSeen.reset();
    hearOfMirrors();
    const std::vector<MirrorSight> kSights = std::exchange(mirrorSights, {});
    shadowedAlike.reset();
    frame.mirrorsLeftOut = 0;
    frame.mirrorsBent = 0;
    const std::vector<world::EntityHandle> kResting = std::exchange(mirrorsResting, {});
    if (mirrors.empty()) {
        mirrorBefore.reset();
        return;
    }
    const std::array<Vector, 3> kAxes = axesOf(camera);
    const ViewShape kView{
        .sees = seesOf(camera), .half = camera.fovY / 2, .aspect = camera.aspect, .near = camera.near};
    struct Chosen {
        world::EntityHandle entity;
        FlatSide side;
        Mirror mirror;
        float share = 0;
        std::array<float, 4> bounds{};
        bool pane = false;
    };
    std::optional<Chosen> chosen;
    // The one before, if it is in view still.
    std::optional<Chosen> last;
    // Once over the models, however many mirrors there are among them.
    for (const ModelInstance& kModel : extracted) {
        const auto kMirror = std::ranges::lower_bound(mirrors, kModel.entity, {}, &MirrorInstance::entity);
        if (kMirror == mirrors.end() || kMirror->entity != kModel.entity) {
            continue;
        }
        // One drawn nowhere shows nothing.
        if (kModel.casts.value_or(Casts::Hidden) >= Casts::Unseen) {
            continue;
        }
        const auto kMesh = meshes.find(kModel.model.mesh);
        if (kMesh == meshes.end() || !wellFormed(kModel)) {
            continue;
        }
        const bool kAsks = kMirror->mirror.resolution > 0;
        const bool kHeld = mirrorBefore.has_value() && mirrorBefore->entity == kModel.entity;
        const std::optional<FlatSide> kSide = sideOf(kModel, kMesh->second);
        if (!kSide.has_value()) {
            frame.mirrorsBent += kAsks ? 1 : 0;
            continue;
        }
        const OnPicture kOn = onPicture(*kSide, camera.eye, kAxes, kView);
        if (kOn.share < kLeast) {
            continue;
        }
        const bool kPane = seenThrough(kModel, kMesh->second).all;
        // One that no frame of late saw rests; a pane never does, as no depth
        // tells where it is seen.
        bool rests = false;
        if (settings.mirrorsRest && kAsks && !kPane && mirrorSights.size() < kMostMirrorsAsked) {
            const auto kSight = std::ranges::find(kSights, kModel.entity, &MirrorSight::entity);
            mirrorSights.push_back(kSight != kSights.end() ? *kSight : MirrorSight{.entity = kModel.entity});
            rests = mirrorSights.back().unseen >= kUnseen;
            MirrorAsked asked{.normal = kSide->normal,
                              .offset = inFront(*kSide, camera.eye),
                              .waves = std::clamp(kMirror->mirror.waves, 0.0F, kHighest),
                              .rests = rests};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const auto kAlong = [&kSide, axis](std::size_t to) {
                    return static_cast<float>((kSide->corners[to][axis] - kSide->corners[0][axis]) / 2);
                };
                asked.middle[axis] = static_cast<float>(kSide->place[axis] - camera.eye[axis]);
                asked.across[axis] = kAlong(1);
                asked.along[axis] = kAlong(3);
            }
            frame.mirrorsAsked.push_back(asked);
        }
        const Chosen kThis{.entity = kModel.entity,
                           .side = *kSide,
                           .mirror = kAsks ? kMirror->mirror : (kHeld ? mirrorBefore->mirror : Mirror{}),
                           .share = kOn.share * (kHeld ? kKept : 1.0F),
                           .bounds = kOn.bounds,
                           .pane = kPane};
        if (kHeld && !rests) {
            last = kThis;
        }
        mirrorsResting.push_back(kModel.entity);
        if (!kAsks || rests) {
            continue;
        }
        const auto kBefore = [](const Chosen& left, const Chosen& right) {
            return std::tuple{left.mirror.priority, left.share, right.entity} >
                   std::tuple{right.mirror.priority, right.share, left.entity};
        };
        frame.mirrorsLeftOut += chosen.has_value() ? 1 : 0;
        if (!chosen.has_value() || kBefore(kThis, *chosen)) {
            chosen = kThis;
        }
    }
    if (!mirrorSights.empty()) {
        frame.mirrorsSeen = std::make_shared<std::optional<std::uint32_t>>();
        MirrorsAskedIn& asked = mirrorsAskedIn.emplace_back(MirrorsAskedIn{.seen = frame.mirrorsSeen});
        std::ranges::transform(mirrorSights, std::back_inserter(asked.mirrors), &MirrorSight::entity);
    }
    // One goes before the next comes. What was in view without one, or with
    // another, shows it by and by; what comes into view, or is there after a
    // cut, has it at once.
    const float kStep = camera.elapsed > 0 ? camera.elapsed / kEased : 1.0F;
    const bool kStays = last.has_value() && chosen.has_value() && last->entity == chosen->entity;
    float shows = 1;
    if (kStays) {
        shows = std::min(mirrorBefore->share + kStep, 1.0F);
    } else if (last.has_value() && mirrorBefore->share > kStep) {
        shows = mirrorBefore->share - kStep;
        chosen = last;
    } else if (chosen.has_value() &&
               (last.has_value() || std::ranges::find(kResting, chosen->entity) != kResting.end())) {
        shows = std::min(kStep, 1.0F);
    }
    std::erase_if(mirrorsResting, [&chosen](world::EntityHandle each) {
        return chosen.has_value() && each == chosen->entity;
    });
    if (!chosen.has_value()) {
        mirrorBefore.reset();
        return;
    }
    mirrorBefore = MirrorHeld{.entity = chosen->entity, .mirror = chosen->mirror, .share = shows};
    // A scene of its own that borrows this one's meshes and what it
    // extracted, so queueing it moves nothing of the view's history.
    if (reflecting == nullptr) {
        reflecting = std::make_unique<State>();
        reflecting->settings.limits = settings.limits;
        reflecting->settings.lightShadows.side = 0;
        reflecting->settings.antiAliasing = AntiAliasing::Off;
        reflecting->meshes = meshes;
    }
    State& shown = *reflecting;
    shown.materials = materials;
    shown.translucent = translucent;
    shown.frame.materials = frame.materials;
    shown.frame.textures = frame.textures;
    shown.frame.programs = frame.programs;
    shown.frame.moved = frame.moved;
    shown.seconds = seconds;
    shown.gradedSky = gradedSky;
    shown.sunNow = sunNow;
    shown.skyNow = skyNow;
    shown.skyLightNow = skyLightNow;
    shown.skyChangeNow = skyChangeNow;
    shown.sunDiscNow = sunDiscNow;
    shown.fogNow = fogNow;
    shown.starsNow = starsNow;
    shown.cloudsNow = cloudsNow;
    shown.cloudsDrift = cloudsDrift;
    // The view's shadow maps hold what lies about its own way. What a mirror
    // shows of another gets maps of its own, half as wide.
    SceneCamera shownFrom = mirrored(camera, chosen->side);
    shownFrom.lines *= std::min(chosen->mirror.resolution, 1.0F);
    shadowedAlone = turnedAway(kAxes[2], axesOf(shownFrom)[2], shadowedAlone);
    shown.sunShadowsNow = sunShadowsNow;
    shown.settings.shadows = settings.shadows;
    shown.settings.shadows.side = std::max(settings.shadows.side / 2, 1U);
    shown.settings.shadows.cascades = shadowedAlone ? settings.shadows.cascades : 0;
    shown.blowing = blowing;
    const auto kLend = [this, &shown] {
        std::swap(extracted, shown.extracted);
        std::swap(order, shown.order);
        std::swap(posed, shown.posed);
        std::swap(poses, shown.poses);
        std::swap(punctual, shown.punctual);
        std::swap(probes, shown.probes);
        std::swap(volumes, shown.volumes);
    };
    const std::array<float, 4> kWindow = windowOf(chosen->bounds, kView);
    // A pane shows so far past its farthest glass, wherever one looks; in steps, so
    // that its shadows hold still as the eye moves. Any other mirror shows all of a
    // floor that begins within its reach.
    const float kAhead =
        chosen->pane && chosen->mirror.reach > 0
            ? std::ceil((glassEnds(chosen->side, camera.eye, kAxes, kView) + chosen->mirror.reach) / 4) * 4
            : std::numeric_limits<float>::infinity();
    const float kAsked = chosen->mirror.smallest;
    shown.behind = Behind{.normal = chosen->side.normal,
                          .offset = inFront(chosen->side, shownFrom.eye),
                          .surface = chosen->entity,
                          .window = kWindow,
                          .pane = chosen->pane,
                          .reach = chosen->mirror.reach,
                          .smallest = kAsked > 0   ? kAsked
                                      : kAsked < 0 ? 0.0F
                                                   : kSmallest,
                          .withoutLayer = chosen->mirror.withoutLayer,
                          .ahead = kAhead};
    kLend();
    static_cast<void>(shown.queue(shownFrom));
    shown.castIntoCascades(shownFrom);
    if (!shadowedAlone) {
        shadowedAlike = shownFrom;
    }
    kLend();
    // A lamp's squares are the same from anywhere: its shadows are those it has
    // in the view.
    for (std::size_t at = 0; at < shown.shadowed.size(); ++at) {
        const ShadowAsker& kLamp = shown.shadowed[at];
        const auto kSeen = std::ranges::find_if(shadowed, [&kLamp](const ShadowAsker& asker) {
            return asker.entity == kLamp.entity && asker.spot == kLamp.spot;
        });
        if (kSeen != shadowed.end()) {
            const SceneLight& kLight = frame.lights3d[static_cast<std::size_t>(kSeen - shadowed.begin())];
            shown.frame.lights3d[at].shadowSlot = kLight.shadowSlot;
            shown.frame.lights3d[at].shadowSlots = kLight.shadowSlots;
        }
    }
    // The sky as it is seen, whatever share of it lights the World, but for
    // the sun's disc and glow, whose reflection is the surface's own
    // highlight.
    shown.frame.lights.disc = {0, 0, 0};
    shown.frame.lights.halo = {0, 0, 0};
    frame.mirror = SceneMirror{.normal = chosen->side.normal,
                               .offset = inFront(chosen->side, camera.eye),
                               .resolution = std::min(chosen->mirror.resolution, 1.0F),
                               .window = kWindow,
                               .waves = chosen->mirror.waves > 0 ? std::min(chosen->mirror.waves, kHighest) : 0.0F,
                               .pane = chosen->pane,
                               .reach = std::max(chosen->mirror.reach, 0.0F),
                               .share = shows,
                               .frame = &shown.frame};
}

} // namespace rawframe::render_scene
