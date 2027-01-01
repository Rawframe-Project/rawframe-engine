#pragma once

// A game's own scene: which of its components are the scene's, and the meshes,
// covers, stands and volumes it names.

#include "rawframe/execution/share.h"
#include "rawframe/kest/program.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/world_kest/game_files.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

/// A game's scene, declared: its model components, its camera
/// components (a player's and its views'), its sun and sky
/// components, if it has them, and its meshes.
struct GameScene {
    std::vector<schema::ComponentTypeId> models;
    std::vector<schema::ComponentTypeId> placements;
    std::vector<schema::ComponentTypeId> turnings;
    std::vector<schema::ComponentTypeId> castings;
    std::vector<schema::ComponentTypeId> walls;
    std::vector<schema::ComponentTypeId> crossings;
    std::vector<schema::ComponentTypeId> tracking;
    std::vector<schema::ComponentTypeId> cameras;
    /// The views into render textures.
    std::optional<schema::ComponentTypeId> view;
    std::optional<schema::ComponentTypeId> autoExposure;
    std::optional<schema::ComponentTypeId> grading;
    std::optional<schema::ComponentTypeId> occlusion;
    std::optional<schema::ComponentTypeId> bloom;
    std::optional<schema::ComponentTypeId> localExposure;
    std::optional<schema::ComponentTypeId> reflections;
    std::optional<schema::ComponentTypeId> motionBlur;
    std::optional<schema::ComponentTypeId> depthOfField;
    std::optional<schema::ComponentTypeId> contactShadows;
    std::optional<schema::ComponentTypeId> clearance;
    std::optional<schema::ComponentTypeId> sun;
    std::optional<schema::ComponentTypeId> sky;
    std::optional<schema::ComponentTypeId> skyLight;
    std::optional<schema::ComponentTypeId> skyChange;
    std::optional<schema::ComponentTypeId> clearSky;
    std::optional<schema::ComponentTypeId> sunDisc;
    std::optional<schema::ComponentTypeId> sunShadows;
    std::optional<schema::ComponentTypeId> stars;
    std::optional<schema::ComponentTypeId> clouds;
    std::optional<schema::ComponentTypeId> fog;
    std::optional<schema::ComponentTypeId> wind;
    std::optional<schema::ComponentTypeId> mirror;
    std::vector<schema::ComponentTypeId> windSources;
    std::vector<schema::ComponentTypeId> points;
    std::vector<schema::ComponentTypeId> spots;
    std::vector<schema::ComponentTypeId> probes;
    /// The views to come.
    std::vector<schema::ComponentTypeId> comings;
    std::vector<schema::ComponentTypeId> decals;
    /// A camera's post processes, in the game's order.
    std::vector<schema::ComponentTypeId> postProcesses;
    /// The particle emitters, trails, and beams.
    std::vector<schema::ComponentTypeId> emitters;
    std::vector<schema::ComponentTypeId> trails;
    std::vector<schema::ComponentTypeId> beams;
    /// The visual effects' components and documents.
    std::vector<schema::ComponentTypeId> effects;
    particles::Documents documents;
    std::vector<schema::ComponentTypeId> covers;
    std::vector<SceneCoverDocument> coverDocuments;
    std::vector<std::pair<std::string, schema::ComponentTypeId>> splines;
    std::vector<schema::ComponentTypeId> splinePoints;
    std::vector<schema::ComponentTypeId> stands;
    std::vector<SceneStandDocument> standDocuments;
    std::vector<schema::ComponentTypeId> volumes;
    std::vector<SceneVolumeDocument> volumeDocuments;
    std::vector<SceneMesh> meshes;
};

/// Finds the game's components of `rawframe.model`'s types, whose layouts
/// in `program` must be what this module reads, and its meshes. Refuses
/// (`NoModels`) a game with no model component, and (`BadComponents`) one
/// with two cameras, auto-exposures, gradings, ambient occlusions, blooms,
/// local exposures, screen-space reflections, motion blurs, depths of field, contact
/// shadows, suns, or skies.
[[nodiscard]] result::Result<GameScene>
loadGameScene(const world_kest::GameFiles& game, const kest::Program& program, const execution::Helpers& helpers = {});

} // namespace rawframe::render_scene
