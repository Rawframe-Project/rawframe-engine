#include "cameras.h"

#include "rawframe/physics3d/components.h"
#include "rawframe/world/jumps.h"

namespace rawframe::render_scene {

namespace {

/// A client's view without a camera of its own: behind its player and
/// above, looking a little down, in a sunny day's exposure.
constexpr Camera kDefaultCamera{
    .offsetX = 0, .offsetY = 3, .offsetZ = 6, .yaw = 0, .pitch = -0.35F, .fovY = 1, .near = 0.1F, .exposure = 15};

} // namespace

GameCameras::GameCameras(const GameScene& game)
    : cameras_(game.cameras), autoExposure_(game.autoExposure), grading_(game.grading), occlusion_(game.occlusion),
      bloom_(game.bloom), localExposure_(game.localExposure), reflections_(game.reflections),
      motionBlur_(game.motionBlur), depthOfField_(game.depthOfField), contactShadows_(game.contactShadows),
      clearance_(game.clearance), postProcesses_(game.postProcesses) {
}

bool GameCameras::read(world::World& world, world::EntityHandle entity, SceneCamera& camera) const {
    const Camera* const kPlaced = cameraOf(world, entity);
    const Camera view = kPlaced != nullptr ? *kPlaced : kDefaultCamera;
    camera.yaw = view.yaw;
    camera.pitch = view.pitch;
    camera.fovY = view.fovY;
    camera.near = view.near;
    camera.exposure = view.exposure;
    camera.tonemapper = view.tonemapper;
    const auto kRead = [&world, entity]<typename T>(const std::optional<schema::ComponentTypeId>& component,
                                                    std::optional<T>& into) {
        into.reset();
        if (component.has_value()) {
            if (const auto kId = world.registry().find(*component)) {
                if (const auto* asked = static_cast<const T*>(world.getErased(entity, *kId))) {
                    into = *asked;
                }
            }
        }
    };
    kRead(grading_, camera.grading);
    kRead(reflections_, camera.reflections);
    kRead(motionBlur_, camera.motionBlur);
    kRead(depthOfField_, camera.depthOfField);
    kRead(contactShadows_, camera.contactShadows);
    kRead(bloom_, camera.bloom);
    kRead(localExposure_, camera.localExposure);
    kRead(occlusion_, camera.occlusion);
    kRead(autoExposure_, camera.metering);
    // Its post processes, in the game's order.
    camera.postProcesses.clear();
    for (const schema::ComponentTypeId kComponent : postProcesses_) {
        if (const auto kProcess = world.registry().find(kComponent)) {
            if (const auto* asked = static_cast<const PostProcess*>(world.getErased(entity, *kProcess))) {
                camera.postProcesses.push_back(*asked);
            }
        }
    }
    const auto kPose = world.registry().key<physics3d::Pose3D>();
    camera.orientation.reset();
    if (const auto kPlace = placeOf(view, kPose ? world.get(entity, *kPose) : nullptr)) {
        camera.eye = kPlace->eye;
        camera.yaw = kPlace->yaw;
        camera.pitch = kPlace->pitch;
        camera.orientation = kPlace->orientation;
    }
    // A fixed camera stays where it is when its entity jumps.
    const bool kFixed = view.anchor == kCameraFixed;
    const auto kCount = world.registry().key<world::Jumps>();
    camera.jumps.reset();
    if (!kFixed) {
        // An entity gets its count with its first jump.
        const world::Jumps* const kJumps = kCount ? world.get(entity, *kCount) : nullptr;
        camera.jumps = kJumps != nullptr ? kJumps->count : 0;
    }
    return kPlaced != nullptr;
}

const Camera* GameCameras::cameraOf(world::World& world, world::EntityHandle entity) const {
    for (const schema::ComponentTypeId kComponent : cameras_) {
        if (const auto kCamera = world.registry().find(kComponent)) {
            if (const auto* placed = static_cast<const Camera*>(world.getErased(entity, *kCamera))) {
                return placed;
            }
        }
    }
    return nullptr;
}

void GameCameras::clear(world::World& world,
                        world::EntityHandle entity,
                        const physics3d::StaticGeometrySource* among,
                        Clearing& clearing,
                        execution::MonotonicInstant now,
                        SceneCamera& camera) const {
    const Clearance* asked = nullptr;
    if (clearance_.has_value()) {
        if (const auto kClearance = world.registry().find(*clearance_)) {
            asked = static_cast<const Clearance*>(world.getErased(entity, *kClearance));
        }
    }
    const auto kPose = world.registry().key<physics3d::Pose3D>();
    const physics3d::Pose3D* const kStands = kPose ? world.get(entity, *kPose) : nullptr;
    const Camera* const kPlaced = cameraOf(world, entity);
    if (asked == nullptr || kStands == nullptr || among == nullptr ||
        (kPlaced != nullptr && kPlaced->anchor == kCameraFixed)) {
        clearing.forget();
        return;
    }
    clearing.counted(camera.jumps);
    camera.eye = clearing.keep(*asked, *kStands, camera.eye, *among, now);
}

} // namespace rawframe::render_scene
