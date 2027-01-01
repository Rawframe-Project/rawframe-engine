#include "camera.h"
#include "probes.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/air.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/render_scene/wind.h"
#include "rawframe/world/jumps.h"
#include "rawframe/world/layer.h"
#include "scene_state.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <numbers>
#include <optional>
#include <span>

namespace rawframe::render_scene {

using particles::BeamInstance;
using particles::EmitterInstance;
using particles::ParticleEmitter;
using particles::RibbonInstance;
using particles::TrailInstance;

std::uint32_t Scene::State::jointsPosed(const ModelInstance& instance) {
    const auto kMesh = poses != nullptr ? meshes.find(instance.model.mesh) : meshes.end();
    if (kMesh == meshes.end() || kMesh->second.shared == nullptr || kMesh->second.shared->joints.empty()) {
        return 0;
    }
    const std::vector<mesh::Joint>& kJoints = kMesh->second.shared->joints;
    const std::span<const base::Bits128> kBones = poses->bones(instance.entity);
    return !kBones.empty() && skinning.fits(instance.model.mesh, kJoints, kBones)
               ? static_cast<std::uint32_t>(kJoints.size())
               : 0;
}

namespace {

/// A figure this tall in the picture, in lines, or taller is posed on every tick: one
/// that runs would need that anyway to be right within half a line.
constexpr double kTallest = 64;
/// How long a smaller one goes between two poses at the most, in seconds: past it a walk
/// bends too sharply for its way to be straight.
constexpr double kLongest = 1.0 / 15;
/// How far from a bone what hangs on it is taken to lie, in the mesh's radius.
constexpr double kReach = 0.25;

} // namespace

Scene::State::Seen Scene::State::seenAs(const ModelInstance& instance, float radius) const {
    // By the eye's way to it and not by whether it is seen, so that one casting its
    // shadow into the view from beside the eye is posed as well as any.
    double square = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double kAway = instance.position[axis] - frame.eye[axis];
        square += kAway * kAway;
    }
    const double kLargest =
        std::max({std::abs(instance.model.scaleX), std::abs(instance.model.scaleY), std::abs(instance.model.scaleZ)});
    const double kTall = 2 * radius * kLargest;
    // A line of the picture, as large as it is there.
    return {.tall = kTall,
            .largest = kLargest,
            .line = 2 * static_cast<double>(frame.halfLine) * (std::sqrt(square) - (kTall / 2))};
}

world_animation::ShownPose Scene::State::shownPoseOf(const ModelInstance& instance, float radius) const {
    const auto [kTall, kLargest, kLine] = seenAs(instance, radius);
    if (!(kLine > 0) || kTall >= kTallest * kLine || !(kLargest > 0)) {
        return poses->shown(instance.entity);
    }
    // Half a line, in the model's own measure.
    return poses->nearly(instance.entity,
                         {.error = kLine / 2 / kLargest, .reach = kReach * radius, .seconds = kLongest});
}

void Scene::State::hangOn(const ModelInstance& instance, float radius) {
    const auto [kTall, kLargest, kLine] = seenAs(instance, radius);
    // None on a figure that is not posed at every picture, and all from twice as tall on.
    const double kWeight = kLine > 0 ? std::clamp((kTall / (kTallest * kLine)) - 1, 0.0, 1.0) : 1;
    if (!(kWeight > 0)) {
        return;
    }
    const std::array<float, 2> kWind = windAt(blowing, instance.position[0], instance.position[2]);
    const std::array<float, 3> kMoved = airAt(frame.moved[0], instance.position);
    poses->hang(
        instance.entity,
        {.position = instance.position,
         .rotation = {instance.rotation[0], instance.rotation[1], instance.rotation[2], instance.rotation[3]},
         .scale = kLargest,
         .wind = {static_cast<double>(kWind[0]) + kMoved[0], kMoved[1], static_cast<double>(kWind[1]) + kMoved[2]},
         .jumps = instance.jumps},
        kWeight,
        shownPose);
}

void Scene::State::posePalette(ModelInstance& instance) {
    if (instance.joints == 0 || instance.palette.has_value() || poses == nullptr) {
        return;
    }
    const auto kMesh = meshes.find(instance.model.mesh);
    if (kMesh == meshes.end() || kMesh->second.shared == nullptr) {
        return;
    }
    const world_animation::ShownPose kShown = shownPoseOf(instance, kMesh->second.radius);
    if (kShown.last == nullptr) {
        return;
    }
    shownPose.bones.resize(kShown.last->bones.size());
    for (std::size_t bone = 0; bone < shownPose.bones.size(); ++bone) {
        shownPose.bones[bone] = kShown.bone(bone);
    }
    hangOn(instance, kMesh->second.radius);
    const std::size_t kFirst = posed.size();
    if (skinning.pose(
            instance.model.mesh, kMesh->second.shared->joints, poses->bones(instance.entity), shownPose, posed)) {
        instance.palette = static_cast<std::uint32_t>(kFirst);
    }
}

void Scene::State::poseDraw(SceneDraw& draw) {
    if (draw.joints == 0) {
        return;
    }
    AskedFigure& figure = figures[draw.palette];
    if (!figure.answered) {
        figure.answered = true;
        ModelInstance& instance = extracted[figure.model];
        posePalette(instance);
        // The frame's from here, for its draws and its shadows' alike, and the
        // frame before's; past the frame's room, drawn as bound.
        SceneDraw made;
        if (instance.palette.has_value() &&
            !paletteInto(std::span{posed}.subspan(*instance.palette, instance.joints),
                         figure.was != nullptr ? before.placed.paletteOf(*figure.was) : std::span<const Matrix>{},
                         settings.limits.maximumPalette,
                         frame.palette,
                         made)) {
            ++frame.paletteOverLimit;
        }
        figure.palette = made.palette;
        figure.previousPalette = made.previousPalette;
        figure.joints = made.joints;
    }
    draw.palette = figure.palette;
    draw.previousPalette = figure.previousPalette;
    draw.joints = figure.joints;
}

namespace {

/// Each of the game's trail or beam components copied out of `world`,
/// where its entity's pose puts it.
template <typename Ribbon>
void extractRibbons(world::World& world,
                    std::vector<world::ColumnQuery>& queries,
                    const std::optional<schema::ComponentRuntimeId>& pose,
                    std::vector<RibbonInstance<Ribbon>>& made) {
    made.clear();
    for (std::size_t component = 0; component < queries.size(); ++component) {
        queries[component].forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                RibbonInstance<Ribbon> instance{.entity = chunk.entities[row],
                                                .component = static_cast<std::uint32_t>(component)};
                std::memcpy(&instance.ribbon, chunk.columns[0] + (row * sizeof(Ribbon)), sizeof(Ribbon));
                if (pose) {
                    if (const auto* placed =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *pose))) {
                        instance.position = {placed->x, placed->y, placed->z};
                    }
                }
                made.push_back(instance);
            }
        });
    }
}

/// `instance` moved and turned by `turned` in its own axes; as it was by one
/// that is not finite.
void turn(ModelInstance& instance, const Turned& turned) noexcept {
    const std::array<float, 7> kSaid = {turned.x, turned.y, turned.z, turned.qx, turned.qy, turned.qz, turned.qw};
    if (!std::ranges::all_of(kSaid, [](float each) {
            return std::isfinite(each);
        })) {
        return;
    }
    // A pose of a place alone has a turn of all noughts, which is none.
    if (instance.rotation == std::array<float, 4>{}) {
        instance.rotation = {0, 0, 0, 1};
    }
    const auto [kX, kY, kZ, kW] = instance.rotation;
    // The way there, turned: twice across the axis, and that across it again.
    const std::array<double, 3> kAcross = {2.0 * ((kY * turned.z) - (kZ * turned.y)),
                                           2.0 * ((kZ * turned.x) - (kX * turned.z)),
                                           2.0 * ((kX * turned.y) - (kY * turned.x))};
    instance.position[0] += turned.x + (kW * kAcross[0]) + (kY * kAcross[2]) - (kZ * kAcross[1]);
    instance.position[1] += turned.y + (kW * kAcross[1]) + (kZ * kAcross[0]) - (kX * kAcross[2]);
    instance.position[2] += turned.z + (kW * kAcross[2]) + (kX * kAcross[1]) - (kY * kAcross[0]);
    // `unitOf` one of all noughts is no turn.
    const auto [kOwnX, kOwnY, kOwnZ, kOwnW] = unitOf({turned.qx, turned.qy, turned.qz, turned.qw});
    instance.rotation = {(kW * kOwnX) + (kX * kOwnW) + (kY * kOwnZ) - (kZ * kOwnY),
                         (kW * kOwnY) - (kX * kOwnZ) + (kY * kOwnW) + (kZ * kOwnX),
                         (kW * kOwnZ) + (kX * kOwnY) - (kY * kOwnX) + (kZ * kOwnW),
                         (kW * kOwnW) - (kX * kOwnX) - (kY * kOwnY) - (kZ * kOwnZ)};
}

/// What the first component of `components` that `entity` has says; no without one.
template <typename Component>
bool says(const world::World& world,
          world::EntityHandle entity,
          std::span<const schema::ComponentRuntimeId> components,
          bool Component::* what) {
    for (const schema::ComponentRuntimeId kEach : components) {
        if (const auto* found = static_cast<const Component*>(world.getErased(entity, kEach))) {
            return found->*what;
        }
    }
    return false;
}

} // namespace

void Scene::hideLayers(const std::vector<std::uint32_t>& layers) {
    state_->hiddenLayers = layers;
}

std::uint64_t Scene::modelsHidden() const noexcept {
    return state_->modelsHidden;
}

void Scene::hold(const std::optional<view::HeldPose>& held) noexcept {
    state_->held = held;
}

namespace {

/// Whether a place and turn stand at another: within a micrometre, and a
/// turn within what a float keeps of the millionth a drag writes. A turn
/// of all noughts, as a pose authored with none has, is none.
bool standsAt(const std::array<double, 7>& a, const std::array<double, 7>& b) noexcept {
    constexpr double kPlace = 1e-6;
    constexpr double kTurn = 1e-5;
    const auto kTurned = [](const std::array<double, 7>& pose) {
        const bool kNone = pose[3] == 0 && pose[4] == 0 && pose[5] == 0 && pose[6] == 0;
        return std::array<double, 4>{pose[3], pose[4], pose[5], kNone ? 1.0 : pose[6]};
    };
    const std::array<double, 4> kA = kTurned(a);
    const std::array<double, 4> kB = kTurned(b);
    for (std::size_t at = 0; at < 3; ++at) {
        if (std::abs(a[at] - b[at]) > kPlace) {
            return false;
        }
    }
    for (std::size_t at = 0; at < 4; ++at) {
        if (std::abs(kA[at] - kB[at]) > kTurn) {
            return false;
        }
    }
    return true;
}

std::array<double, 7> placeOf(const physics3d::Pose3D& pose) noexcept {
    return {pose.x, pose.y, pose.z, pose.qx, pose.qy, pose.qz, pose.qw};
}

} // namespace

void Scene::extract(world::World& world, const world_animation::ShownPoses* poses, const HandsInWorld* hands) {
    State& state = *state_;
    state.extracted.clear();
    state.posed.clear();
    state.poses = poses;
    // The held entity, while the World has neither put it where its hold
    // has it nor moved it from where it was when the hold began: a
    // commit that reaches the World ends the hold wherever it puts it.
    std::optional<world::EntityHandle> held;
    if (state.held.has_value() && state.held->serial != state.heldMet && state.pose.has_value()) {
        const world::EntityHandle kHeld{.slot = state.held->slot, .generation = state.held->generation};
        const auto* kPose = static_cast<const physics3d::Pose3D*>(world.getErased(kHeld, *state.pose));
        if (kPose != nullptr && state.heldSeen != state.held->serial) {
            state.heldSeen = state.held->serial;
            state.heldFrom = *kPose;
        }
        const std::array<double, 7> kHolds = {state.held->at[0],
                                              state.held->at[1],
                                              state.held->at[2],
                                              state.held->turn[0],
                                              state.held->turn[1],
                                              state.held->turn[2],
                                              state.held->turn[3]};
        if (kPose != nullptr &&
            (standsAt(placeOf(*kPose), kHolds) || !standsAt(placeOf(*kPose), placeOf(state.heldFrom)))) {
            state.heldMet = state.held->serial;
        } else if (kPose != nullptr) {
            held = kHeld;
        }
    }
    state.mirrors.clear();
    if (state.mirror.has_value()) {
        state.mirror->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                MirrorInstance instance{.entity = chunk.entities[row]};
                std::memcpy(&instance.mirror, chunk.columns[0] + (row * sizeof(Mirror)), sizeof(Mirror));
                state.mirrors.push_back(instance);
            }
        });
        std::ranges::sort(state.mirrors, {}, &MirrorInstance::entity);
    }
    // A model's layer is read where a mirror leaves one out.
    const bool kLayered = state.layer.has_value() && std::ranges::any_of(state.mirrors, [](const MirrorInstance& each) {
                              return each.mirror.withoutLayer != 0;
                          });
    state.modelsWithoutMesh = 0;
    for (std::size_t component = 0; component < state.models.size(); ++component) {
        state.models[component].forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                // One that names no mesh is nowhere, and there is nothing to
                // have ready for it either: nothing else is read of it. A game
                // may have thousands, one for each tree the wood draws itself.
                std::uint64_t mesh = 0;
                std::memcpy(&mesh, chunk.columns[0] + (row * sizeof(Model)) + offsetof(Model, mesh), sizeof(mesh));
                if (mesh == 0) {
                    ++state.modelsWithoutMesh;
                    continue;
                }
                ModelInstance instance{.entity = chunk.entities[row],
                                       .component = static_cast<std::uint32_t>(component)};
                if (kLayered || (!state.hiddenLayers.empty() && state.layer.has_value())) {
                    const auto* layer =
                        static_cast<const world::Layer*>(world.getErased(instance.entity, *state.layer));
                    instance.layer = layer != nullptr ? layer->layer : 0;
                    // Left out where an editor's preview hides its layer.
                    if (layer != nullptr && std::ranges::contains(state.hiddenLayers, layer->layer)) {
                        ++state.modelsHidden;
                        continue;
                    }
                }
                std::memcpy(&instance.model, chunk.columns[0] + (row * sizeof(Model)), sizeof(Model));
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.rotation = {pose->qx, pose->qy, pose->qz, pose->qw};
                    }
                    if (held == instance.entity) {
                        instance.position = state.held->at;
                        instance.rotation = {static_cast<float>(state.held->turn[0]),
                                             static_cast<float>(state.held->turn[1]),
                                             static_cast<float>(state.held->turn[2]),
                                             static_cast<float>(state.held->turn[3])};
                    }
                }
                for (const schema::ComponentRuntimeId kCasting : state.castings) {
                    if (const auto* casting = static_cast<const Casting*>(world.getErased(instance.entity, kCasting))) {
                        instance.casts = casting->kind <= static_cast<std::uint32_t>(Casts::Hidden)
                                             ? std::optional{static_cast<Casts>(casting->kind)}
                                             : std::nullopt;
                        break;
                    }
                }
                // Drawn where it is placed, if it is.
                for (const schema::ComponentRuntimeId kPlacement : state.placements) {
                    if (const auto* placed = static_cast<const Placed*>(world.getErased(instance.entity, kPlacement));
                        placed != nullptr && placed->placed) {
                        instance.position = {placed->x, placed->y, placed->z};
                        instance.placed = true;
                        break;
                    }
                }
                // Drawn where its hand is this frame, if it is.
                for (const schema::ComponentRuntimeId kTracking : state.tracking) {
                    const auto* tracked = static_cast<const Tracked*>(world.getErased(instance.entity, kTracking));
                    if (tracked == nullptr || hands == nullptr || tracked->hand == 0 || tracked->hand > hands->size()) {
                        continue;
                    }
                    if (const auto& kHand = (*hands)[tracked->hand - 1]; kHand.has_value()) {
                        instance.position = {
                            (*kHand)[0] + tracked->x, (*kHand)[1] + tracked->y, (*kHand)[2] + tracked->z};
                        instance.placed = false;
                        instance.tracked = true;
                        break;
                    }
                }
                for (const schema::ComponentRuntimeId kTurning : state.turnings) {
                    if (const auto* turned = static_cast<const Turned*>(world.getErased(instance.entity, kTurning))) {
                        turn(instance, *turned);
                        break;
                    }
                }
                // Drawn `lift` along the pose's own up.
                const auto [kX, kY, kZ, kW] = instance.rotation;
                const double kLift = instance.model.lift;
                instance.position[0] += kLift * 2.0 * ((kX * kY) - (kW * kZ));
                instance.position[1] += kLift * (1.0 - (2.0 * ((kX * kX) + (kZ * kZ))));
                instance.position[2] += kLift * 2.0 * ((kY * kZ) + (kW * kX));
                instance.joints = state.jointsPosed(instance);
                if (instance.joints != 0 && state.jumps) {
                    const auto* const kJumps =
                        static_cast<const world::Jumps*>(world.getErased(instance.entity, *state.jumps));
                    instance.jumps = kJumps != nullptr ? kJumps->count : 0;
                }
                state.extracted.push_back(instance);
            }
        });
    }
    // The first set, if any: a game declares at most one of each.
    const auto kFirstOf = [&world]<typename T>(std::optional<world::ColumnQuery>& query, std::optional<T>& into) {
        into.reset();
        if (!query.has_value()) {
            return;
        }
        query->forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            if (!into.has_value() && !chunk.entities.empty()) {
                T value;
                std::memcpy(&value, chunk.columns[0], sizeof(T));
                into = value;
            }
        });
    };
    kFirstOf(state.sun, state.sunNow);
    kFirstOf(state.sky, state.skyNow);
    kFirstOf(state.skyLight, state.skyLightNow);
    kFirstOf(state.skyChange, state.skyChangeNow);
    kFirstOf(state.clearSky, state.clearSkyNow);
    kFirstOf(state.sunDisc, state.sunDiscNow);
    kFirstOf(state.sunShadows, state.sunShadowsNow);
    kFirstOf(state.stars, state.starsNow);
    kFirstOf(state.clouds, state.cloudsNow);
    kFirstOf(state.fog, state.fogNow);
    kFirstOf(state.wind, state.windNow);
    state.sources.clear();
    for (world::ColumnQuery& query : state.sourceQueries) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                const world::EntityHandle kEntity = chunk.entities[row];
                const auto* const kPose =
                    state.pose ? static_cast<const physics3d::Pose3D*>(world.getErased(kEntity, *state.pose)) : nullptr;
                if (kPose == nullptr) {
                    continue;
                }
                PlacedSource source{.entity = (std::uint64_t{kEntity.generation} << 32U) | kEntity.slot,
                                    .position = {kPose->x, kPose->y, kPose->z},
                                    .rotation = {kPose->qx, kPose->qy, kPose->qz, kPose->qw}};
                std::memcpy(&source.source, chunk.columns[0] + (row * sizeof(WindSource)), sizeof(WindSource));
                if (state.velocity) {
                    if (const auto* const kGoes =
                            static_cast<const physics3d::Velocity3D*>(world.getErased(kEntity, *state.velocity))) {
                        source.velocity = {kGoes->x, kGoes->y, kGoes->z};
                    }
                }
                if (state.jumps) {
                    if (const auto* const kJumps =
                            static_cast<const world::Jumps*>(world.getErased(kEntity, *state.jumps))) {
                        source.jumps = kJumps->count;
                    }
                }
                state.sources.push_back(source);
            }
        });
    }
    state.punctual.clear();
    for (auto& [query, spot] : state.lightQueries) {
        const bool kSpot = spot;
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                LightInstance instance{.entity = chunk.entities[row], .spot = kSpot};
                if (kSpot) {
                    std::memcpy(&instance.light, chunk.columns[0] + (row * sizeof(SpotLight)), sizeof(SpotLight));
                } else {
                    PointLight point;
                    std::memcpy(&point, chunk.columns[0] + (row * sizeof(PointLight)), sizeof(PointLight));
                    instance.light = SpotLight{.lumens = point.lumens,
                                               .range = point.range,
                                               .color = point.color,
                                               .shadows = point.shadows,
                                               .radius = point.radius,
                                               .drawn = point.drawn};
                }
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.rotation = {pose->qx, pose->qy, pose->qz, pose->qw};
                    }
                }
                instance.crosses = says(world, instance.entity, state.crossings, &Crossing::crosses);
                state.punctual.push_back(instance);
            }
        });
    }
    state.probes.clear();
    for (world::ColumnQuery& query : state.probeQueries) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                ProbeInstance instance{.entity = chunk.entities[row]};
                std::memcpy(
                    &instance.probe, chunk.columns[0] + (row * sizeof(ReflectionProbe)), sizeof(ReflectionProbe));
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.rotation = {pose->qx, pose->qy, pose->qz, pose->qw};
                    }
                }
                instance.closed = says(world, instance.entity, state.walls, &Walls::closed);
                state.probes.push_back(instance);
            }
        });
    }
    // A light volume beside its entity's probe, or a room of its own.
    const std::size_t kProbes = state.probes.size();
    for (world::ColumnQuery& query : state.volumeQueries) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                LightVolume volume;
                std::memcpy(&volume, chunk.columns[0] + (row * sizeof(LightVolume)), sizeof(LightVolume));
                const auto kBeside = std::span{state.probes}.first(kProbes);
                if (const auto kFound = std::ranges::find(kBeside, chunk.entities[row], &ProbeInstance::entity);
                    kFound != kBeside.end()) {
                    kFound->volume = volume.volume;
                    continue;
                }
                ProbeInstance instance{.entity = chunk.entities[row], .volume = volume.volume};
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.rotation = {pose->qx, pose->qy, pose->qz, pose->qw};
                    }
                }
                instance.closed = says(world, instance.entity, state.walls, &Walls::closed);
                state.probes.push_back(instance);
            }
        });
    }
    state.comings.clear();
    for (world::ColumnQuery& query : state.comingQueries) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                Coming coming;
                std::memcpy(&coming, chunk.columns[0] + (row * sizeof(Coming)), sizeof(Coming));
                const auto* pose =
                    state.pose
                        ? static_cast<const physics3d::Pose3D*>(world.getErased(chunk.entities[row], *state.pose))
                        : nullptr;
                const auto kPlace = placeOf({.offsetX = coming.offsetX,
                                             .offsetY = coming.offsetY,
                                             .offsetZ = coming.offsetZ,
                                             .yaw = coming.yaw,
                                             .pitch = coming.pitch,
                                             .anchor = coming.anchor,
                                             .roll = coming.roll},
                                            pose);
                // Seen as a camera sees, at any aspect and near plane.
                const SceneCamera kThere = kPlace.has_value() ? SceneCamera{.eye = kPlace->eye,
                                                                            .yaw = kPlace->yaw,
                                                                            .pitch = kPlace->pitch,
                                                                            .fovY = coming.fovY,
                                                                            .near = 1,
                                                                            .aspect = 1,
                                                                            .orientation = kPlace->orientation}
                                                              : SceneCamera{.fovY = 0};
                if (seesOf(kThere)) {
                    state.comings.push_back({.entity = chunk.entities[row],
                                             .eye = kThere.eye,
                                             .axes = axesOf(kThere),
                                             .half = coming.fovY / 2});
                }
            }
        });
    }
    std::ranges::stable_sort(state.comings, {}, &ComingView::entity);
    state.comings.resize(std::min(state.comings.size(), kMostComings));
    state.emitters.clear();
    for (std::size_t component = 0; component < state.emitterQueries.size(); ++component) {
        state.emitterQueries[component].forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                EmitterInstance instance{.entity = chunk.entities[row],
                                         .component = static_cast<std::uint32_t>(component)};
                std::memcpy(
                    &instance.emitter, chunk.columns[0] + (row * sizeof(ParticleEmitter)), sizeof(ParticleEmitter));
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.way = turnOf({pose->qx, pose->qy, pose->qz, pose->qw})[1];
                    }
                }
                state.emitters.push_back(instance);
            }
        });
    }
    extractRibbons(world, state.trailQueries, state.pose, state.trails);
    extractRibbons(world, state.beamQueries, state.pose, state.beams);
    state.effects.clear();
    for (std::size_t component = 0; component < state.effectQueries.size(); ++component) {
        state.effectQueries[component].forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                particles::VfxInstance instance{.entity = chunk.entities[row],
                                                .component = static_cast<std::uint32_t>(component)};
                std::memcpy(&instance.player,
                            chunk.columns[0] + (row * sizeof(particles::VfxPlayer)),
                            sizeof(particles::VfxPlayer));
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.rotation = {pose->qx, pose->qy, pose->qz, pose->qw};
                    }
                }
                if (state.velocity) {
                    if (const auto* goes = static_cast<const physics3d::Velocity3D*>(
                            world.getErased(instance.entity, *state.velocity))) {
                        instance.velocity = {goes->x, goes->y, goes->z};
                    }
                }
                state.effects.push_back(instance);
            }
        });
    }
    state.covers.extract(world);
    state.stands.extract(world, state.pose);
    state.decals.clear();
    for (world::ColumnQuery& query : state.decalQueries) {
        query.forEachChunk(world, [&](const world::ColumnChunk& chunk) {
            for (std::size_t row = 0; row < chunk.entities.size(); ++row) {
                DecalInstance instance{.entity = chunk.entities[row]};
                std::memcpy(&instance.decal, chunk.columns[0] + (row * sizeof(Decal)), sizeof(Decal));
                if (state.pose) {
                    if (const auto* pose =
                            static_cast<const physics3d::Pose3D*>(world.getErased(instance.entity, *state.pose))) {
                        instance.position = {pose->x, pose->y, pose->z};
                        instance.rotation = {pose->qx, pose->qy, pose->qz, pose->qw};
                    }
                }
                state.decals.push_back(instance);
            }
        });
    }
}

std::span<const Matrix> Scene::extractedPalette() const noexcept {
    return state_->posed;
}

std::span<const ModelInstance> Scene::extracted() const noexcept {
    return state_->extracted;
}

std::span<const LightInstance> Scene::extractedLights() const noexcept {
    return state_->punctual;
}

std::span<const ProbeInstance> Scene::extractedProbes() const noexcept {
    return state_->probes;
}

std::span<const EmitterInstance> Scene::extractedEmitters() const noexcept {
    return state_->emitters;
}

std::span<const TrailInstance> Scene::extractedTrails() const noexcept {
    return state_->trails;
}

std::span<const BeamInstance> Scene::extractedBeams() const noexcept {
    return state_->beams;
}

std::span<const DecalInstance> Scene::extractedDecals() const noexcept {
    return state_->decals;
}

} // namespace rawframe::render_scene
