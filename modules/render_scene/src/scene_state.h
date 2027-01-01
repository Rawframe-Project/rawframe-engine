#pragma once

// A scene's state: what it reads from a World, what it extracted,
// and the frame it queues from that, shared by its extraction
// (extract.cpp) and its queueing (scene.cpp).

#include "bounded.h"
#include "clusters.h"
#include "covers.h"
#include "lights.h"
#include "placements.h"
#include "probes.h"
#include "rawframe/execution/step_workers.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/scene.h"
#include "rawframe/world/column_query.h"
#include "resting.h"
#include "skinning.h"
#include "stands.h"

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

struct FlatSide;

/// Whether an instance's values are all ones it can be drawn with.
[[nodiscard]] bool wellFormed(const ModelInstance& instance) noexcept;

struct Scene::State {
    SceneSettings settings;
    /// The presented World's time, and the wind to draw in.
    double seconds = 0;
    /// The World's time the particles are at, while it runs. They are stepped
    /// for a frame that is never drawn too, so this moves with every one.
    std::optional<double> running;
    std::optional<double> flownTo;
    SceneWind blowing;
    std::vector<world::ColumnQuery> models;
    std::optional<world::ColumnQuery> sun;
    std::optional<world::ColumnQuery> sky;
    std::optional<world::ColumnQuery> skyLight;
    std::optional<world::ColumnQuery> skyChange;
    std::optional<world::ColumnQuery> clearSky;
    std::optional<world::ColumnQuery> sunDisc;
    std::optional<world::ColumnQuery> sunShadows;
    std::optional<world::ColumnQuery> stars;
    std::optional<world::ColumnQuery> clouds;
    std::optional<world::ColumnQuery> fog;
    std::optional<world::ColumnQuery> wind;
    std::vector<world::ColumnQuery> sourceQueries;
    /// `world::Jumps`, in a World that counts them.
    std::optional<schema::ComponentRuntimeId> jumps;
    /// The mirrors' query, and what the frame extracted.
    std::optional<world::ColumnQuery> mirror;
    std::vector<MirrorInstance> mirrors;
    /// The point lights' queries, then the spot lights'.
    std::vector<std::pair<world::ColumnQuery, bool>> lightQueries;
    /// The reflection probes' queries, and what the frame extracted.
    std::vector<world::ColumnQuery> probeQueries;
    std::vector<ProbeInstance> probes;
    std::vector<world::ColumnQuery> volumeQueries;
    std::map<std::uint64_t, std::shared_ptr<const light_volume::Volume>> volumes;
    /// The views to come: their queries, and those extracted, in the order of
    /// their entities.
    std::vector<world::ColumnQuery> comingQueries;
    std::vector<ComingView> comings;
    /// The decals' queries, and what the frame extracted.
    std::vector<world::ColumnQuery> decalQueries;
    std::vector<DecalInstance> decals;
    /// What grows.
    CoverFeed covers;
    /// What stands at given places.
    StandFeed stands;
    /// The particle emitters', trails', beams', and effects' queries, what the frame
    /// extracted, and the view's accounting of them from
    /// frame to frame.
    std::vector<world::ColumnQuery> emitterQueries;
    std::vector<world::ColumnQuery> trailQueries;
    std::vector<world::ColumnQuery> beamQueries;
    std::vector<world::ColumnQuery> effectQueries;
    std::vector<particles::EmitterInstance> emitters;
    std::vector<particles::TrailInstance> trails;
    std::vector<particles::BeamInstance> beams;
    std::vector<particles::VfxInstance> effects;
    particles::Particles particles;
    /// What the first of a headset's eyes played for them all, from between
    /// them, and where that is.
    particles::Frame played;
    /// Who plays them beside the rest of the choosing; none without helpers.
    std::unique_ptr<execution::StepWorkers> beside;
    std::array<double, 3> playedFrom{};
    /// The lines shown, and the gizmo with its part lit.
    std::vector<SceneLine> lines;
    std::optional<view::GizmoMark> gizmo;
    view::GizmoPart gizmoLit = view::GizmoPart::None;
    bool ground = false;
    std::vector<LightInstance> punctual;
    std::optional<schema::ComponentRuntimeId> pose;
    std::optional<schema::ComponentRuntimeId> velocity;
    /// Each entity's layer, and the layers whose models are left out.
    std::optional<schema::ComponentRuntimeId> layer;
    std::vector<std::uint32_t> hiddenLayers;
    std::uint64_t modelsHidden = 0;
    /// Of the World as it was extracted last, those that name no mesh.
    std::size_t modelsWithoutMesh = 0;
    /// What an editor's drag holds, the last hold the World was seen to
    /// meet or move away from, and the World's pose of it when the hold
    /// (by its serial) was first seen.
    std::optional<view::HeldPose> held;
    std::uint64_t heldMet = 0;
    std::uint64_t heldSeen = 0;
    physics3d::Pose3D heldFrom;
    /// The game's placements and turnings, how its models cast, and its tracking.
    std::vector<schema::ComponentRuntimeId> placements;
    std::vector<schema::ComponentRuntimeId> turnings;
    std::vector<schema::ComponentRuntimeId> castings;
    /// What says that a probe's box is closed, and that a lamp crosses.
    std::vector<schema::ComponentRuntimeId> walls;
    std::vector<schema::ComponentRuntimeId> crossings;
    std::vector<schema::ComponentRuntimeId> tracking;
    std::map<std::uint64_t, Bounded> meshes;
    /// The grounds' textures, each by its place from the first identity.
    std::vector<std::shared_ptr<const texture::Texture>> groundTextures;
    /// The draws of the model being placed that are in view.
    std::vector<SceneDraw> seen;
    /// What a chunk of it casts, where that is not all it draws.
    std::vector<SceneDraw> casting;
    /// A model's runs whole, and the pieces that stand for each, if any.
    std::vector<SceneDraw> whole;
    std::vector<std::span<const mesh::Piece>> piecesOf;
    /// Each game material's place in the frame's materials, and whether
    /// the material at each place is translucent.
    std::map<std::uint64_t, std::uint32_t> materials;
    std::vector<bool> translucent;
    std::vector<ModelInstance> extracted;
    /// The extracted skinned models' palettes, those a frame asked for, and the
    /// joints each mesh's skin names found among its skeleton's bones.
    std::vector<Matrix> posed;
    /// What poses the extracted models, while they may ask it.
    const world_animation::ShownPoses* poses = nullptr;
    /// A skinned model that the frame may draw, which its draws name by `palette`
    /// until `poseDraw`; where the frame before drew it; and its place among the
    /// frame's palettes once something shows it.
    struct AskedFigure {
        std::size_t model = 0;
        const Placements::Placement* was = nullptr;
        bool answered = false;
        std::uint32_t palette = 0;
        std::uint32_t previousPalette = 0;
        std::uint32_t joints = 0;
    };
    std::vector<AskedFigure> figures;
    /// The figure being posed, as the frame shows it.
    animation::Pose shownPose;
    Skinning skinning;

    /// How many joints of the model's mesh its entity's animation poses; none for
    /// one that is not skinned or was not played.
    [[nodiscard]] std::uint32_t jointsPosed(const ModelInstance& instance);
    /// How large a model is in the picture: its mesh's height as it is drawn, the largest
    /// of its scales, and a line of the picture there, which is nought or less where the
    /// eye is within it.
    struct Seen {
        double tall = 0;
        double largest = 0;
        double line = 0;
    };
    [[nodiscard]] Seen seenAs(const ModelInstance& instance, float radius) const;
    /// Hangs its springs on `shownPose`, where the model is large enough to show them.
    void hangOn(const ModelInstance& instance, float radius);
    /// How the frame shows the model's figure: between the steps, or between poses some
    /// ticks apart where it is small in the picture. `radius` is its mesh's.
    [[nodiscard]] world_animation::ShownPose shownPoseOf(const ModelInstance& instance, float radius) const;
    /// Makes a skinned model's palette, unless it is made.
    void posePalette(ModelInstance& instance);
    /// Gives a draw that is drawn, or cast into a shadow, its palettes of the frame.
    void poseDraw(SceneDraw& draw);
    std::optional<Sun> sunNow;
    std::optional<Sky> skyNow;
    std::optional<SkyLight> skyLightNow;
    std::optional<SkyChange> skyChangeNow;
    std::optional<ClearSky> clearSkyNow;
    /// The same for the views in its mirrors.
    std::shared_ptr<SkyKeeper> skies = std::make_shared<SkyKeeper>();
    std::optional<SunDisc> sunDiscNow;
    std::optional<SunShadows> sunShadowsNow;
    std::optional<Stars> starsNow;
    std::optional<Clouds> cloudsNow;
    /// How far the clouds were carried, in meters (`Scene::carryClouds`).
    std::array<double, 2> cloudsDrift{};
    std::optional<Fog> fogNow;
    std::optional<Wind> windNow;
    std::vector<PlacedSource> sources;
    /// Whether the sky is drawn graded.
    bool gradedSky = false;
    std::vector<const ModelInstance*> order;
    SceneFrame frame;
    /// What a later frame measures its motion from: each model as it was drawn,
    /// by entity and component; the World's time and wind; the eye, if it saw,
    /// and its view and projection, unjittered; and whether it was metered.
    struct Drawn {
        Placements placed;
        std::optional<double> seconds;
        std::optional<SceneWind> wind;
        std::vector<AirRow> moved;
        std::optional<std::array<double, 3>> eye;
        Matrix viewProjection{};
        /// The count of jumps of the entity the camera was on.
        std::optional<std::uint32_t> jumps;
        bool metered = false;
        /// The seconds since the frame before it.
        float elapsed = 0;
    };
    /// The frame drawn last, whose picture is the one kept, and the one queued
    /// after it, which takes its place once the next is queued, unless it was
    /// never drawn; and the seconds since the one drawn that frames never drawn
    /// were to be metered over.
    Drawn before;
    Drawn latest;
    bool undrawn = false;
    float unmetered = 0;
    /// Every model a punctual light's shadow may take, with its bounding
    /// sphere relative to the eye, in draw order; and whether each light
    /// kept for the view asks for shadows.
    std::vector<ShadowCandidate> candidates;
    std::vector<ShadowAsker> shadowed;
    RestingCasters resting;
    /// Where each material was last named for the uploads.
    std::vector<std::size_t> namedAt;
    /// What the clusters name this frame.
    std::vector<ClusterName> named;
    /// The closed rooms of the open frame, those its view does not see too.
    std::vector<ClosedRoom> rooms;
    /// The models near enough to cast into the sun's cascades.
    std::vector<ShadowCandidate> sunCandidates;
    /// The boxes about the translucent models in view, of no cascade yet: the
    /// depth does not hold them, and they ask the sun's map.
    std::vector<ShadowAsking> glass;
    /// The frames queued that were drawn.
    std::uint64_t frames = 0;
    /// Whether the eye went on from the frame drawn last, not first nor cut
    /// away.
    bool continuous = false;

    /// What a mirror's view is cut by: the plane of its surface, as
    /// `SceneMirror` gives one, and the surface's entity, which it does not
    /// show. None for any other view.
    struct Behind {
        std::array<float, 3> normal{0, 1, 0};
        float offset = 0;
        world::EntityHandle surface;
        /// The part of the picture that is seen (`SceneMirror::window`), and
        /// what its mirror leaves out: beyond so far, from the surface where
        /// that is a pane and else from the eye behind it; smaller than so much
        /// of half the picture's height; on this layer; nought for none.
        std::array<float, 4> window{-1, -1, 1, 1};
        bool pane = false;
        float reach = 0;
        float smallest = 0;
        std::uint32_t withoutLayer = 0;
        /// No place it shows is farther from its eye.
        float ahead = std::numeric_limits<float>::infinity();
    };
    std::optional<Behind> behind;
    /// The scene as the view's mirror shows it, made when one is first in
    /// view, and the mirror the frame before had.
    std::unique_ptr<State> reflecting;
    struct MirrorHeld {
        world::EntityHandle entity;
        Mirror mirror;
        float share = 1;
    };
    std::optional<MirrorHeld> mirrorBefore;
    /// The other surfaces in view then that have a mirror, without theirs: it
    /// rested, at a resolution of nought, or another went before it.
    std::vector<world::EntityHandle> mirrorsResting;
    /// The mirrors in view and for how many frames in a row, as far as the
    /// device has told, none of them saw it; and the frames that asked and were
    /// not answered yet, the oldest first.
    struct MirrorSight {
        world::EntityHandle entity;
        std::uint32_t unseen = 0;
    };
    std::vector<MirrorSight> mirrorSights;
    struct MirrorsAskedIn {
        std::vector<world::EntityHandle> mirrors;
        std::shared_ptr<std::optional<std::uint32_t>> seen;
    };
    std::vector<MirrorsAskedIn> mirrorsAskedIn;
    /// Whether the sun's shadows were drawn for it alone in that frame.
    bool shadowedAlone = false;
    /// Where the frame's mirror is seen from, if it reads the view's cascades.
    std::optional<SceneCamera> shadowedAlike;

    /// Leaves the next frame nothing to measure from.
    void beginAnew() noexcept;
    void rested() noexcept;

    /// The frame's mirror, chosen and queued: of the flat surfaces in view
    /// that have one, that which fills most of the picture (mirror.cpp).
    void reflect(const SceneCamera& camera);
    /// Takes what the device told of the mirrors asked about.
    void hearOfMirrors();
    /// Whether a model lets through what is behind it: all of it, or some part.
    struct Clear {
        bool all = false;
        bool any = false;
    };
    [[nodiscard]] Clear seenThrough(const ModelInstance& instance, const Bounded& mesh) const;
    /// How far off what one sees through goes in the plane of `pane`, as far as it is
    /// in view: all of it there shows the pane's picture.
    [[nodiscard]] float glassEnds(const FlatSide& pane,
                                  const std::array<double, 3>& eye,
                                  const std::array<std::array<float, 3>, 3>& axes,
                                  const ViewShape& view) const;

    /// The camera's post processes as the frame runs them.
    void postProcessesOf(const SceneCamera& camera);

    void lights();
    void takeClearSky();

    /// The sun's cascades for this view: the view from the near
    /// plane to the shadows' distance split between them, the logarithmic
    /// and uniform schemes blended; each a square in the sun's axes around
    /// its slice's bounding sphere, whose radius depends only on the lens so
    /// the square keeps its size as the eye turns, placed on whole texels
    /// of the World, not the eye, so it does not shimmer as the eye moves.
    /// Its depth reaches the shadows' distance toward the sun, for casters
    /// between the sun and the view.
    const SceneFrame& queue(const SceneCamera& camera, const HeadsEyes& eyes = {});
    /// The frame's particles, as `Scene::queueEye` has them.
    void playParticles(const SceneCamera& camera, const HeadsEyes& eyes);

    /// Names `mesh` drawn with `material` for the frame, `size` large.
    void name(std::uint64_t mesh, std::uint32_t material, float size, NamedFor why);
    /// Why what lies in a sphere out of view is wanted, its `center` relative
    /// to `eye`, and how large it is there: by a view to come, of the frame's
    /// `aspect` and `near` and its sun casting as far as `shadows`, or by the
    /// World alone.
    [[nodiscard]] std::pair<NamedFor, float> wantedAt(const Vector& center,
                                                      float radius,
                                                      const std::array<double, 3>& eye,
                                                      float aspect,
                                                      float near,
                                                      float shadows) const;
    /// Names what a model that draws nothing now would draw: for a view to come
    /// that it would be in once shown, else after all else. The rest as in
    /// `wantedAt`.
    void nameHidden(const Bounded& bounds,
                    const ModelInstance& instance,
                    const std::array<double, 3>& eye,
                    float aspect,
                    float near,
                    float shadows);
    /// Names what grows and stands, of every kind and level: whichever the
    /// view needs next, it stands about the eye in numbers.
    void namePlants();

    /// Each cascade's casters: the models that reach its box, which runs from
    /// the shadows' distance toward the sun to past its slice, and whose shadow
    /// may fall where `camera`, whose view this is, or a mirror that reads the
    /// same cascades sees it, or where a lit particle asks for it; in draw order,
    /// one after another, a model in two cascades in both. Past the models'
    /// limit, the rest are left out.
    void castIntoCascades(const SceneCamera& camera);
    /// The boxes of the frame's lit emitters about all places where their
    /// particles ask a cascade: a particle asks at its corners and a good deal
    /// about them, also past the view's edge.
    [[nodiscard]] std::vector<ShadowAsking> litBoxes(const SceneCamera& camera) const;
    /// The same in pieces, each about as wide as a cell of a cascade's grid or a
    /// particle: most of a trail's one box lies outside the trail.
    [[nodiscard]] std::vector<ShadowAsking> litPieces(const SceneCamera& camera) const;

    /// The temporal inputs: the jitter, and the frame before's view
    /// taking this frame's places, unless this is the first or the eye cut.
    void temporal(const SceneCamera& camera, bool sees);
};

} // namespace rawframe::render_scene
