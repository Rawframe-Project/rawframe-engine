#pragma once

// What an editor's preview draws over its scene, kind by kind: each
// body's collider and each light's reach as lines, so an author sees what
// the models do not show.

#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/world/column_query.h"
#include "rawframe/world/world.h"
#include "rawframe/world_kest/drawings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rawframe::render_scene {

/// The color a body's lines are drawn in: a static body grey, a
/// kinematic one blue, a dynamic one green, dim while `velocity` says it
/// rests, orange while `contact` says it touches another, and a
/// sensor cyan.
[[nodiscard]] std::array<float, 4>
colliderColor(const physics3d::Body3D& body,
              const std::optional<physics3d::Velocity3D>& velocity,
              const std::optional<physics3d::Contact3D>& contact = std::nullopt) noexcept;

/// `body`'s collider where `pose` puts it, appended to `lines`: a box's
/// twelve edges; a sphere's three great circles; a capsule's or a
/// cylinder's two end rings and four sides; nothing for a mesh. In its
/// `colliderColor`.
void addColliderLines(const physics3d::Body3D& body,
                      const physics3d::Pose3D& pose,
                      std::vector<SceneLine>& lines,
                      const std::optional<physics3d::Velocity3D>& velocity = std::nullopt,
                      const std::optional<physics3d::Contact3D>& contact = std::nullopt);

/// The hardest hit of a body that `contact` says touched another this
/// step, as a line half a meter from `pose` along its normal;
/// nothing where none was hit.
void addContactLines(const physics3d::Pose3D& pose, const physics3d::Contact3D& contact, std::vector<SceneLine>& lines);

/// `light`'s reach, appended to `lines`: three circles of its range about
/// it, and a spot's way to its range and the ring its cone reaches there.
/// Yellow.
void addLightLines(const LightInstance& light, std::vector<SceneLine>& lines);

/// A box an editor outlines what an author chose with, its center
/// and then half its sides along x, y, and z: its twelve edges, in
/// `color`, drawn over what is nearer, appended to `lines`.
void addOutlineLines(const std::array<double, 6>& box,
                     const std::array<float, 3>& color,
                     std::vector<SceneLine>& lines);

/// The shapes a game's present systems drew (`rawframe.debug`) on the
/// channels `channels` names (bit n for channel n), appended to `lines`
/// until it holds `kMostSceneLines`: a line, an arrow with a head of four
/// strokes, a box's twelve edges, a sphere's three great circles; each in
/// its color, behind what is nearer. How many shapes did not fit.
std::size_t
addDebugLines(const world_kest::PresentedDrawings& drawings, std::uint32_t channels, std::vector<SceneLine>& lines);

/// The overlays `overlays` asks for (`view::Overlay` bits), appended to
/// `lines` until it holds `kMostSceneLines`: each body's collider in
/// `world`, `bodies` resolved on first need and kept, each light in
/// and each light in `lights`. The ground's grid is the scene's own
/// (`Scene::showGround`), drawn over the picture.
void drawOverlays(world::World& world,
                  std::uint8_t overlays,
                  std::span<const LightInstance> lights,
                  std::optional<world::ColumnQuery>& bodies,
                  std::vector<SceneLine>& lines);

} // namespace rawframe::render_scene
