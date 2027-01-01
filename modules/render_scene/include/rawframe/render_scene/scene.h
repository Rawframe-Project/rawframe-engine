#pragma once

// The 3D scene's CPU half: entities with
// `rawframe.model` models, copied out of a World where their poses put
// them, then seen through a camera, culled, and put in an order a device
// draws, lit by the sun and the sky. Client only; a server carries the same
// components as plain values and links none of this.
//
// Positions stay in doubles until the view: every instance is placed
// relative to the eye before it becomes floats.
// The projection is reversed-Z with an infinite far plane: the
// near plane maps to depth one, the horizon to nought.

#include "rawframe/cover/cover.h"
#include "rawframe/cover/placement.h"
#include "rawframe/execution/share.h"
#include "rawframe/kest/program.h"
#include "rawframe/light_volume/volume.h"
#include "rawframe/material/material.h"
#include "rawframe/material/post_process.h"
#include "rawframe/mesh/mesh.h"
#include "rawframe/particles/particles.h"
#include "rawframe/physics3d/components.h"
#include "rawframe/render_scene/camera.h"
#include "rawframe/render_scene/clear_sky.h"
#include "rawframe/render_scene/components.h"
#include "rawframe/render_scene/draw.h"
#include "rawframe/render_scene/lens.h"
#include "rawframe/render_scene/scene_mesh.h"
#include "rawframe/render_scene/wind.h"
#include "rawframe/result/result.h"
#include "rawframe/schema/registry.h"
#include "rawframe/stand/packed.h"
#include "rawframe/terrain/ground.h"
#include "rawframe/texture/texture.h"
#include "rawframe/view/gizmo.h"
#include "rawframe/view/preview.h"
#include "rawframe/world/world.h"
#include "rawframe/world_animation/animation.h"
#include "rawframe/world_kest/game_files.h"

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace rawframe::render_scene {

/// The engine's own meshes (`rawframe.model`'s BOX, SPHERE, CYLINDER, and
/// CAPSULE), each one meter from its center to its sides; and GRID, a flat
/// square of half sides one facing up, a vertex every `kGridCells`th of
/// its side, for a surface its material moves.
inline constexpr std::uint64_t kBox = 0x3ff8cd61f01cf46bULL;
inline constexpr std::uint64_t kSphere = 0x2c6b82d75f7be712ULL;
inline constexpr std::uint64_t kCylinder = 0xaee26a717a3a62a0ULL;
inline constexpr std::uint64_t kCapsule = 0x63ed148327123836ULL;
inline constexpr std::uint64_t kGrid = 0x69141af91800441eULL;
inline constexpr std::uint32_t kGridCells = 128;

/// One of the engine's own meshes, made anew; none for another identity.
[[nodiscard]] std::shared_ptr<const mesh::Mesh> engineMesh(std::uint64_t id);

/// A mesh the scene may draw, by the identity a Model names it by.
/// A compiled material as a device reads it (`material::blobOf`),
/// then its interface inputs' values. That of a material that blends
/// also carries `kBlendsFlag` among its flags (`blending`).
using MaterialBlob = std::array<float, material::kBlobFloats + material::kParameterFloats>;

/// The flag of a material that blends over what is behind it, or lets it
/// through: beside `material::blobOf`'s flags, in the same float. It alone
/// says how the material's models are drawn and how their shadow is cut, so
/// whoever makes a frame by hand has it with the blob.
inline constexpr std::uint32_t kBlendsFlag = 32;
/// The flag `material::blobOf` gives a material no light falls on.
inline constexpr std::uint32_t kUnlitFlag = 1;
/// The flag it gives one whose faces are seen from behind too.
inline constexpr std::uint32_t kDoubleSidedFlag = 64;
inline constexpr std::size_t kFlagsAt = 15;
/// Where a masked material's cutoff is; nought for any other.
inline constexpr std::size_t kCutoffAt = 14;
/// Where a material's opacity is.
inline constexpr std::size_t kOpacityAt = 12;

[[nodiscard]] constexpr bool blends(const MaterialBlob& blob) noexcept {
    return (static_cast<std::uint32_t>(blob[kFlagsAt]) & kBlendsFlag) != 0;
}
/// `blob`, of a material that blends.
[[nodiscard]] constexpr MaterialBlob blending(MaterialBlob blob) noexcept {
    blob[kFlagsAt] = static_cast<float>(static_cast<std::uint32_t>(blob[kFlagsAt]) | kBlendsFlag);
    return blob;
}

/// A material's blob and its parameters as a device reads them.
[[nodiscard]] MaterialBlob sceneBlobOf(const std::array<float, material::kBlobFloats>& blob,
                                       const std::array<float, material::kParameterFloats>& parameters = {}) noexcept;

/// A model without a material: OpenPBR's surface but for a white base
/// color, so the model's color is its base color.
[[nodiscard]] MaterialBlob noMaterial() noexcept;

/// The texture a material samples, as a device binds it: the game's
/// texture by the identity its `texture` line gives it, none when nought,
/// and the material's declared sampler state.
struct SceneTexture {
    std::uint64_t id = 0;
    material::Filter filter = material::Filter::Linear;
    material::Address address = material::Address::Repeat;

    friend bool operator==(const SceneTexture&, const SceneTexture&) = default;
};

/// A material's textures: its base, packed, emission, and
/// normal textures, each none when its identity is nought; and those a
/// program material's own table holds, in its slots' order.
struct SceneTextures {
    SceneTexture base;
    SceneTexture packed;
    SceneTexture emission;
    SceneTexture normal;
    std::array<SceneTexture, material::kProgramTextures> own{};

    friend bool operator==(const SceneTextures&, const SceneTextures&) = default;
    friend auto operator<=>(const SceneTextures& left, const SceneTextures& right) noexcept {
        if (const auto kFirst = std::tuple{left.base.id, left.packed.id, left.emission.id, left.normal.id} <=>
                                std::tuple{right.base.id, right.packed.id, right.emission.id, right.normal.id};
            kFirst != 0) {
            return kFirst;
        }
        return std::lexicographical_compare_three_way(left.own.begin(),
                                                      left.own.end(),
                                                      right.own.begin(),
                                                      right.own.end(),
                                                      [](const SceneTexture& one, const SceneTexture& other) {
                                                          return one.id <=> other.id;
                                                      });
    }

    /// Calls `each` with every texture there is: what loads a material's
    /// textures, follows them, and holds them on the device goes through it,
    /// so none of the three can miss one.
    template <typename Self, typename Each> void forEach(this Self& self, Each&& each) {
        for (auto* texture : {&self.base, &self.packed, &self.emission, &self.normal}) {
            if (texture->id != 0) {
                each(*texture);
            }
        }
        for (auto& texture : self.own) {
            if (texture.id != 0) {
                each(texture);
            }
        }
    }
};

/// A game's material, by the identity its `material` line gives it.
struct SceneMaterial {
    std::uint64_t id = 0;
    MaterialBlob blob{};
    SceneTextures textures;
    /// Its own program, where the blob cannot say it: the
    /// scene's containers linked with it, its models lit by them. Its blob
    /// then holds its declared states only.
    std::shared_ptr<const material::ProgramMaterial> program;
};

/// A game's post-process material: its identity, where it
/// runs, what a device reads of it, and the texture it samples.
struct ScenePostProcessMaterial {
    std::uint64_t id = 0;
    material::Insertion insertion = material::Insertion::AfterTonemap;
    std::array<float, material::kPostProcessBlobFloats> blob{};
    SceneTexture texture;
};

/// A post process a frame runs: where, what the device reads of
/// its material, its texture, and how much of it, above nought and at
/// most one.
struct ScenePostProcess {
    material::Insertion insertion = material::Insertion::AfterTonemap;
    std::array<float, material::kPostProcessBlobFloats> blob{};
    SceneTexture texture;
    float weight = 1;

    friend bool operator==(const ScenePostProcess&, const ScenePostProcess&) = default;
};

/// A model as the extract stage copies it out of the World: owned values,
/// placed where its entity's `rawframe.physics3d.pose` puts it (the origin,
/// unturned, without one), or where its entity is placed.
struct ModelInstance {
    world::EntityHandle entity;
    /// Which of the game's model components it is, by its place.
    std::uint32_t component = 0;
    /// Its entity's layer, where a mirror leaves one out; else nought.
    std::uint32_t layer = 0;
    Model model;
    std::array<double, 3> position{};
    /// Its entity's `rawframe.model.Casting`; none of a kind there is not.
    std::optional<Casts> casts = Casts::Seen;
    /// Drawn where its entity is placed, not at its pose.
    bool placed = false;
    /// Drawn where a headset's hand is this frame.
    bool tracked = false;
    /// The pose's turn as a unit quaternion, x, y, z, w.
    std::array<float, 4> rotation{0, 0, 0, 1};
    /// A skinned mesh's palette as its entity's animation posed it:
    /// its first matrix among the scene's extracted ones, once a frame showed it,
    /// and how many; none for a model drawn as its mesh was bound.
    std::optional<std::uint32_t> palette;
    std::uint32_t joints = 0;
    /// Its entity's count of jumps (world::Jumps); read of a posed one alone.
    std::uint32_t jumps = 0;
};

/// The light a frame is drawn in, linear Rec. 709 in physical
/// units: the sun's illuminance in lux and the direction toward
/// it, and the sky's luminance in candela per square meter.
struct SceneLights {
    std::array<float, 3> toSun{0, 1, 0};
    std::array<float, 3> sun{0, 0, 0};
    std::array<float, 3> sky{0, 0, 0};
    /// The sun's width: twice the tangent of half the angle its disc
    /// spans, how far its penumbra spreads for each meter between a caster
    /// and what it shades.
    float sunWidth = 0;
    /// The sun's light above the air, in lux, which what lies high up takes as it
    /// arrives there, as `sun` is what arrives on the ground; nought where a game
    /// names the ground's alone.
    std::array<float, 3> sunAbove{0, 0, 0};
    /// The ground's luminance below the horizon: its albedo times
    /// the sun's illuminance on it and the sky's, over π.
    std::array<float, 3> ground{0, 0, 0};
    /// The sky's picture: the texture the game names, a cube whose
    /// light `sky` scales, in place of the sky's and the ground's; nought
    /// for none.
    std::uint64_t environment = 0;
    /// The picture the sky changes to, nought for none, and how far it has
    /// gone, from nought to one.
    std::uint64_t nextEnvironment = 0;
    float nextShare = 0;
    /// A clear sky in place of a picture, which `sky` scales as it does one.
    std::optional<SceneSky> clear;
    /// How deep the haze over the ground is that the sun comes through.
    float haze = 0.1F;
    /// Whether a sky with no picture is drawn as a clear day's, deeper
    /// overhead and paler at the horizon, as an editor's view shows it;
    /// a game's own view draws its light flat.
    bool graded = false;
    /// The share of the sky's and the ground's light the surfaces take and
    /// reflect; and what reaches them besides from straight up and from
    /// straight down, in candela per square meter.
    float skyShare = 1;
    /// How much of its look the sky is drawn with: all of it, but in a
    /// probe's picture the share the surfaces reflect.
    float skyShown = 1;
    std::array<float, 3> above{0, 0, 0};
    std::array<float, 3> below{0, 0, 0};
    /// The share of the sky's light that comes through its clouds, that of the
    /// sun's, which `sun` has lost already, and the clouds' own (`lightUnder`).
    float skyThrough = 1;
    float sunThrough = 1;
    std::array<float, 3> clouds{0, 0, 0};
    /// The sun's disc in the sky: its middle's luminance and its glow's,
    /// nought for none, and the radians the glow falls to 1/e across.
    std::array<float, 3> disc{0, 0, 0};
    std::array<float, 3> halo{0, 0, 0};
    float haloSpread = 0;

    friend bool operator==(const SceneLights&, const SceneLights&) = default;
};

/// The air between the eye and what it sees, made sound: its haze's and
/// its mist's extinction each meter at their height, and one over the
/// meters each thins to 1/e across, nought for one that never thins;
/// where the eye is above that height; how far from the eye it begins; the
/// share of what it scatters that it gives on; and how much of the sun's
/// light goes on ahead (Henyey and Greenstein's g). `enabled` where either
/// layer is.
struct SceneAir {
    bool enabled = false;
    std::array<float, 2> extinction{0, 0};
    std::array<float, 2> thinning{0, 0};
    float above = 0;
    float start = 0;
    std::array<float, 3> albedo{1, 1, 1};
    float glow = 0;

    friend bool operator==(const SceneAir&, const SceneAir&) = default;
};

/// The air a game's `Fog` asks for, seen from `eyeHeight` up the World's
/// Y; none for a game with no fog.
[[nodiscard]] SceneAir airOf(const std::optional<Fog>& asked, double eyeHeight) noexcept;

/// The stars of the sky, made sound: the brightest one's luminance, nought
/// for none; the cells along an edge of the cube they stand on; and how
/// much they flicker, nought to one.
struct SceneStars {
    float luminance = 0;
    std::uint32_t side = 0;
    float twinkle = 0;

    friend bool operator==(const SceneStars&, const SceneStars&) = default;
};

/// The stars a game asks for; none for a game with none.
[[nodiscard]] SceneStars starsOf(const std::optional<Stars>& asked) noexcept;

/// The clouds of the sky, made sound: how much of it their heaps and their
/// streaks cover, nought to one; how far the layer of each is above the eye
/// and where the eye is among them, in heaps, wound back by their drift; the
/// level way the streaks are drawn out; the sun's light as the heaps get it and the
/// streaks, on a face turned to it, in lux; how much of the sky's light the heaps
/// get; and the share of light they give back.
struct SceneClouds {
    bool enabled = false;
    float cover = 0;
    float streaks = 0;
    float above = 0;
    float streaksAbove = 0;
    std::array<double, 2> place{0, 0};
    std::array<float, 2> along{1, 0};
    std::array<float, 3> heapsSun{0, 0, 0};
    float heapsAround = 1;
    /// How many times `heapsSun` a heap's shaded side has, and its lit one.
    std::array<float, 2> heapsSides{0.5F, 1};
    std::array<float, 3> streaksSun{0, 0, 0};
    std::array<float, 3> albedo{1, 1, 1};

    friend bool operator==(const SceneClouds&, const SceneClouds&) = default;
};

/// The clouds a game asks for, seen from `eye` in the World's axes once
/// they went `drift` meters along its X and Z, by a frame's `lights`; none for a
/// game with none.
[[nodiscard]] SceneClouds cloudsOf(const std::optional<Clouds>& asked,
                                   const std::array<double, 3>& eye,
                                   const std::array<double, 2>& drift,
                                   const SceneLights& lights) noexcept;

/// Makes `lights` what is left under `clouds`' heaps, with what those give.
void lightUnder(SceneLights& lights, const SceneClouds& clouds) noexcept;

/// How much of the sun's light above the air, red, green and blue, arrives `height`
/// meters over the sea toward the way `toSun`: less and redder the lower it stands,
/// and none once the Earth is before all of it. The clear air of the Earth with a
/// thin haze, and a way that nothing bends.
[[nodiscard]] std::array<float, 3>
sunArriving(double height, const std::array<float, 3>& toSun, float haze = 0.1F) noexcept;

/// A punctual light as the extract stage copies it out of the World, where
/// its entity's pose puts it: a point's or a spot's.
struct LightInstance {
    world::EntityHandle entity;
    bool spot = false;
    SpotLight light;
    /// Its entity's `rawframe.model.Crossing`.
    bool crosses = false;
    std::array<double, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
};

/// A mirror as the extract stage copies it out of the World: its surface is
/// its entity's model.
struct MirrorInstance {
    world::EntityHandle entity;
    Mirror mirror;
};

/// A reflection probe as the extract stage copies it out of the World,
/// where its entity's pose puts it.
struct ProbeInstance {
    world::EntityHandle entity;
    ReflectionProbe probe;
    /// The light volume its entity has beside it, or alone, where the probe
    /// is none; nought for none.
    std::uint64_t volume = 0;
    /// Its entity's `rawframe.model.Walls`.
    bool closed = false;
    std::array<double, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
};

/// A decal as the extract stage copies it out of the World, where its
/// entity's pose puts it.
struct DecalInstance {
    world::EntityHandle entity;
    Decal decal;
    std::array<double, 3> position{};
    std::array<float, 4> rotation{0, 0, 0, 1};
};

/// A decal as a device reads it: the eye-relative World into its
/// box, which spans -1 to 1 along each axis and is seen along -Z, x to the
/// texture's right and y to its top; its tint in linear light, with how
/// much it covers; its texture; and its normal texture and the roughness
/// it lays, nought for none.
struct SceneDecal {
    Matrix toBox{};
    std::array<float, 4> color{};
    std::uint64_t texture = 0;
    std::uint64_t normal = 0;
    float roughness = 0;

    friend bool operator==(const SceneDecal&, const SceneDecal&) = default;
};

/// A reflection probe as a device reads it: its box's middle relative to the
/// eye, how the box and what it holds are turned (a quaternion's x, y, z, w), its
/// half sides, what it holds, its light's scale, its priority, and what the
/// places of its box see, none for a box that is lit alike all through.
struct SceneProbe {
    std::array<float, 3> position{};
    std::array<float, 4> turn{0, 0, 0, 1};
    std::array<float, 3> half{};
    std::uint64_t environment = 0;
    float intensity = 0;
    std::uint32_t priority = 0;
    std::shared_ptr<const light_volume::Volume> places;
    /// Which probe of its World it is, the same from frame to frame, so that one
    /// whose picture changes shows the last until the new one is there; nought
    /// for one that nothing tells apart.
    std::uint64_t entity = 0;
    /// Its number among the World's closed rooms, whose sides no lamp shines
    /// through but one that crosses; nought for an open one.
    std::uint32_t room = 0;

    friend bool operator==(const SceneProbe&, const SceneProbe&) = default;
};

/// The way each axis of `probe`'s box runs in the World.
[[nodiscard]] std::array<std::array<float, 3>, 3> axesOf(const SceneProbe& probe) noexcept;
/// Where the eye is from the middle of `probe`'s box, along the box's axes.
[[nodiscard]] std::array<float, 3> eyeIn(const SceneProbe& probe) noexcept;
/// How far the eye is from `probe`'s box; nought within it.
[[nodiscard]] float awayFrom(const SceneProbe& probe) noexcept;

/// A punctual light as a device reads it: where it is relative to
/// the eye, its reach, its intensity (linear color times candela), and, for
/// a spot, the way it shines and the cosines of its cone.
struct SceneLight {
    std::array<float, 3> position{};
    float range = 0;
    std::array<float, 3> intensity{};
    bool spot = false;
    /// How large what burns is, a ball's, in meters; nought for a point.
    float radius = 0;
    /// How much of its mirror image is its own, and not a model's that shows
    /// what burns.
    float shine = 1;
    std::array<float, 3> direction{0, 0, -1};
    /// How a point's shadow squares are turned: as its entity is, so that they
    /// keep to what rides with it.
    std::array<float, 4> turn{0, 0, 0, 1};
    /// Nought and minus one for a point: every way is inside.
    float cosInner = -1;
    float cosOuter = -1;
    /// Its first square in the punctual shadows' atlas, and how many: one
    /// for a spot, six for a point; none without shadows.
    std::uint32_t shadowSlot = 0;
    std::uint32_t shadowSlots = 0;
    /// The closed room it stands in (`SceneProbe::room`), which is all it lights;
    /// nought for one that stands in none and lights none. One that crosses lights
    /// what it reaches.
    std::uint32_t room = 0;
    bool crosses = false;

    friend bool operator==(const SceneLight&, const SceneLight&) = default;
};

/// One square of the punctual lights' shadow atlas: a spot's map or
/// one face of a point's cube, seen from the light along `forward` through
/// a perspective `tangent` wide each way (reversed-Z with no far plane,
/// depth one at `near`), placed relative to the eye; where it lies in the
/// atlas, in texels; and its casters, a run of `SceneLightShadows::casters`.
struct ShadowSlot {
    Matrix viewProjection{};
    std::array<float, 3> position{};
    std::array<float, 3> right{};
    std::array<float, 3> up{};
    std::array<float, 3> forward{};
    float tangent = 1;
    float near = 0.05F;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t side = 0;
    std::uint32_t firstCaster = 0;
    std::uint32_t casterCount = 0;
    /// The first of its casters, so many, stand still to the light, and what
    /// they are known by: as long as that is the same, so is what they throw
    /// into a square of this side. Never nought for one of a scene.
    std::uint32_t stillCount = 0;
    std::uint64_t still = 0;

    friend bool operator==(const ShadowSlot&, const ShadowSlot&) = default;
};

/// A punctual light's square of the shadows' atlas as seen from it, not yet
/// placed in the atlas nor given casters: a spot's along its
/// direction, as wide as its cone; a point's `face` along +X, -X, +Y, -Y,
/// +Z, or -Z of its `turn`, a quarter turn wide.
[[nodiscard]] ShadowSlot shadowSlotOf(const SceneLight& light, std::uint32_t face) noexcept;

/// The punctual lights' shadows for a frame: the atlas's side (none
/// without a shadowed light), its squares, and their casters; the lights
/// that asked for shadows and got none for the budget, and casters past
/// the models' limit.
struct SceneLightShadows {
    std::uint32_t side = 0;
    std::vector<ShadowSlot> slots;
    std::vector<SceneDraw> casters;
    std::size_t evicted = 0;
    std::size_t overLimit = 0;

    friend bool operator==(const SceneLightShadows&, const SceneLightShadows&) = default;
};

/// What a cluster says of a reflection probe it names, beside its place: that its
/// room is closed, and that the room holds the whole cluster and no closed one a
/// point takes before it holds any of it.
inline constexpr std::uint32_t kClosedProbe = 1U << 31U;
inline constexpr std::uint32_t kWholeProbe = 1U << 30U;

/// The one clustered structure for the view: screen tiles by
/// exponential depth slices, each cluster naming the lights that reach it.
/// Built by the view stage; a device reads a cluster's lights by where a
/// point is on the screen and how far ahead.
struct SceneClusters {
    std::uint32_t tilesX = 16;
    std::uint32_t tilesY = 9;
    std::uint32_t slices = 24;
    /// The depths the slices divide, exponentially: nearer than `near` is
    /// the first slice, farther than `far` the last.
    float near = 0.1F;
    float far = 500;
    /// Each cluster's first index in `indices`, how many lights follow it,
    /// how many decals follow those, and how many reflection probes
    /// follow those; x fastest, then y from the top, then slices
    /// from the eye.
    std::vector<std::uint32_t> ranges;
    /// Lights by their place in the frame's lights, decals by theirs in
    /// the frame's decals, and probes by theirs in the frame's probes, with
    /// `kClosedProbe` and `kWholeProbe`.
    std::vector<std::uint32_t> indices;

    friend bool operator==(const SceneClusters&, const SceneClusters&) = default;
};

/// One cascade of the sun's shadow map: a light-space box
/// holding the part of the view from the cascade before it to `far`.
struct ShadowCascade {
    /// Eye-relative World space to the cascade's clip space: x and y across
    /// its square, reversed-Z depth, one toward the sun.
    Matrix viewProjection{};
    /// Where along the view it ends, in meters from the eye.
    float far = 0;
    /// The World size of one of its texels, for the normal bias.
    float texel = 0;
    /// Its casters, a run of `SceneShadows::casters`.
    std::uint32_t firstCaster = 0;
    std::uint32_t casterCount = 0;

    friend bool operator==(const ShadowCascade&, const ShadowCascade&) = default;
};

/// The typed ladder of shadow filters: the hardware's two by
/// two blend of four compared texels, its base; a five by five
/// tent-weighted blend from nine of those (Castaño's optimized PCF), the
/// middle class; and contact hardening (PCSS), the top class: the
/// sun's shadows sharp where they meet their casters and wider with the
/// distance from them, as wide as the sun's disc makes them. A point or
/// spot light has no size, so its shadows are filtered by the middle class
/// in the top class.
enum class ShadowFilter : std::uint8_t {
    Hardware,
    Soft,
    ContactHardening
};

/// A box about the eye that something stands in and asks a cascade for its
/// shadow.
struct ShadowAsking {
    std::size_t cascade = 0;
    std::array<float, 3> least{};
    std::array<float, 3> most{};

    friend bool operator==(const ShadowAsking&, const ShadowAsking&) = default;
};

/// The most a place asks beside itself, in a map's texels: nine across the
/// square's corner where shadows harden at contact, and one and a half off its
/// face.
inline constexpr float kTexelsAskedBeside = 15;
/// The cells a side of the grid in which a device keeps what is asked of a
/// cascade (cover_gpu/asked.h).
inline constexpr float kCellsAsked = 32;

/// The sun's shadows as the view stage derives them (the cascaded
/// shadow maps): up to four cascades, nearest first, and the models that
/// cast into each, cascade by cascade, in draw order. None without
/// a sun or shadows.
struct SceneShadows {
    std::size_t count = 0;
    std::array<ShadowCascade, 4> cascades{};
    /// Each cascade's square's side in texels.
    std::uint32_t side = 0;
    /// Where shadows end, in meters from the eye; they fade over the last
    /// cascade's last tenth.
    float distance = 0;
    /// How every shadow map is filtered, the punctual lights' too.
    ShadowFilter filter = ShadowFilter::Soft;
    std::vector<SceneDraw> casters;
    /// Casters left out past the models' limit, once for each cascade.
    std::size_t overLimit = 0;
    /// What asks the map and is not in the view's depth: its glass, its water, and
    /// the lit particles, whose corners ask past the view's edge too.
    std::vector<ShadowAsking> beside;

    friend bool operator==(const SceneShadows&, const SceneShadows&) = default;
};

/// What the queue stage builds: the view, the light, and the draws in the
/// order a device draws them, grouped by mesh; and what was left out.
/// The metering: whether the frame's exposure follows what it
/// sees; its bounds, rates, compensation, and the fractions of its pixels
/// left out, made sound (finite, the maximum above the minimum, the rates
/// not negative, the fractions within nought and one, low below high); the
/// seconds since the frame before, at most a quarter; and whether the
/// exposure goes at once to what it measures, not at the rates: when the
/// metering starts, or the eye cuts away.
struct SceneMetering {
    bool enabled = false;
    AutoExposure settings;
    float elapsed = 0;
    bool snap = false;

    friend bool operator==(const SceneMetering&, const SceneMetering&) = default;
};

/// The grading form, as the display stage applies it to the
/// scene's linear light before the tonemapper: whether it grades; the white
/// balance as one matrix of linear Rec. 709 (rows of three, the camera's
/// temperature and tint taken through the eye's cones); the ASC CDL slope, offset, and
/// power; saturation; contrast about middle grey; and the grading table
/// looked up last, nought for none. A grade with a value not finite
/// or a power not above nought grades nothing.
struct SceneGrading {
    bool enabled = false;
    std::array<float, 9> balance{1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::array<float, 3> slope{1, 1, 1};
    std::array<float, 3> offset{0, 0, 0};
    std::array<float, 3> power{1, 1, 1};
    float saturation = 1;
    float contrast = 1;
    std::uint64_t table = 0;

    friend bool operator==(const SceneGrading&, const SceneGrading&) = default;
};

/// The grading a camera's `Grading` asks for, made sound.
[[nodiscard]] SceneGrading gradingOf(const std::optional<Grading>& asked) noexcept;

/// The screen-space ambient occlusion: whether the view has
/// it, how far around a point it looks, in meters (a hundredth to ten),
/// and how strongly it takes what it finds (up to four).
struct SceneOcclusion {
    bool enabled = false;
    float radius = 0;
    float intensity = 0;

    friend bool operator==(const SceneOcclusion&, const SceneOcclusion&) = default;
};

/// The occlusion a camera's `AmbientOcclusion` asks for, made sound:
/// none for a value not finite, or a radius or an intensity not
/// above nought.
[[nodiscard]] SceneOcclusion occlusionOf(const std::optional<AmbientOcclusion>& asked) noexcept;

/// The screen-space reflections: whether the view has them,
/// and how far a reflection is followed, in meters (a tenth to a hundred).
struct SceneScreenReflections {
    bool enabled = false;
    float distance = 0;

    friend bool operator==(const SceneScreenReflections&, const SceneScreenReflections&) = default;
};

/// The reflections a camera's `ScreenSpaceReflections` asks for, made
/// sound: none for a distance not finite or not above nought.
[[nodiscard]] SceneScreenReflections reflectionsOf(const std::optional<ScreenSpaceReflections>& asked) noexcept;

/// The motion blur: whether the view has it, and for what
/// share of each frame's time its shutter is open (above nought, at most
/// one).
struct SceneMotionBlur {
    bool enabled = false;
    float shutter = 0;

    friend bool operator==(const SceneMotionBlur&, const SceneMotionBlur&) = default;
};

/// The motion blur a camera's `MotionBlur` asks for, made sound:
/// none for a shutter not finite or not above nought.
[[nodiscard]] SceneMotionBlur motionBlurOf(const std::optional<MotionBlur>& asked) noexcept;

/// The depth of field: whether the view has it, the distance
/// in focus in meters (a tenth to ten thousand), and the lens's f-number
/// (a half to 64).
struct SceneDepthOfField {
    bool enabled = false;
    float focus = 0;
    float aperture = 0;

    friend bool operator==(const SceneDepthOfField&, const SceneDepthOfField&) = default;
};

/// The depth of field a camera's `DepthOfField` asks for, made sound:
/// none for a focus or an aperture not finite or not above nought.
[[nodiscard]] SceneDepthOfField depthOfFieldOf(const std::optional<DepthOfField>& asked) noexcept;

/// The contact shadows: whether the view has them, and how
/// far toward the sun a point looks for what shades it, in meters (a
/// hundredth to ten).
struct SceneContactShadows {
    bool enabled = false;
    float length = 0;

    friend bool operator==(const SceneContactShadows&, const SceneContactShadows&) = default;
};

/// The contact shadows a camera's `ContactShadows` asks for, made sound:
/// none for a length not finite or not above nought.
[[nodiscard]] SceneContactShadows contactShadowsOf(const std::optional<ContactShadows>& asked) noexcept;

/// The temporal inputs. Whether the frame is antialiased
/// over time; its subpixel jitter, a pixel's fraction across and down in
/// [-0.5, 0.5), which the GPU half applies to the projection at its size;
/// the frame before's view and projection, unjittered, taking this frame's
/// eye-relative places; and whether that frame's picture may be reused: not
/// on the first frame, nor across a cut.
struct SceneTemporal {
    bool enabled = false;
    std::array<float, 2> jitter{0, 0};
    Matrix previousViewProjection{};
    bool history = false;

    friend bool operator==(const SceneTemporal&, const SceneTemporal&) = default;
};

/// The subpixel jitter of a frame counted from nought: Halton (2, 3) over
/// eight frames, centered on the pixel.
[[nodiscard]] std::array<float, 2> temporalJitter(std::uint64_t frame) noexcept;

/// A piece of what an editor draws over the frame's finished picture, as
/// its gizmo is: a line from its first point to its second, `width`
/// pixels wide and smoothed at its sides; or, `width` nought, a triangle
/// of all three, its edges smoothed by multisampling. Its points are
/// eye-relative meters along the World's axes, its color linear with its
/// alpha. Where the scene's depth is nearer, it is drawn at
/// `kOverlayBehind` of its alpha.
struct OverlayPiece {
    std::array<std::array<float, 3>, 3> points{};
    std::array<float, 4> color{1, 1, 1, 1};
    float width = 0;

    friend bool operator==(const OverlayPiece&, const OverlayPiece&) = default;
};

/// The pieces of the overlay one frame draws at most (a limit point).
inline constexpr std::size_t kMostOverlayPieces = 2048;
/// The share of its alpha a piece keeps where the scene is in front: all
/// of it, so a gizmo is seen and grabbed whole whatever stands before it,
/// as the large editors draw theirs.
inline constexpr float kOverlayBehind = 1.0F;

/// A terrain a model shows, for what reads the ground by place instead of
/// drawing it (what grows on it, what its hills shade): sample (column, row)
/// is at `position` plus (column * cell, its height, row * cell) in the
/// World, and texel (column, row) of its textures, which `Scene::texture`
/// gives by these identities. `height` is one level of 32-bit floats, in
/// meters, to be read exactly; `weights` hold four layers each, filtered
/// (terrain::Pictures), nought past the last; `holes` tells its cells that are
/// holes, nought for a terrain without one. `ground` is what they were made of: its layers' names, in the textures'
/// order, and its samples for the CPU (`terrain::heightAt`).
/// `casts` is whether its hills shade; one drawn nowhere is here to shade alone,
/// its `weights` nought, so nothing grows on it.
struct SceneGround {
    world::EntityHandle entity;
    std::array<double, 3> position{0, 0, 0};
    std::uint32_t columns = 0;
    std::uint32_t rows = 0;
    float cell = 1;
    std::uint64_t height = 0;
    std::array<std::uint64_t, 4> weights{};
    std::uint64_t holes = 0;
    bool casts = true;
    std::shared_ptr<const terrain::Ground> ground;

    friend bool operator==(const SceneGround&, const SceneGround&) = default;
};
struct SceneFrame;

/// A flat surface the view shows the scene in: a place relative to the eye
/// is before it where its product with `normal` and `offset` add to more
/// than nought. `frame` is the scene as it is seen in it, from as far behind
/// the surface as the eye is before it, right and left exchanged, nothing
/// behind the surface drawn; it is the scene's own until the next is queued.
struct SceneMirror {
    std::array<float, 3> normal{0, 1, 0};
    float offset = 0;
    /// The mirror's picture's sides over the view's, above nought to one.
    float resolution = 1;
    /// The part of the picture the surface shows, and what its bent ways
    /// reach beside it: left, bottom, right, and top, each side from minus
    /// one to one. Only what is in it is among `frame`'s draws.
    std::array<float, 4> window{-1, -1, 1, 1};
    /// How far off its plane its material moves the surface, in meters.
    float waves = 0;
    /// Whether one sees through the surface. Its picture then has no sky, and
    /// what lies farther than `reach` meters past the surface fades out of it
    /// into the dark, nought for no end: where nothing stands then, it shows the
    /// sky.
    bool pane = false;
    float reach = 0;
    /// How much of what it mirrors the surface shows, one but while a mirror
    /// comes or goes in view.
    float share = 1;
    /// Its sun's shadows are its own where it has any, and the view's
    /// otherwise.
    const SceneFrame* frame = nullptr;

    friend bool operator==(const SceneMirror&, const SceneMirror&) = default;
};

/// The most mirrors a frame asks the device about.
inline constexpr std::size_t kMostMirrorsAsked = 8;

/// A mirror in the view's frame of which the scene wants to know whether the
/// view sees it, or soon may: the plane of its surface, as `SceneMirror` gives
/// one; the middle of that surface, relative to the eye, and half its two sides;
/// how far off its plane its material moves it, in meters; and whether it
/// rests, so that this frame has no picture of what it shows.
struct MirrorAsked {
    std::array<float, 3> normal{0, 1, 0};
    float offset = 0;
    std::array<float, 3> middle{};
    std::array<float, 3> across{};
    std::array<float, 3> along{};
    float waves = 0;
    bool rests = false;

    friend bool operator==(const MirrorAsked&, const MirrorAsked&) = default;
};

/// A cover a frame shows on every ground it has the layers of
/// (`SceneFrame::grounds`): its document, the lines it keeps clear of, the
/// share of its clumps shown, and each of its materials' places among the
/// frame's, those the game has not left out.
struct SceneCover {
    std::shared_ptr<const cover::Cover> cover;
    std::vector<cover::Cleared> clears;
    float density = 1;
    std::map<std::uint64_t, std::uint32_t> materials;

    friend bool operator==(const SceneCover&, const SceneCover&) = default;
};

/// A stand a frame shows: its plants from where it is, and each of its
/// materials' places among the frame's, those the game has not left out.
struct SceneStand {
    std::shared_ptr<const stand::Packed> stand;
    std::array<double, 3> position{};
    std::map<std::uint64_t, std::uint32_t> materials;

    friend bool operator==(const SceneStand&, const SceneStand&) = default;
};

/// Why a frame names a mesh: a model of the World would draw it, a view to
/// come (`rawframe.model.Coming`) would, or the frame's own does.
enum class NamedFor : std::uint8_t {
    World,
    Coming,
    View
};

/// A mesh and a material that a model or a plant of the World would draw, seen
/// in this frame or not, each pair once or a few times: what a device should hold
/// before a view turns to it. One that is `Casts::Hidden`, or has a scale or an
/// alpha of nought, is named too, with a size of nought unless a view to come
/// would show it.
struct SceneNamed {
    std::uint64_t mesh = 0;
    /// Its place among the frame's materials.
    std::uint32_t material = 0;
    /// The first of its reasons, the frame's own view before all.
    NamedFor why = NamedFor::World;
    /// The largest it is from that eye: its radius over its distance.
    float size = 0;
    friend bool operator==(const SceneNamed&, const SceneNamed&) = default;
};

/// The ways a frame's skyline is told at.
inline constexpr std::size_t kSkylineWays = 64;
/// How high the edge is where nothing stands: under every way there is.
inline constexpr float kNothingStands = -1000;

struct SceneFrame {
    /// World axes to the eye's, and the eye's to clip space (reversed-Z,
    /// infinite far).
    Matrix view{};
    Matrix projection{};
    /// Half a line of the picture a meter ahead, by which a thing drawn in
    /// fewer triangles may be off for each meter.
    float halfLine = 0;
    /// Where the eye looks, in the World's axes: what a cascade is chosen
    /// by.
    std::array<float, 3> forward{0, 0, -1};
    /// The eye's place in the World's axes, which the models are placed
    /// relative to; and the presented World's time in seconds, now and the
    /// frame before, the same for the first (`Scene::shownAt`).
    std::array<double, 3> eye{0, 0, 0};
    std::array<double, 2> time{0, 0};
    /// The seconds since the view's frame before, at most a quarter, whether the
    /// World's time stands or not; nought where the camera tells none.
    float elapsed = 0;
    /// Whether the frame before is of another place, or there is none: nothing kept
    /// from it holds for this one.
    bool cut = false;
    /// The World's wind, now and the frame before, the same for the first
    /// (`Scene::blow`).
    std::array<SceneWind, 2> wind{};
    /// The air the wind's sources move, now and the frame before, as `airAt`
    /// reads it; and how much of it found no room (`packedAir`).
    std::array<std::vector<AirRow>, 2> moved{};
    std::size_t movedLeftOut = 0;
    SceneShadows shadows;
    SceneAir air;
    SceneStars stars;
    SceneClouds clouds;
    SceneTemporal temporal;
    /// Whether it is one of a headset's two eyes (`Scene::queueEye`).
    bool headset = false;
    SceneLightShadows lightShadows;
    SceneMetering metering;
    SceneGrading grading;
    SceneOcclusion occlusion;
    SceneBloom bloom;
    SceneLocalExposure localExposure;
    SceneScreenReflections reflections;
    SceneMotionBlur motionBlur;
    SceneDepthOfField depthOfField;
    SceneContactShadows contactShadows;
    Tonemapper tonemapper = Tonemapper::Natural;
    /// Whether the tonemapped picture is antialiased by FXAA: never
    /// with the temporal inputs, which are then off.
    bool fxaa = false;
    /// The camera's view mode.
    view::ViewMode mode = view::ViewMode::Lit;
    /// The samples a pixel of the models' passes takes: one, or more where
    /// multisampling antialiases the frame, never with the temporal
    /// inputs or FXAA.
    std::uint32_t samples = 1;
    /// Whether the picture is dithered by under one step of its eight-bit
    /// encoding: on unless a test compares
    /// pixels exactly.
    bool dither = true;
    /// The punctual lights that reach the view, and the clusters they are
    /// culled into.
    std::vector<SceneLight> lights3d;
    SceneClusters clusters;
    std::size_t lightsCulled = 0;
    std::size_t lightsOverLimit = 0;
    /// Lights a full cluster could not name, counted once each time.
    std::size_t clusterOverflow = 0;
    /// The reflection probes that reach the view, the nearest to the
    /// eye kept up to the limit, then ordered as a point takes them: the
    /// highest priority first, then the smaller box; and those past
    /// the limit.
    std::vector<SceneProbe> probes;
    std::size_t probesOverLimit = 0;
    /// The environments of the rooms that a view to come would show and this
    /// one does not, each once, the first view's nearest first.
    std::vector<std::uint64_t> comingRooms;
    /// The entities that show a light volume the game has not, and those whose
    /// volume no cook has worked out.
    std::size_t unknownVolumes = 0;
    std::size_t uncookedVolumes = 0;
    /// The rooms lit as without their volume, past the places a frame lights.
    std::size_t volumesOverLimit = 0;
    /// The edge of what stands about the eye against the sky, land, stands and
    /// models: how high over the eye it rises, over how far off it is, at
    /// `kSkylineWays` ways evenly round from +Z toward +X; a terrain hides all
    /// that lies under the horizon. Empty without a room near that has a
    /// picture, past whose windows alone it is seen.
    std::vector<float> skyline;
    /// The decals that reach the view, in their entities' order, at most
    /// the limit; those out of view or not sound, and those past the limit.
    std::vector<SceneDecal> decals;
    std::size_t decalsCulled = 0;
    std::size_t decalsOverLimit = 0;
    /// The camera's post processes to run, in its order; and those
    /// left out: a material the game has not, a weight not finite, or past
    /// the limit. Material nought, or a weight of nought or less, runs
    /// nothing and is not counted.
    std::vector<ScenePostProcess> postProcesses;
    std::size_t postProcessesLeftOut = 0;
    /// The particle emitters, trails, and beams that reach the view, and
    /// what they spawn and leave out, a material named
    /// by its place among the frame's materials.
    rawframe::particles::Frame particles;
    /// EV100.
    float exposure = 15;
    SceneLights lights;
    /// The opaque draws, grouped by their material's texture, then by mesh;
    /// then the last `translucent` of them the translucent ones,
    /// farthest first.
    std::vector<SceneDraw> draws;
    /// What the World's models draw, by mesh, those out of view too.
    std::vector<SceneNamed> named;
    std::size_t translucent = 0;
    std::size_t drawn = 0;
    /// Of those drawn, those where their entity is placed, and
    /// those where a headset's hand is this frame.
    std::size_t placed = 0;
    std::size_t tracked = 0;
    /// Outside the view.
    std::size_t culled = 0;
    /// Terrain's chunks among what is drawn, and those out of view.
    std::size_t chunks = 0;
    std::size_t chunksCulled = 0;
    /// Every terrain shown, in view or not, by mesh and then entity; and
    /// those not listed for being turned or scaled, whose samples lie on no
    /// grid of the World's.
    std::vector<SceneGround> grounds;
    std::size_t groundsAskew = 0;
    /// The covers shown, by their documents' identities, at most the limit;
    /// the entities that show one the game has not, the covers past the
    /// limit, and the pieces of splines past theirs, which nothing keeps
    /// clear of.
    std::vector<SceneCover> covers;
    std::size_t unknownCovers = 0;
    std::size_t coversOverLimit = 0;
    std::size_t clearedOverLimit = 0;
    /// The stands shown, at most the limit; the entities that show one the
    /// game has not, and those past the limit.
    std::vector<SceneStand> stands;
    std::size_t unknownStands = 0;
    std::size_t standsOverLimit = 0;
    /// The surface that mirrors the scene this frame, if any is in view;
    /// how many more are, which mirror nothing; and those whose model is
    /// not flat.
    std::optional<SceneMirror> mirror;
    std::size_t mirrorsLeftOut = 0;
    /// The mirrors in the view's frame whose being seen is asked, and where
    /// whoever draws the frame puts the answer, a bit for each of them in their
    /// order, once the device knows it: some frames later, or never.
    std::vector<MirrorAsked> mirrorsAsked;
    std::shared_ptr<std::optional<std::uint32_t>> mirrorsSeen;
    std::size_t mirrorsBent = 0;
    /// Drawing nothing: mesh nought, alpha nought, or a scale of nought,
    /// `Casts::Hidden`, or only casting shadows.
    std::size_t hidden = 0;
    /// A value not finite, or a kind of casting there is not; and the first
    /// entity of the latter, with its mesh.
    std::size_t malformed = 0;
    std::optional<std::pair<world::EntityHandle, std::uint64_t>> unknownCasting;
    /// A mesh neither the engine's nor the game's.
    std::size_t unknownMeshes = 0;
    /// A material the game has not, drawn with none.
    std::size_t unknownMaterials = 0;
    /// Every material's blob, a draw naming its place: the
    /// first none's, then the game's in the order they were given.
    std::vector<MaterialBlob> materials;
    /// Every material's texture, at its blob's place.
    std::vector<SceneTextures> textures;
    /// Every material's own program, at its blob's place: none for
    /// one the blob says, and for every place past the list's end.
    std::vector<std::shared_ptr<const material::ProgramMaterial>> programs;
    /// Every material's identity in the game, at its blob's place, to name one
    /// by: nought for none, and for every place past the list's end.
    std::vector<std::uint64_t> materialIds;
    std::size_t overLimit = 0;
    /// The posed skinned meshes' joint matrices, from their meshes' bind
    /// space to their models', the draws naming theirs; skinned
    /// models drawn posed; and those drawn as bound for want of room.
    std::vector<Matrix> palette;
    std::size_t skinned = 0;
    std::size_t paletteOverLimit = 0;
    /// What is drawn over the finished picture, in its order, each piece
    /// over those before: the preview's gizmo.
    std::vector<OverlayPiece> overlay;
    /// Whether the ground's grid an editor shows is drawn over the
    /// finished picture, under the overlay: the plane where Y is nought,
    /// out to the horizon, hidden by what the scene has nearer.
    bool ground = false;

    friend bool operator==(const SceneFrame&, const SceneFrame&) = default;
};

/// `frame` without its reflection probes, in its list or its clusters.
void withoutProbes(SceneFrame& frame) noexcept;

/// The frame as a reflection probe's picture holds it: no probe's old
/// picture in it, its rooms lit by their volumes alone, no mirror, whose
/// frame is the scene's until it queues the next, no particles, which have
/// moved on by the time it is seen, nothing that needs the frames before,
/// the sky at the share the surfaces reflect of it, and no sun's disc or
/// glow, whose reflection is each surface's highlight.
void asReflected(SceneFrame& frame) noexcept;

/// The views to come a frame goes by.
inline constexpr std::size_t kMostComings = 4;

/// The limit points for the scene: the models one frame queues
/// (the `recorded_commands_per_frame`, one draw each). Models past
/// it are left out, from the last in draw order, counted as over the limit.
struct SceneLimits {
    std::size_t maximumModels = 16384;
    /// The maximum clustered lights per view and per-cluster cap for
    /// lights.
    std::size_t maximumLights = 256;
    std::size_t maximumLightsPerCluster = 64;
    /// The decals a view draws, and a cluster holds.
    std::size_t maximumDecals = 64;
    std::size_t maximumDecalsPerCluster = 16;
    /// The maximum shadow-casting punctual lights per view: more than its
    /// usual atlas holds of points, 42 of six faces, so that it is the atlas
    /// that says how many cast.
    std::size_t maximumShadowedLights = 64;
    /// The reflection probes a view resolves at once, and a cluster holds:
    /// all of them, since the first it left out would be the largest, the
    /// room the others stand in.
    std::size_t maximumProbes = 32;
    std::size_t maximumProbesPerCluster = 32;
    /// The places of light volumes lit in a frame: those of the rooms nearest
    /// the eye, whole rooms alone.
    std::size_t maximumVolumePlaces = 32768;
    /// The post processes a view runs.
    std::size_t maximumPostProcesses = 8;
    /// The covers a view grows, each document once; and the straight pieces
    /// of splines they keep clear of, the nearest to the eye.
    std::size_t maximumCovers = 8;
    std::size_t maximumClearedPieces = 1024;
    /// The stands a view shows, an entity each.
    std::size_t maximumStands = 8;
    /// The particle, trail, and beam limit points.
    rawframe::particles::Limits particles;
    /// The joint matrices one frame's skinned models are drawn with.
    std::size_t maximumPalette = 16384;
};

/// The one typed atlas for the punctual lights' shadows, a
/// profile's values: its side, and its squares' sides, the largest for a
/// light covering much of the view and halving as it covers less, never
/// below the smallest. A side of nought gives no punctual shadows.
struct LightShadowSettings {
    std::uint32_t side = 2048;
    std::uint32_t largest = 512;
    std::uint32_t smallest = 128;
};

/// The typed cascade configuration, a profile's values: how many
/// cascades, how far shadows reach, how far the first cascade does, nought
/// for splits that blend a logarithmic
/// scheme (one) with a uniform one (nought), and each cascade's side in
/// texels. Cascades of nought draw no shadows.
struct ShadowSettings {
    std::uint32_t cascades = 4;
    float distance = 100;
    float first = 0;
    float logarithmicBlend = 0.8F;
    std::uint32_t side = 1024;
    /// For the sun's cascades and the punctual lights' atlas alike.
    ShadowFilter filter = ShadowFilter::Soft;
};

/// `settings` with the reach a game's `SunShadows` asks for, made sound:
/// unchanged for a distance not finite or not above nought.
[[nodiscard]] ShadowSettings shadowsOf(const std::optional<SunShadows>& asked, const ShadowSettings& settings) noexcept;

/// The closed set of anti-aliasing methods: none, the first-party
/// temporal one, the default, FXAA, the cheap one, run on the
/// display-referred picture after the tonemapper, and multisampling,
/// the forward path's own, the models' passes taking several samples a
/// pixel.
enum class AntiAliasing : std::uint8_t {
    Off,
    Taa,
    Fxaa,
    Msaa
};

/// The samples a pixel multisampling may take: two or four, four unless a profile says otherwise.
inline constexpr std::uint32_t kDefaultMultisamples = 4;

/// An eye moving farther than this in a frame cuts, as one of another count of
/// jumps does (`SceneCamera::jumps`): the picture before is not reused.
inline constexpr double kCutDistance = 10;

/// A cover the game's description names, by its identity.
struct SceneCoverDocument {
    std::uint64_t id = 0;
    std::shared_ptr<const cover::Cover> cover;
};

/// A light volume the game's description names, by its identity; without its
/// places where the game is not cooked, since a cook works them out.
struct SceneVolumeDocument {
    std::uint64_t id = 0;
    std::shared_ptr<const light_volume::Volume> volume;
};

/// A stand the game's description names, by its identity.
struct SceneStandDocument {
    std::uint64_t id = 0;
    std::shared_ptr<const stand::Packed> stand;
};

struct SceneSettings {
    /// The game's components of `rawframe.model.Model`'s type, in its order:
    /// an entity may show one of each.
    std::vector<schema::ComponentTypeId> models;
    /// The game's components of `rawframe.model.Placed`'s type: an
    /// entity's models are drawn where the first placed one says.
    std::vector<schema::ComponentTypeId> placements;
    /// Those of `rawframe.model.Turned`'s type: an entity's models are drawn
    /// moved and turned as the first it has says, wherever they are drawn.
    std::vector<schema::ComponentTypeId> turnings;
    /// The game's components of `rawframe.model.Casting`'s type: an entity's
    /// models cast as the first it has says.
    std::vector<schema::ComponentTypeId> castings;
    /// Those of `rawframe.model.Walls`'s type, for a probe's entity, and of
    /// `rawframe.model.Crossing`'s, for a lamp's.
    std::vector<schema::ComponentTypeId> walls;
    std::vector<schema::ComponentTypeId> crossings;
    /// The game's components of `rawframe.model.Tracked`'s type: an
    /// entity's models are drawn where the first one's hand is, where it
    /// is this frame, before any placement.
    std::vector<schema::ComponentTypeId> tracking;
    /// The game's sun, sky, and fog components, what the sky gives,
    /// changes to, the sun's disc and its shadows' reach, if it declares
    /// them.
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
    /// The game's wind component, if it declares one.
    std::optional<schema::ComponentTypeId> wind;
    std::optional<schema::ComponentTypeId> mirror;
    /// Whether a mirror that nothing of the view has seen for some frames is
    /// not drawn until it is about to be seen. The answers come when the device
    /// has them, so a picture that has to be the same in every run goes
    /// without.
    bool mirrorsRest = false;
    /// The game's point and spot light components.
    std::vector<schema::ComponentTypeId> windSources;
    std::vector<schema::ComponentTypeId> points;
    std::vector<schema::ComponentTypeId> spots;
    /// The game's reflection probe components.
    std::vector<schema::ComponentTypeId> probes;
    /// The views to come.
    std::vector<schema::ComponentTypeId> comings;
    /// The game's decal components.
    std::vector<schema::ComponentTypeId> decals;
    /// The game's particle emitter components.
    std::vector<schema::ComponentTypeId> emitters;
    /// The game's trail and beam components.
    std::vector<schema::ComponentTypeId> trails;
    std::vector<schema::ComponentTypeId> beams;
    /// The game's visual effect components, and the documents they play, by
    /// the identities its `vfx` lines give them.
    std::vector<schema::ComponentTypeId> effects;
    particles::Documents documents;
    /// The game's cover components, and its covers; the components that make
    /// an entity a spline, by their names, and those of a spline's points,
    /// which a cover keeps clear of.
    std::vector<schema::ComponentTypeId> covers;
    std::vector<SceneCoverDocument> coverDocuments;
    std::vector<std::pair<std::string, schema::ComponentTypeId>> splines;
    std::vector<schema::ComponentTypeId> splinePoints;
    /// The game's stand components, and its stands.
    std::vector<schema::ComponentTypeId> stands;
    std::vector<SceneStandDocument> standDocuments;
    std::vector<schema::ComponentTypeId> volumes;
    std::vector<SceneVolumeDocument> volumeDocuments;
    /// The game's meshes, by their identities.
    std::vector<SceneMesh> meshes;
    /// The game's materials, by their identities.
    std::vector<SceneMaterial> materials;
    /// The game's post-process materials, by their identities.
    std::vector<ScenePostProcessMaterial> postProcesses;
    SceneLimits limits;
    ShadowSettings shadows;
    LightShadowSettings lightShadows;
    AntiAliasing antiAliasing = AntiAliasing::Taa;
    /// With multisampling, the samples a pixel takes: two or four.
    std::uint32_t multisamples = kDefaultMultisamples;
    /// Who may do a part of the choosing beside the rest of it: the frames are
    /// the same without.
    execution::Helpers helpers;
};

/// A line a scene draws over the World: from one point to another,
/// in World meters, its linear color and alpha, and its width: meters, or,
/// `ofView`, a share of the view's height wherever it is, as a gizmo
/// keeps its size on the screen. Hidden behind what is nearer, as beams
/// are, unless drawn `over` everything. Drawn as a ribbon, unlit, with the
/// scene's beams, on one of the two materials after the frame's own
/// (`SceneFrame::materials`), the hidden's then the over's, which the
/// device half makes.
struct SceneLine {
    std::array<double, 3> from{};
    std::array<double, 3> to{};
    std::array<float, 4> color{1, 1, 1, 1};
    float width = 0.02F;
    bool ofView = false;
    bool over = false;
};

/// The lines a scene draws at most (a limit point): enough for an
/// editor's overlays to outline a level's bodies.
inline constexpr std::size_t kMostSceneLines = 1024;

/// Whether lamps with a size have soft shadows in `frame`: over the frames before
/// it, whose noise they take to be one. Not for a headset's eye, since each would
/// have a noise of its own, and what differs between the two is seen to shimmer.
[[nodiscard]] inline bool shadesSoftly(const SceneFrame& frame) noexcept {
    return frame.temporal.enabled && !frame.headset;
}

class Scene;

/// The eyes of one headset as their scenes are queued for a frame, one after
/// another: every eye's camera, for the first of them, and the first's scene,
/// for each after it.
struct HeadsEyes {
    std::span<const SceneCamera> cameras;
    const Scene* first = nullptr;
};

class Scene {
public:
    [[nodiscard]] static result::Result<std::unique_ptr<Scene>> create(const schema::SchemaRegistry& registry,
                                                                       SceneSettings settings);

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    ~Scene();

    /// The extract stage, in `presentation_extract`: every model of the
    /// World, copied with its pose, and the sun and sky, if one is set; read
    /// only (the World is not const because its queries cache what they
    /// matched). Nothing of it is kept. A skinned model whose entity
    /// `poses` played is posed as it left it, once a frame shows it or a shadow
    /// of it; one it did not is drawn as its mesh was bound. `poses` is asked as
    /// frames are queued, until the next extract, so it is a copy that no step
    /// of the World touches (`world_animation::Figures`).
    /// A model whose `rawframe.model.Tracked` names a hand in `hands` is
    /// drawn there, moved as it says.
    void extract(world::World& world,
                 const world_animation::ShownPoses* poses = nullptr,
                 const HandsInWorld* hands = nullptr);

    /// The layers whose models are left out from the next extract on, as
    /// an editor's preview hides them: a model whose entity's
    /// `rawframe.world.layer` is one of them. None leaves nothing out.
    void hideLayers(const std::vector<std::uint32_t>& layers);
    /// How many models were left out so, summed over the extracts.
    [[nodiscard]] std::uint64_t modelsHidden() const noexcept;
    /// The entity an editor's drag holds, from the next extract on: its
    /// models drawn where `held` has it until the World puts its pose
    /// there or anywhere else, after which that hold (by its serial) is
    /// left alone. So a drag let go shows no step back while its scene's
    /// edit reaches the World, and whatever moves it next, an undo or
    /// another edit, is drawn. A pose of no turn (all noughts) stands as
    /// one turned not at all. None draws every entity where the World has
    /// it.
    void hold(const std::optional<view::HeldPose>& held) noexcept;

    /// The presented World's time on its simulation timeline, in seconds,
    /// which the frames queued from now show: what a
    /// material that moves its vertices reads. Nought until told, and for
    /// a time not finite. The particles go on by it, unless it `stands`, as
    /// an edited World's does: then, and until told, by the camera's
    /// `elapsed`.
    void shownAt(double seconds, bool stands = false) noexcept;

    /// The wind the World names, as extracted; none where it names none.
    [[nodiscard]] const std::optional<Wind>& extractedWind() const noexcept;
    /// The wind the frames queued from now are drawn in. Who shows a World
    /// in several scenes gives each the same one: how far the gusts were
    /// carried is summed once (`windAfter`).
    void blow(const SceneWind& wind);
    /// What moves the air besides, as extracted.
    [[nodiscard]] std::span<const PlacedSource> extractedSources() const noexcept;
    /// The clouds the World names, as extracted; none where it names none.
    [[nodiscard]] const std::optional<Clouds>& extractedClouds() const noexcept;
    /// How far the clouds of the frames queued from now were carried, in
    /// meters: summed once for all the scenes that show a World, as the wind's
    /// gusts are (`CarriedClouds`).
    void carryClouds(const std::array<double, 2>& drift) noexcept;

    /// The view and queue stages, in `present`: the extracted models seen
    /// through `camera` and culled to its view, those in view in the order
    /// of their meshes, then of their entities, then of their components.
    const SceneFrame& queue(const SceneCamera& camera);
    /// As `queue`, for one eye of a headset. What an effect does and how its
    /// particles hide the light does not depend on the eye: the scene of the
    /// first plays them for all, from the cameras' `head`, whatever any eye
    /// sees, and each takes the same ones, in the same order, from its own
    /// place. The scenes are made of the same settings and show the same
    /// World.
    const SceneFrame& queueEye(const SceneCamera& camera, const HeadsEyes& eyes);
    /// The frame queued last was never drawn, as when the device was busy: what
    /// the next has of the frame before is from the one drawn before it.
    void undrawn() noexcept;
    /// More than that was never drawn: the next frame is as one after a cut.
    void beginAnew() noexcept;
    /// So it is after nobody saw it for long, its particles by Particles::rested.
    void rested() noexcept;

    /// The lines each frame from the next draws, in place of those
    /// before, at most `kMostSceneLines`.
    void show(std::span<const SceneLine> lines);

    /// The gizmo each frame from the next draws over its picture, in place
    /// of the one before: `mark`'s tool's parts where it is, turned as it
    /// is, a share of the view's height (`view::gizmoScale`), `lit` drawn
    /// as the part under the pointer; none for none.
    void showGizmo(const std::optional<view::GizmoMark>& mark, view::GizmoPart lit = view::GizmoPart::None);

    /// Whether each frame from the next draws the ground's grid an editor
    /// shows (`SceneFrame::ground`).
    void showGround(bool shown) noexcept;

    /// Whether each frame from the next draws a sky with no picture
    /// graded, as an editor's view does.
    void gradeSky(bool graded) noexcept;

    /// The game's materials and post-process materials, read again, in
    /// place of those it was made with, as each frame from the next draws
    /// them.
    void replaceMaterials(std::vector<SceneMaterial> materials, std::vector<ScenePostProcessMaterial> postProcesses);

    /// The World's models that name a mesh.
    [[nodiscard]] std::span<const ModelInstance> extracted() const noexcept;
    [[nodiscard]] std::span<const Matrix> extractedPalette() const noexcept;
    [[nodiscard]] std::span<const LightInstance> extractedLights() const noexcept;
    [[nodiscard]] std::span<const ProbeInstance> extractedProbes() const noexcept;
    [[nodiscard]] std::span<const DecalInstance> extractedDecals() const noexcept;
    [[nodiscard]] std::span<const particles::EmitterInstance> extractedEmitters() const noexcept;
    [[nodiscard]] std::span<const particles::TrailInstance> extractedTrails() const noexcept;
    [[nodiscard]] std::span<const particles::BeamInstance> extractedBeams() const noexcept;

    /// The mesh a Model names by `id`: the game's or the engine's; none for
    /// another, and for one let go of.
    [[nodiscard]] std::shared_ptr<const mesh::Mesh> mesh(std::uint64_t id) const;
    /// Whether it was let go of and may be read again: not one that could not be.
    [[nodiscard]] bool lacks(std::uint64_t id) const;
    /// How much there is of it, let go of or not; none for another.
    [[nodiscard]] std::optional<mesh::Extent> extent(std::uint64_t id) const;
    /// Of all of them.
    [[nodiscard]] std::vector<mesh::Extent> extents() const;
    /// Lets mesh `id` go from every scene that shares it, where it can be read
    /// again.
    void letGo(std::uint64_t id) noexcept;
    /// Gives it back to them; none where it could not be read, which is then no
    /// mesh of theirs any more.
    void giveBack(std::uint64_t id, std::shared_ptr<const mesh::Mesh> mesh) noexcept;
    /// A texture a SceneGround names by `id`; none for another.
    [[nodiscard]] std::shared_ptr<const texture::Texture> texture(std::uint64_t id) const;

    struct State;

private:
    explicit Scene(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace rawframe::render_scene
