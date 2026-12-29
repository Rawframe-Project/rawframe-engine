#pragma once

// Surface materials: graph documents of kind
// `surface` on the grammar, one of them a `rawframe/surface@1`
// node, the domain's output, whose inputs are the Surface contract's core
// parameters. An input left unconnected holds a literal, and one at its
// default is left out:
//
//   {
//     "formatVersion": 1,
//     "kind": "surface",
//     "interface": {},
//     "graph": {
//       "2f00000000000002": {
//         "type": "rawframe/surface@1",
//         "params": {},
//         "inputs": {
//           "base_color": [0.8, 0.1, 0.1],
//           "specular_roughness": 0.5
//         }
//       }
//     },
//     "states": {
//       "blend": "masked",
//       "alpha_cutoff": 0.25
//     }
//   }
//
// (arrays shown on one line here). The core parameters and their defaults
// (OpenPBR's): `base_color` [0.8, 0.8, 0.8], `base_metalness` 0,
// `specular_weight` 1, `specular_color` [1, 1, 1], `specular_roughness`
// 0.3, `specular_ior` 1.5, `emission_color` [1, 1, 1], `emission_luminance`
// 0 (nits), `geometry_opacity` 1, `ambient_occlusion` 1. Colors are linear
// Rec.709, each channel from nought to one, as are the weights, the
// metalness, the roughness, the opacity, and the occlusion; the index of
// refraction is from one to three; luminance is nought or more.
// `geometry_normal`, a stream or a map, has no literal: it is connected or
// left out for the mesh's normal. The coat's feature group
// (`KHR_materials_clearcoat`): `coat_weight` and `coat_roughness`,
// each from nought to one, nought by default, and `coat_normal`, connected
// or left out for the mesh's normal. The anisotropy's
// (`KHR_materials_anisotropy`): `specular_roughness_anisotropy`,
// from nought to one, and `specular_anisotropy_rotation`, radians from the
// mesh's tangent toward its bitangent, each nought by default. A material
// whose coat or anisotropy is given is a program material.
//
// The optional `states` (the declared material states, in this
// order, each left out at its default): `shading` `lit` or `unlit`;
// `blend` `opaque`, `masked`, or `translucent`; `alpha_cutoff` (0.5,
// masked only); `double_sided` (false); `thickness` `given`, by
// `geometry_thickness`, or `behind`, a transmitting material's alone: the
// way through it to what lies behind it, as through water to its bed.
//
// The standard node library's first two nodes feed it a texture:
//
//   "1f00000000000001": {
//     "type": "rawframe/sample_texture_2d@1",
//     "params": {
//       "filter": "nearest",
//       "texture": "a44ecb4a39ac5cc8"
//     },
//     "inputs": {
//       "uv": {"node": "1f00000000000003", "output": "uv"}
//     }
//   },
//   "1f00000000000003": {"type": "rawframe/uv@1", "params": {}, "inputs": {}}
//
// `sample_texture_2d` samples the game's texture that the game's `texture`
// line names by the 16 hex digits of `texture` (never nought), at the
// coordinates of its `uv` input, a mesh's first set when it is left out.
// Its other params are the declared sampler state, each left out at its
// default: `address` `repeat` or `clamp`, `filter` `linear` or `nearest`.
// Its `level` input (a float), where it is given, is the level of detail it
// is sampled at, nought the finest, in place of the one the pixel's size
// picks; the vertex stage, which has no pixels, asks for it. A graph with a
// `level` is a program material's.
// Its outputs are `color` (color3) and `alpha` (float); the texture's own
// format says whether its texels are sRGB, so color is pipeline-owned.
// `texel_2d` reads one texel of a texture, filtered by nothing: `texture`
// and `address` as above; its `at` input (vec2) the texel, whole numbers
// from the texture's top left, wrapped or held to its edge as `address`
// says; its `level` input (a float), nought unless given, held to the
// levels there are. Its outputs are `color`, `alpha`, and `size` (vec2), the
// level's width and height in texels. It is a program material's. `uv` gives a mesh's texture coordinates, the set
// its `channel` names (0 to 7, left out at 0); its output is `uv` (vec2). `multiply` and `add` take inputs `a` and `b`,
// each connected or a literal: a number (float), two (vec2), or three (color3); their output `out` is of their inputs'
// type, or of the one that is not a float when the other is (broadcast). `separate3` takes a color3 `in` and gives its
// channels as `r`, `g`, and `b` (floats). `normal_map` takes a color3 `in`, a tangent-space normal as glTF encodes it,
// and its param `scale` (the glTF normal scale, left out at one); its `out` is a vec3. `quality_switch` takes `default`
// and any of `high`, `low`, and `medium`, each connected or a literal as `multiply`'s are, all of one type; its `out`
// is of that type, and at each quality it is the input for that quality, or `default` where it has none. A node's
// params and inputs are in name order.
//
// A node of any other type is kept whole, as a graph keeps what it does
// not know. Generation 1 compiles three textures at most, each
// sampled at a mesh's first coordinates, or at them scaled and moved by
// `multiply` and `add` with literals (the `tile_and_offset`,
// folded), and each feeding its inputs directly or multiplied by a literal
// (the glTF factor): the base texture, its color `base_color` and its alpha
// `geometry_opacity`; the packed texture, a channel each (`separate3`'s,
// or its alpha) for `base_metalness`, `specular_roughness`, and
// `ambient_occlusion`; the emission texture, its color `emission_color`;
// the normal texture, through `normal_map`, `geometry_normal`.
// Any other connection, or a node of a type it does not know, does not
// compile until the rest of the library exists.

#include "rawframe/base/bits128.h"
#include "rawframe/base/sha256.h"
#include "rawframe/graph/graph.h"
#include "rawframe/result/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rawframe::material {

/// The Surface contract, version 1: the core parameters.
struct Surface {
    std::array<float, 3> baseColor{0.8F, 0.8F, 0.8F};
    float baseMetalness = 0;
    float specularWeight = 1;
    std::array<float, 3> specularColor{1, 1, 1};
    float specularRoughness = 0.3F;
    float specularIor = 1.5F;
    std::array<float, 3> emissionColor{1, 1, 1};
    /// Nits.
    float emissionLuminance = 0;
    float geometryOpacity = 1;
    float ambientOcclusion = 1;

    friend bool operator==(const Surface&, const Surface&) = default;
};

enum class Shading : std::uint8_t {
    Lit,
    Unlit
};

enum class Blend : std::uint8_t {
    Opaque,
    Masked,
    Translucent
};

enum class Filter : std::uint8_t {
    Linear,
    Nearest
};

enum class Address : std::uint8_t {
    Repeat,
    Clamp
};

/// A texture a material samples: the game's texture by the
/// identity its `texture` line gives it (none when nought), its declared
/// sampler state, and where it is sampled: a mesh's first coordinates
/// times `scale`, plus `offset`.
struct SampledTexture {
    std::uint64_t id = 0;
    Filter filter = Filter::Linear;
    Address address = Address::Repeat;
    std::array<float, 2> scale{1, 1};
    std::array<float, 2> offset{0, 0};

    friend bool operator==(const SampledTexture&, const SampledTexture&) = default;
};

/// The stages a program material reads textures in: the fragment stage's
/// surface and the vertex stage's position offset.
enum class TextureStage : std::uint8_t {
    Fragment,
    Vertex
};

/// How a program material reads a texture: sampled, filtered as its
/// sampler state says, or one exact texel, which needs no filtering of the
/// texture's format.
enum class TextureRead : std::uint8_t {
    Sampled,
    Texel
};

/// A texture a program material reads: in one stage, one that both read
/// being bound for each; and the interface input giving it, one more than
/// its slot, nought for a fixed texture.
struct ProgramTexture {
    SampledTexture texture;
    TextureStage stage = TextureStage::Fragment;
    TextureRead read = TextureRead::Sampled;
    std::uint8_t input = 0;

    friend bool operator==(const ProgramTexture&, const ProgramTexture&) = default;
};

/// The most textures a program material reads in each stage. WebGPU lets a
/// stage bind sixteen by default: the scene's fragment stage takes ten for
/// itself, and may take the last of them; its vertex stage takes none.
inline constexpr std::size_t kFragmentTextures = 6;
inline constexpr std::size_t kVertexTextures = 8;
inline constexpr std::size_t kProgramTextures = kFragmentTextures + kVertexTextures;

/// Where a program material's texture is bound: its table, its slot, and
/// whether its sampler lies in the slot after.
struct TextureSlot {
    std::uint32_t table = 0;
    std::uint32_t slot = 0;
    bool sampler = true;

    friend bool operator==(const TextureSlot&, const TextureSlot&) = default;
};

/// Each texture's slot, in order: the first four the fragment stage reads,
/// either way, at the scene's own material slots (table 0, 10 to 17), which
/// a container declares whether they are used or not, so a full stage has no
/// slot to leave empty; every other in a table of the material's own (table
/// 1), from nought.
[[nodiscard]] std::vector<TextureSlot> textureSlots(std::span<const ProgramTexture> textures);

/// The channel of a texture a number is read from; none for an input no
/// texture feeds.
enum class Channel : std::uint8_t {
    None,
    Red,
    Green,
    Blue,
    Alpha
};

/// The textures a material samples and what each feeds.
struct Textures {
    /// Its color the base color, its alpha the opacity.
    SampledTexture base;
    bool baseColor = false;
    bool opacity = false;
    /// A channel each for the metalness, the roughness, and the occlusion
    /// (glTF packs them blue, green, and red).
    SampledTexture packed;
    Channel metalness = Channel::None;
    Channel roughness = Channel::None;
    Channel occlusion = Channel::None;
    /// Its color the emission's color.
    SampledTexture emission;
    /// A tangent-space normal, its x and y times `normalScale`.
    SampledTexture normal;
    float normalScale = 1;

    friend bool operator==(const Textures&, const Textures&) = default;
};

/// The closed quality axis: which of a `quality_switch`'s inputs a
/// material is compiled with. Which applies is the process's to say.
enum class Quality : std::uint8_t {
    Low,
    Medium,
    High
};

/// A compiled material: its declared states, its Surface, and the textures
/// it samples. An input a texture feeds holds what the texture is
/// multiplied by in `surface`, one when nothing.
struct Material {
    Shading shading = Shading::Lit;
    Blend blend = Blend::Opaque;
    float alphaCutoff = 0.5F;
    bool doubleSided = false;
    /// Whether its thickness is the way to what lies behind it, a program
    /// material's alone.
    bool reachesBehind = false;
    Surface surface;
    Textures textures;

    friend bool operator==(const Material&, const Material&) = default;
};

/// The cooked material's resource type and representation: a
/// compiled `Material`, little-endian, which a runtime decodes without the
/// document.
inline constexpr base::Bits128 kMaterialType = base::parseBits128Hex("06e95486decf73eaeea9ad8ca0cc02a8").value;
inline constexpr std::string_view kMaterialRepresentation = "rawframe.material";
/// A material with its own program: the representation of a
/// material whose graph the blob cannot fold, cooked with the scene's
/// containers linked with what `generateSlang` wrote.
inline constexpr std::string_view kProgramRepresentation = "rawframe.material.program";

/// A node type a surface graph may hold, the params and inputs a node of it
/// may hold, and the outputs a connection from it may name, each in name
/// order. An inline-Slang node's
/// inputs and outputs are those its params declare, so none are listed for
/// it.
struct NodeSignature {
    std::string type;
    std::vector<std::string> params;
    std::vector<std::string> inputs;
    std::vector<std::string> outputs;
};

/// The node types a surface graph may hold, each with its members: the
/// family's own, each math node's, and each engine function's, in that
/// order, the surface first. Each type's reader checks a node against the
/// same members.
[[nodiscard]] std::vector<NodeSignature> nodeSignatures();

/// The one type a surface material's output is, and the node library's
/// types this family knows.
inline constexpr std::string_view kSurfaceType = "rawframe/surface@1";
inline constexpr std::string_view kSampleTexture2dType = "rawframe/sample_texture_2d@1";
inline constexpr std::string_view kTexel2dType = "rawframe/texel_2d@1";
inline constexpr std::string_view kUvType = "rawframe/uv@1";
inline constexpr std::string_view kMultiplyType = "rawframe/multiply@1";
inline constexpr std::string_view kAddType = "rawframe/add@1";
inline constexpr std::string_view kSeparate3Type = "rawframe/separate3@1";
inline constexpr std::string_view kNormalMapType = "rawframe/normal_map@1";
inline constexpr std::string_view kQualitySwitchType = "rawframe/quality_switch@1";
/// The vertex stage's and the streams' nodes: the time on a named
/// timeline, the point's place and normal in the World, and the
/// math that moves it; the rest of the math is surface_graph's
/// table.
inline constexpr std::string_view kTimeType = "rawframe/time@1";
inline constexpr std::string_view kWorldPositionType = "rawframe/world_position@1";
/// The World's wind at a place, which its input `position` gives, the
/// point's own where it is left out: its `velocity` along X and Z in meters a
/// second, the gusts in it, and how far it has carried things, its `drift`.
inline constexpr std::string_view kWindType = "rawframe/wind@1";
inline constexpr std::string_view kWorldNormalType = "rawframe/world_normal@1";
inline constexpr std::string_view kSubtractType = "rawframe/subtract@1";
inline constexpr std::string_view kSinType = "rawframe/sin@1";
inline constexpr std::string_view kCosType = "rawframe/cos@1";
inline constexpr std::string_view kNormalizeType = "rawframe/normalize@1";
inline constexpr std::string_view kCombine3Type = "rawframe/combine3@1";
/// The rest of the channel nodes, and what a vertex is painted with: its
/// `color` and `alpha`, the model's times its mesh's own; and one of its
/// mesh's two sets of four `values`, the second where its `set` param is one,
/// and their first three as a `color` in linear light; noughts of a mesh
/// without them.
inline constexpr std::string_view kCombine2Type = "rawframe/combine2@1";
inline constexpr std::string_view kSeparate2Type = "rawframe/separate2@1";
inline constexpr std::string_view kSwizzleType = "rawframe/swizzle@1";
inline constexpr std::string_view kVertexColorType = "rawframe/vertex_color@1";
inline constexpr std::string_view kVertexValuesType = "rawframe/vertex_values@1";
/// Its input worked out in the vertex stage, before the vertex is moved, and
/// handed to the fragment stage: evenly between a triangle's vertices, or
/// with `flat` the same all over it. Each way has four numbers in all.
inline constexpr std::string_view kFromVertexType = "rawframe/from_vertex@1";
/// The way to the eye, a unit vector, and the surface's tangent in the
/// World's axes, the fragment stage's alone.
inline constexpr std::string_view kViewDirectionType = "rawframe/view_direction@1";
inline constexpr std::string_view kWorldTangentType = "rawframe/world_tangent@1";
/// A comparison of two floats, by its declared operator.
inline constexpr std::string_view kCompareType = "rawframe/compare@1";
/// A typed constant.
inline constexpr std::string_view kConstantType = "rawframe/constant@1";
/// Whether the face drawn is the front, the fragment stage's alone.
inline constexpr std::string_view kFrontFacingType = "rawframe/front_facing@1";
/// An interface input's value, by the name its `name` param gives,
/// and a texture input's texture, which a sampled texture samples.
inline constexpr std::string_view kParameterType = "rawframe/parameter@1";
inline constexpr std::string_view kParameterTexture2dType = "rawframe/parameter_texture_2d@1";
/// What feeds one of a function's outputs, by the name its `name` param
/// gives.
inline constexpr std::string_view kOutputType = "rawframe/output@1";
/// The four-wide channel nodes, combine4 the post-process and canvas
/// families' too.
inline constexpr std::string_view kCombine4Type = "rawframe/combine4@1";
inline constexpr std::string_view kSeparate4Type = "rawframe/separate4@1";
/// A point, a vector, or a normal taken from one space to another: the
/// model's, the World's, the eye's, the surface's tangent frame, or the
/// clip's.
inline constexpr std::string_view kTransformType = "rawframe/transform@1";
/// The inline-Slang node: one function's body, its typed
/// inputs and outputs, and the stages, domains, and capabilities it
/// declares; a trusted package's alone.
inline constexpr std::string_view kInlineSlangType = "rawframe/inline_slang@1";
/// One of two inputs by a static switch the interface declares, chosen at
/// the cook: each switch an axis of the material's variants.
inline constexpr std::string_view kStaticSwitchType = "rawframe/static_switch@1";

/// What a surface compiles to at each quality, by `Quality`: the same
/// material at each where its graph does not differ.
using Qualities = std::array<Material, 3>;

/// A surface material's document for `made`, its surface node keyed by
/// `node` and the nodes its textures need by the ids after it, in order,
/// each only where it is needed.
[[nodiscard]] graph::Document documentOf(const Material& made, graph::NodeId node);

/// Refuses (`Invalid`) a document out of the family's rules: kind
/// `surface`, an empty interface, one surface node, its inputs the core
/// parameters in order with literals in range and none at its default, no
/// params, and states in their sets, in order, none at its default; the
/// node library's nodes as the header has them, and each connection to one
/// from an output it has, of the input's type.
[[nodiscard]] result::Status validateSurface(const graph::Document& surface, const graph::Limits& limits = {});

/// The trust class of the package a material comes from: a first-party or explicitly trusted package's, or another's.
enum class Trust : std::uint8_t {
    Trusted,
    Untrusted
};

/// Refuses (`Untrusted`) a material its package's trust class may not
/// hold: an untrusted package's with an inline-Slang node. A game's own materials are trusted; whoever reads another
/// package's checks it here before cooking or opening it.
[[nodiscard]] result::Status admitted(const graph::Document& material, Trust trust);

[[nodiscard]] result::Result<std::string> writeMaterial(const graph::Document& surface,
                                                        const graph::Limits& limits = {});

/// Reads the canonical form only, as hostile input.
[[nodiscard]] result::Result<graph::Document> readMaterial(std::string_view text, const graph::Limits& limits = {});

/// Its states, Surface, and texture at `quality`, each quality switch its
/// input for it: every literal, and the default where one is left out
/// (then or by the switch). Refuses (`Unsupported`) what generation 1 does not
/// compile: a node of a type it does not know, or a connection besides the
/// header's; (`Invalid`) a factor out of its input's range.
[[nodiscard]] result::Result<Material> compile(const graph::Document& surface, Quality quality = Quality::High);
/// The surface compiled at each quality, as `compile` refuses it.
[[nodiscard]] result::Result<Qualities> compileQualities(const graph::Document& surface);

/// The numbers a material's interface inputs hold, a vector of four each:
/// eight inputs at most, in name order,
/// each in its own vector, its channels past its type's nought.
inline constexpr std::size_t kParameterFloats = 32;

/// A function document, read and checked as the engine's own
/// functions are: canonical, kind `function`, its interface's inputs (a
/// literal's default or a stream's) and one to four typed outputs, and
/// nodes of the atomic core but the surface, the quality switch, and the
/// textures, never a call, one output node each output, typed as it says.
/// Refuses (`Invalid`) any other.
[[nodiscard]] result::Result<graph::Document> readFunction(std::string_view text);

/// A surface material written as Slang: a module
/// importing the scene's `material` module and exporting `Material`, a
/// struct meeting its `IMaterial`, which the scene is linked with in place
/// of the blob's. Each node output is computed once, in graph order; its
/// textures are bound where `textureSlots` puts them, the fragment stage's
/// first, each stage's in the order it first reads them.
struct GeneratedSlang {
    std::string source;
    std::vector<ProgramTexture> textures;
    /// What its container declares beside the scene's own slots, as the
    /// shader toolchain reads bindings: the slots of the material's own
    /// table, and the scene's material slots it reads by the texel, declared
    /// anew as ones no filter is asked of; and the sets of the mesh's
    /// values, the model's rows and what its `from_vertex` nodes work out,
    /// where it reads them in the fragment stage, which its container hands
    /// there. A JSON array, empty for none.
    std::string bindings;
    /// Whether its vertices move: its position offset is connected.
    bool moves = false;
    /// Whether it transmits what is behind it: its transmission weight is
    /// given.
    bool transmits = false;
    /// Whether its thickness is the way to what lies behind it.
    bool reachesBehind = false;
    /// The material's declared states, which its program does not say.
    Shading shading = Shading::Lit;
    Blend blend = Blend::Opaque;
    float alphaCutoff = 0.5F;
    bool doubleSided = false;
    /// Its interface inputs' defaults.
    std::array<float, kParameterFloats> parameters{};
};

/// The surface written as Slang at a quality, for a graph the blob cannot
/// fold. Refuses (`Unsupported`) a node of a type this family does not
/// know, a mesh's coordinates past its first, more textures in a stage
/// than it may read, and in the vertex stage a texture sampled at no level,
/// a normal map, or a tangent;
/// (`Invalid`) what `validateSurface` refuses.
[[nodiscard]] result::Result<GeneratedSlang> generateSlang(const graph::Document& surface,
                                                           Quality quality = Quality::High);

/// The backends a program material carries a container for, in its order:
/// Vulkan and WebGPU's, Metal's, Direct3D 12's.
inline constexpr std::size_t kProgramContainers = 3;

/// A program material, cooked: its declared states (its Surface and
/// textures are its program's), the textures bound at the slots in order,
/// and the scene's containers linked with its program, one a backend; and
/// the shadow's, which its masked casters are cut by.
struct ProgramMaterial {
    Shading shading = Shading::Lit;
    Blend blend = Blend::Opaque;
    float alphaCutoff = 0.5F;
    bool doubleSided = false;
    /// Whether its vertices move: its own program then places them
    /// in every pass, the depth prepass's and the shadows' too.
    bool moves = false;
    /// Whether it transmits what is behind it: drawn after the
    /// opaque models, reading a copy of what they made.
    bool transmits = false;
    /// Whether its thickness is the way to what lies behind it, as water's
    /// is: drawn after the opaque models and before the other transmitting
    /// ones, a surface to whatever is drawn later. It transmits then.
    bool reachesBehind = false;
    /// The digest of the scene's shaders its containers were linked with,
    /// which a renderer built of others does not draw.
    base::Bits128 scene;
    /// Its interface inputs' values, which an instance overrides.
    std::array<float, kParameterFloats> parameters{};
    /// An instance's override of a texture's input replaces it.
    std::vector<ProgramTexture> textures;
    std::array<std::vector<std::byte>, kProgramContainers> containers;
    std::array<std::vector<std::byte>, kProgramContainers> shadows;

    friend bool operator==(const ProgramMaterial&, const ProgramMaterial&) = default;
};

/// A program material's bytes: `RFMP`, format 7;
/// its states (shading, blend, double sided, a byte each, and its flags,
/// one where its vertices move, two where it transmits, four where its
/// thickness reaches what lies behind it, which also transmits) and alpha
/// cutoff; the digest of the scene's shaders it was linked with, high word
/// first; its parameters' numbers; the count of its textures, then each
/// one's identity (low word first), filter, address, the interface input
/// giving it (one more than its slot, nought for none), and a byte, one
/// where the vertex stage reads it and two where it is read by the texel;
/// then each scene container's length and bytes, then each shadow
/// container's. Little-endian. Formats 1 to 6, which carried no shadow's,
/// no parameters, no texture inputs, no flag of transmission, no texture's
/// stage, or no digest of the scene's shaders, are read no more: a cook's key
/// changes with its toolchain, so what was cooked so is cooked again.
///
/// The digest covers the shaders alone. What the generated code and the
/// renderer agree on in C++ is not in it: the row a material's inputs start
/// at, and the slots its own textures take. A change to either wants a new
/// format number here.
[[nodiscard]] std::vector<std::byte> encodeProgram(const ProgramMaterial& made);
/// Refuses (`Invalid`) bytes `encodeProgram` would not write: states out of
/// their sets, more textures in a stage than it may read, one naming none
/// or a fragment stage's after a vertex stage's, a container
/// empty or not a Maul RHI container (`MRSC`), or bytes left over.
[[nodiscard]] result::Result<ProgramMaterial> decodeProgram(std::span<const std::byte> bytes);

/// The semantic hash: from the surface node down, and the states,
/// blind to ids and drawings. Refuses (`Unsupported`) a document holding a
/// node of a type this family does not know.
[[nodiscard]] result::Result<base::Sha256Digest> semanticHash(const graph::Document& surface);

/// A compiled material's bytes: `RFMT`, format 6, then its material at the
/// high quality: its states (shading,
/// blend, double sided, a byte each and one of nought), its alpha cutoff,
/// its Surface's sixteen numbers in the contract's order, then its base,
/// packed, emission, and normal textures, each its identity (eight bytes),
/// filter, and address (a byte each), two bytes of nought, and its scale
/// and offset (two numbers each); then what they feed, a byte each: the
/// base color, the opacity, the metalness's channel, the roughness's, the
/// occlusion's, and three of nought; then the normal's scale. Then a byte,
/// one for a low material that differs and two for a medium one, three of
/// nought, and each that differs, low first, as the high one is.
[[nodiscard]] std::vector<std::byte> encode(const Qualities& made);
/// A material the same at every quality.
[[nodiscard]] std::vector<std::byte> encode(const Material& made);

/// Refuses (`Invalid`) bytes `encode` would not make, or a material a
/// document could not compile to: cooked content is checked as it is read.
[[nodiscard]] result::Result<Qualities> decode(std::span<const std::byte> bytes);

/// The typed data blob, what a device reads of a material: the base
/// color and metalness; the specular color times its weight, and the
/// roughness; the emission's color times its luminance, and the index of
/// refraction; the opacity, the occlusion, the alpha cutoff (nought unless
/// masked), and its flags: one when unlit, two when its base texture's
/// color multiplies the base color, four when its alpha multiplies the
/// opacity, eight when the emission texture's color multiplies the
/// emission, sixteen when the normal texture bends the normal; the base,
/// packed, emission, and normal textures' scale and offset; and the
/// channels (one to four, red to alpha; nought for none) of the packed
/// texture multiplying the metalness, the roughness, and the occlusion,
/// then the normal's scale. 144 bytes.
inline constexpr std::size_t kBlobFloats = 36;
[[nodiscard]] std::array<float, kBlobFloats> blobOf(const Material& made) noexcept;

} // namespace rawframe::material
