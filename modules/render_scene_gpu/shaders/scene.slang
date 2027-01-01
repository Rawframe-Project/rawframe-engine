// The 3D scene's models, in Slang, from which the
// SPIR-V and the WGSL are compiled.
//
// Vertex entry "vs": a mesh's vertex placed by its instance's model rows
// relative to the eye, then seen through the frame's view and reversed-Z
// projection, jittered. The depth prepass runs the same entry, so both
// land every vertex on the same depth; its position is marked invariant
// after Slang compiles it, which Slang cannot say. Where the vertex
// is seen without the jitter, and where it was seen the frame before, go
// on for its motion: where it was in its model's space then, which
// is where it is but for a skinned model's posed the frame before,
// placed by the model's rows then.
//
// Fragment entries "fs" and "fsDecaled", the latter for frames that draw
// decals, which it lays over the base color first: the surface its
// material gives it (the blob; the model's color tinting the
// base color), lit through the lit shading model by the sun,
// where the sun's shadow map says it reaches; by the point and spot
// lights of its cluster, each where its squares of the punctual
// shadows' atlas say it reaches; and by the sky (brighter facing
// up, and seen in reflection), or by its picture, all around and reflected
// by roughness, its reflection the reflection probes' of its
// cluster that hold the point, projected onto each probe's box;
// in physical units, times the exposure the device holds (the
// camera's, or its metering's), so the scene target holds
// pre-exposed scene-linear light. And how far the point moved
// on the screen since the frame before, for the temporal pass.
//
// Fragment entries "cut", "normal", and "cutNormal", for the depth
// prepass: masked models cut where their opacity falls below
// their alpha cutoff, and each point's normal and roughness where a
// screen-space effect asks for them.

import air;
import ways;
import light;
import lamps;
import lighting;
import material;
import mesh;
import outside;
import painted;
import split_sum;

// The material the scene is linked with: the blob's for the
// containers the engine ships, or one compiled for a game.
extern struct Material : IMaterial;

struct Frame
{
    float4x4 viewProjection;
    float4 toSun;
    float4 sun;
    float4 sky;
    float4 exposure;
    // The eye's forward; each cascade's far end and texel; the cascades,
    // the shadows' distance, a cascade's side in texels, and one
    // where the shadows are filtered soft.
    float4 forward;
    float4 cascadeFar;
    float4 cascadeTexel;
    float4 shadow;
    float4x4 cascades[4];
    // The clusters' tiles across and down, their slices, and the lights;
    // their near end, and the slices over the log of their far over near.
    float4 clusterGrid;
    float4 clusterDepth;
    // The view and projection without the jitter, and the frame before's
    // taking this frame's places.
    float4x4 unjittered;
    float4x4 previous;
    // The ground's luminance below the horizon.
    float4 ground;
    // The sky's picture: its levels, nought for none; and the
    // irradiance over π it gives, per unit of the sky's light, as nine
    // spherical harmonics' coefficients.
    float4 environment;
    float4 irradiance[9];
    // Whether the view's ambient occlusion is on, and how far this frame moves
    // the noise that shares the pixels out between two levels of a plant, a
    // share of its whole range, and where the moved air begins among the
    // materials' rows, now and the frame before; whether its screen-space
    // reflections, its contact shadows and what they mark by (`surfaceOf`),
    // and whether it has decals; and how
    // many probes lie before its own: a mirror's follow the view's.
    float4 occlusion;
    float4 reflections;
    float4 contact;
    float4 decals;
    // The eye's place in the World's axes, and the presented World's time
    // in seconds, now and the frame before, each its whole seconds
    // and the fraction left: where a material that moves its
    // vertices reads them.
    float4 eye;
    float4 time;
    // The World's wind, now and the frame before: its velocity along x and
    // z, its gust and the gusts' size; and its drift, now and the frame
    // before.
    float4 wind;
    float4 windBefore;
    float4 drift;
    // The view's turn from the World's axes to the eye's, which a
    // material's transform reads.
    float4x4 view;
    // How an editor's preview draws: nought lit, one its surfaces'
    // own colors, two their normals as colors; and last whether it has closed rooms.
    float4 mode;
    // In a mirror's picture, the plane of its surface from the mirror's eye:
    // its normal, and how far before the eye it is, nought in any other.
    float4 mirror;
    // What reaches every surface besides from straight up and from straight
    // down.
    float4 above;
    float4 below;
    // The plane of the surface that is the view's own mirror: its normal and how
    // far before the eye it is, nought for none. `reflections` has besides: for
    // a pane how much of it shows, its picture's levels, and how far that
    // reaches, nought for any distance; for one that is no pane how high its
    // waves go, last; and in a pane's own picture there how far that reaches.
    float4 mirroring;
    // The planes of the mirrors asked about, drawn or at rest, as `mirroring` has
    // one, and how high the waves of each go.
    float4 mirrorsAsked[8];
    float4 mirrorsWaves[2];
    // The edge of what stands about the eye against the sky: how high it
    // rises over how far off it is, at 64 ways evenly round from +Z toward +X.
    float4 skyline[16];
    // What stands under that edge gives back of the sky's light, and of the
    // sun's where it faces it.
    float4 land;
    float4 landInSun;
    // The air between the eye and everything it sees.
    Air air;
}

// The exposure the device holds: its EV100 and the factor it scales
// light by, a metered camera's moved from frame to frame.
struct Exposure
{
    float4 value;
}

// The frame's reflection probes: each one's box's middle
// relative to the eye and its cube of the atlas, below nought for none;
// its half sides, with one where its picture's light is known; how the box
// and its picture are turned (a quaternion); its light's scale, what its cube's
// alpha is told in, and one where its picture has windows; the irradiance over
// π its picture gives, as the frame has the sky's, and how much of it is the
// picture's own; and the places in its box, where it is lit by place.
struct Probe
{
    float4 place;
    float4 extent;
    float4 turn;
    float4 light;
    float4 irradiance[9];
    // The box of the places it is lit by (places.slang), half its sides, and
    // what their light is told in, nought where it has none; how many there
    // are along each axis, and where their light begins, in sixteen bytes.
    float4 within;
    uint4 places;
    // What its picture's windows show: the light of the rooms about it, and the
    // share of them where none stands.
    float4 windows;
    // All that comes in by them on the mean, the sky's light and the land's too.
    float4 through;
}

// The frame's decals: each one's box, tint, and layer of the atlas
// its texture is drawn in, below nought for none.
struct Decal
{
    float4x4 toBox;
    float4 color;
    float4 layer;
}

[[vk::binding(0, 0)]] ConstantBuffer<Frame> frame;
[[vk::binding(1, 0)]] DepthTexture2D shadowMap;
[[vk::binding(2, 0)]] SamplerComparisonState shadowSampler;
// The frame's lights; each cluster's first index and count; the indices.
[[vk::binding(3, 0)]] StructuredBuffer<Light> lights;
[[vk::binding(4, 0)]] StructuredBuffer<uint4> ranges;
[[vk::binding(5, 0)]] StructuredBuffer<uint> indices;
// The punctual shadows' atlas, and its squares.
[[vk::binding(6, 0)]] DepthTexture2D lightShadowMap;
[[vk::binding(7, 0)]] StructuredBuffer<ShadowSlot> slots;
[[vk::binding(8, 0)]] StructuredBuffer<Exposure> exposure;
// The sky's picture, each level its light as a rougher surface
// reflects it.
[[vk::binding(18, 0)]] TextureCube environmentTexture;
[[vk::binding(19, 0)]] SamplerState environmentSampler;
// The probes, fifteen times sixteen bytes each, then their places' light: a
// browser gives a fragment no more buffers than the pass has.
[[vk::binding(20, 0)]] StructuredBuffer<uint4> rooms;
// What of the light from all around reaches each texel, where the
// view's ambient occlusion is on: at half the target's size.
[[vk::binding(21, 0)]] Texture2D occlusionTexture;
// What each texel's reflection met in the picture before, pre-exposed, and
// how much of it to take, where the view's screen-space reflections
// are on.
[[vk::binding(22, 0)]] Texture2D reflectionTexture;
// How much of the sun's light the contact shadows let reach each texel,
// where the view's contact shadows are on; for a model whose thickness
// reaches behind it, the opaque models' depth.
[[vk::binding(23, 0)]] Texture2D contactTexture;
[[vk::binding(24, 0)]] StructuredBuffer<Decal> decals;
// The decals' textures, and their normal textures as `lean` (`decal.slang`) drew them.
[[vk::binding(25, 0)]] Texture2DArray decalAtlas;
// The probes' pictures, each cube's eight mips the light as ever
// rougher surfaces reflect it.
[[vk::binding(26, 0)]] TextureCubeArray probeAtlas;
// The shade in the air along the view (`airShaded`), where the frame gathers it.
[[vk::binding(27, 0)]] Texture3D<float4> shadeTexture;
// What the opaque models and the sky made, exposed, which a transmitting
// model sees through itself; for an opaque one what the soft shades leave of
// the lamps' light, at half the target's size, each with how far ahead it lies,
// where the frame has them; else white.
[[vk::binding(28, 0)]] Texture2D behindTexture;

// What the vertex half passes on.
struct Corner
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal;
    [[vk::location(1)]] float4 color;
    [[vk::location(2)]] float3 placed;
    // Where it was on the target the frame before, before the divide. Where it is
    // now a pixel works out from `placed`.
    [[vk::location(4)]] float3 before;
    // The model's material's place among the frame's materials
    // (`placeOf`), and whether the model is mirrored (`kMirrored`); in the seven
    // bits above which of its pixels a level of a plant keeps, nought for all
    // (`changedAway`); and in the highest whether it casts nothing
    // (`kCastsNothing`).
    [[vk::location(5)]] nointerpolation uint material;
    [[vk::location(6)]] float2 uv;
    [[vk::location(7)]] float4 tangent;
#if RAWFRAME_ROWS
    // The model's rows, where the material's transform reads them there: all of a
    // vertex goes through memory on its way to the pixels, on a phone's GPU and a
    // Mac's, and these are a third of it.
    [[vk::location(8)]] nointerpolation float4 model0;
    [[vk::location(9)]] nointerpolation float4 model1;
    [[vk::location(10)]] nointerpolation float4 model2;
#endif
#if RAWFRAME_VALUES & 1
    // The mesh's values, where the material reads them there.
    [[vk::location(11)]] float4 values0;
#endif
#if RAWFRAME_VALUES & 2
    [[vk::location(12)]] float4 values1;
#endif
#if RAWFRAME_EVEN
    // What the material's graph works out once a vertex, evenly between them; and
    // the same all over a triangle: as many numbers as it asks for.
    [[vk::location(13)]] RAWFRAME_EVEN_AS handedEven;
#endif
#if RAWFRAME_FLAT
    [[vk::location(14)]] nointerpolation RAWFRAME_FLAT_AS handedFlat;
#endif
}

uint placeOf(Corner corner)
{
    return corner.material & 0x7FFFFFu;
}

// Which of the pixels are the plant's level's (changedAway).
uint pixelsOf(Corner corner)
{
    return (corner.material >> 24u) & 127u;
}

// Set where the model is mirrored, whose faces wind the other way.
static const uint kMirrored = 0x800000u;

// Set where the model casts nothing.
static const uint kCastsNothing = 0x80000000u;

// A mesh's vertex and its instance's rows.
struct Vertex
{
    [[vk::location(0)]] float3 position;
    // Its normal, and its tangent with the bitangent's side, folded.
    [[vk::location(1)]] uint2 shading;
    [[vk::location(2)]] float4 model0;
    [[vk::location(3)]] float4 model1;
    [[vk::location(4)]] float4 model2;
    [[vk::location(8)]] float4 color;
    [[vk::location(9)]] float4 previous0;
    [[vk::location(10)]] float4 previous1;
    [[vk::location(11)]] float4 previous2;
    [[vk::location(12)]] float material;
    // The vertex's texture coordinates, the mesh's first set.
    [[vk::location(13)]] float2 uv;
    // The wind at the model's origin along x and z, now and the frame before,
    // or `kNoWind`.
    [[vk::location(14)]] float4 swept;
    // Where the vertex was in its model's space the frame before.
    [[vk::location(15)]] float3 before;
}

// The spaces a material's transform reads: the model's rows given,
// the frame's eye, view, and its view and projection unjittered.
Spaces spacesOf(float4 model0, float4 model1, float4 model2)
{
    Spaces spaces;
    spaces.eye = frame.eye.xyz;
    spaces.model0 = model0;
    spaces.model1 = model1;
    spaces.model2 = model2;
    spaces.view = frame.view;
    spaces.clip = frame.unjittered;
    return spaces;
}

[shader("vertex")]
Corner vs(Vertex vertex, uint which : SV_VulkanVertexID)
{
    const float4 at = float4(vertex.position, 1.0);
    const float3 normal = normalBy(vertex.model0, vertex.model1, vertex.model2, unfolded(vertex.shading.x));
    // The model's color times the mesh's own, as glTF asks.
    const float4 color = vertex.color * colorAt(which);
    // Moved as the material moves it, now and the frame before: it
    // reads the World's axes, and its offset is added where the vertex is
    // placed relative to the eye, so a material moving none changes no bit.
    const float3 still = float3(dot(vertex.model0, at), dot(vertex.model1, at), dot(vertex.model2, at));
    Placed here;
    here.position = still + frame.eye.xyz;
    here.normal = normalize(normal);
    here.uv = vertex.uv;
    here.color = color;
    here.values0 = valuesAt(which, 0u);
    here.values1 = valuesAt(which, 1u);
    here.time = frame.time.xy;
    here.wind = frame.wind;
    here.drift = frame.drift.xy;
    here.air = uint(frame.occlusion.z);
    here.swept = vertex.swept.xy;
    here.view = normalize(-still);
    here.material = uint(abs(vertex.material));
    here.spaces = spacesOf(vertex.model0, vertex.model1, vertex.model2);
    const float3 placed = still + Material.offset(here);
    Corner corner;
    corner.position = mul(frame.viewProjection, float4(placed, 1.0));
    corner.normal = normal;
    corner.color = color;
    corner.placed = placed;
    const float4 then = float4(vertex.before, 1.0);
    const float3 stillThen = float3(dot(vertex.previous0, then), dot(vertex.previous1, then), dot(vertex.previous2, then));
    Placed there = here;
    there.position = stillThen + frame.eye.xyz;
    there.time = frame.time.zw;
    there.wind = frame.windBefore;
    there.drift = frame.drift.zw;
    there.air = uint(frame.occlusion.w);
    there.swept = vertex.swept.zw;
    there.view = normalize(-stillThen);
    // The model's rows the frame before's; the view the frame's own.
    there.spaces.model0 = vertex.previous0;
    there.spaces.model1 = vertex.previous1;
    there.spaces.model2 = vertex.previous2;
    const float3 was = stillThen + Material.offset(there);
    corner.before = mul(frame.previous, float4(was, 1.0)).xyw;
    // A plant that changes its level says in its place's fraction which
    // pixels are this level's (cover_gpu's choose.slang).
    // Its sign says that the model casts nothing.
    const float place = abs(vertex.material);
    corner.material = uint(place) | (uint(frac(place) * 128.0 + 0.5) << 24u) | (asuint(vertex.material) & kCastsNothing);
    // The next level lies the least bit deeper, so that where both have the
    // same face the lit pass, which asks for the depth the prepass left,
    // does not draw the one over the other's pixels.
    corner.position.z *= pixelsOf(corner) >= 64u ? 1.0 - 1.0 / 262144.0 : 1.0;
    corner.uv = vertex.uv;
    // A tangent turns with the model; a mirrored model flips its sign.
    const float4 tangent = tangentOf(vertex.shading.y);
    const float3 turned = float3(dot(vertex.model0.xyz, tangent.xyz),
                                 dot(vertex.model1.xyz, tangent.xyz),
                                 dot(vertex.model2.xyz, tangent.xyz));
    const float mirror = dot(vertex.model0.xyz, cross(vertex.model1.xyz, vertex.model2.xyz)) < 0.0 ? -1.0 : 1.0;
    corner.tangent = float4(turned, tangent.w * mirror);
    corner.material |= mirror < 0.0 ? kMirrored : 0u;
#if RAWFRAME_ROWS
    corner.model0 = vertex.model0;
    corner.model1 = vertex.model1;
    corner.model2 = vertex.model2;
#endif
#if RAWFRAME_VALUES & 1
    corner.values0 = here.values0;
#endif
#if RAWFRAME_VALUES & 2
    corner.values1 = here.values1;
#endif
#if RAWFRAME_EVEN || RAWFRAME_FLAT
    float4 even;
    float4 flat;
    Material.hand(here, even, flat);
#endif
#if RAWFRAME_EVEN
    corner.handedEven = even.RAWFRAME_EVEN_OF;
#endif
#if RAWFRAME_FLAT
    corner.handedFlat = flat.RAWFRAME_FLAT_OF;
#endif
    return corner;
}

// Every input of a prepass entry read, though it needs only some:
// Slang leaves an input never read out of the entry, and Direct3D 12 links
// stages by place, so the rest would not line up with the vertex entry's.
// A point whose inputs are not numbers is dropped; a mesh's never are.
bool unreadable(Corner corner)
{
    float read = corner.normal.x + corner.color.x + corner.placed.x + corner.before.x +
                 float(corner.material) + corner.uv.x + corner.tangent.x;
#if RAWFRAME_ROWS
    read += corner.model0.x + corner.model1.x + corner.model2.x;
#endif
#if RAWFRAME_VALUES & 1
    read += corner.values0.x;
#endif
#if RAWFRAME_VALUES & 2
    read += corner.values1.x;
#endif
#if RAWFRAME_EVEN
    read += filled(corner.handedEven).x;
#endif
#if RAWFRAME_FLAT
    read += filled(corner.handedFlat).x;
#endif
    return isnan(read);
}

// The mesh's values and what the material worked out at the vertices, for one that
// reads them where it is evaluated; noughts for one that does not.
void carry(Corner corner, inout Point point)
{
    point.values0 = float4(0.0);
    point.values1 = float4(0.0);
#if RAWFRAME_VALUES & 1
    point.values0 = corner.values0;
#endif
#if RAWFRAME_VALUES & 2
    point.values1 = corner.values1;
#endif
#if RAWFRAME_EVEN || RAWFRAME_FLAT
    point.handedEven = float4(0.0);
    point.handedFlat = float4(0.0);
#endif
#if RAWFRAME_EVEN
    point.handedEven = filled(corner.handedEven);
#endif
#if RAWFRAME_FLAT
    point.handedFlat = filled(corner.handedFlat);
#endif
}

// Whether the face seen is its model's front: a mirrored model's faces wind
// the other way, so the rasterizer has it wrong there.
bool frontOf(Corner corner, bool front)
{
    return front != ((corner.material & kMirrored) != 0u);
}

// The spaces the material's transform reads at a pixel, with the model's rows where it
// asks for them.
Spaces spacesAt(Corner corner)
{
#if RAWFRAME_ROWS
    return spacesOf(corner.model0, corner.model1, corner.model2);
#else
    return spacesOf(float4(0.0), float4(0.0), float4(0.0));
#endif
}

// A double-sided material's back is lit as a front of its own: its frame
// turned about, as glTF has it, before the material reads it.
void turnBack(inout Point point)
{
    if (!point.front && (uint(materials[blobOf(point.material) + 3u].w) & 64u) != 0u)
    {
        point.normal = -point.normal;
        point.tangent = -point.tangent;
    }
}

// Where the material is evaluated at `corner`: the coordinates'
// derivatives taken before anything branches; `front` whether the face
// drawn is the front.
Point pointOf(Corner corner, bool front)
{
    Point point;
    point.uv = corner.uv;
    point.dx = ddx(corner.uv);
    point.dy = ddy(corner.uv);
    point.normal = normalize(corner.normal);
    point.tangent = corner.tangent;
    point.color = corner.color;
    carry(corner, point);
    point.material = placeOf(corner);
    point.position = corner.placed + frame.eye.xyz;
    point.time = frame.time.xy;
    point.wind = frame.wind;
    point.drift = frame.drift.xy;
    point.air = uint(frame.occlusion.z);
    point.view = normalize(-corner.placed);
    point.front = frontOf(corner, front);
    point.spaces = spacesAt(corner);
    turnBack(point);
    return point;
}

// Whether this pixel is the other level's of the two a plant is drawn with
// while it changes: below 64 the number is how many of 64 are its own, and
// from there on how many are not, so that each pixel is one level's alone.
bool changedAway(Corner corner)
{
    const uint pixels = pixelsOf(corner);
    // Jimenez's interleaved gradient noise, fixed to the picture's pixels but
    // where a blend over time sees each of them show both levels in turn.
    const float noise = frac(52.9829189 * frac(dot(floor(corner.position.xy), float2(0.06711056, 0.00583715))) +
                             frame.occlusion.y);
    const bool nearer = noise * 64.0 < float(pixels & 63u);
    return pixels != 0u && nearer == (pixels >= 64u);
}

// Whether a masked model is cut away where its material gives `evaluated`:
// where its opacity falls below its alpha cutoff, a declared state
// every material's blob holds, or where another level of a plant stands.
bool cutAway(Corner corner, Evaluated evaluated)
{
    return evaluated.opacity < materials[blobOf(placeOf(corner)) + 3u].z || changedAway(corner);
}

// Each point's mesh's normal in the World's axes, turned toward the eye, and
// the roughness its material gives; and the normal its material bends that
// to, folded onto an octahedron. The ambient occlusion takes the mesh's: by
// the bent one a flat wall would hide itself where its normal map leans, a
// sixth of the light on a bed of gravel. The reflections take the bent one.
// Under a coat the normal is the coat's as far as it covers, and the roughness
// the one that a look-up for both layers goes by (lookedUpBy).
struct Left
{
    float4 surface : SV_Target0;
    float2 bent : SV_Target1;
}

// A direction folded onto an octahedron whose middle is up, so that half
// floats hold each of the World's axes as it is; reflect.slang unfolds it.
float2 folded(float3 direction)
{
    const float3 on = direction / (abs(direction.x) + abs(direction.y) + abs(direction.z));
    const float2 sides = select(on.xz >= float2(0.0), float2(1.0), float2(-1.0));
    return select(on.y >= 0.0, on.xz, (1.0 - abs(on.zx)) * sides);
}

// Whether the reflections' pass shows a point the view's mirror's picture and
// not what the screen has (reflect.slang's shownAt), which a pane never is;
// `normal` is the mesh's.
bool inMirror(float3 placed, float3 normal)
{
    const float waves = frame.reflections.w;
    const float within = 0.05 + 0.0005 * length(placed) + waves;
    return frame.mirroring.w > 0.0 && frame.reflections.y <= 0.0 &&
           abs(dot(frame.mirroring.xyz, placed) + frame.mirroring.w) <= within &&
           dot(frame.mirroring.xyz, normal) >= (waves > 0.0 ? 0.5 : 0.99);
}

// Whether a point lies on a mirror of the view, drawn or at rest: what the prepass
// leaves of it says whether that mirror is seen, so it must not change with
// whether it is drawn.
bool onMirror(float3 placed, float3 normal)
{
    bool on = inMirror(placed, normal);
    for (uint each = 0u; each < 8u && !on; ++each)
    {
        const float4 plane = frame.mirrorsAsked[each];
        const float waves = frame.mirrorsWaves[each / 4u][each % 4u];
        on = plane.w > 0.0 && abs(dot(plane.xyz, placed) + plane.w) <= 0.05 + 0.0005 * length(placed) + waves &&
             dot(plane.xyz, normal) >= (waves > 0.0 ? 0.5 : 0.99);
    }
    return on;
}

// How much of what that pass finds it gives a surface of `roughness`.
float givesTo(float roughness, bool mirror)
{
    return 1.0 - (mirror ? smoothstep(0.4, 0.7, roughness) : smoothstep(0.2, 0.4, roughness));
}

// What a surface reflects head on, of what a coat of weight `coat` lies on.
// Beneath the coat it lies in that and not in air. A metal is no brighter there.
float3 headOnOf(float3 color, float metalness, float3 specular, float reflectance, float coat)
{
    const float3 bare = lerp(reflectance * reflectance * specular, color, metalness);
    if (coat <= 0.0)
    {
        return bare;
    }
    const float3 beneath =
        lerp(inCoat(float3(reflectance * reflectance)) * specular, min(inCoat(color), color), metalness);
    return lerp(bare, beneath, coat);
}

// The roughness by which the one look-up for a coat and its base goes. The
// screen's reflections are as sharp for every roughness and only fewer, so they
// go by the smoother of the two and each takes its own share again. A mirror's
// picture is blurred by the roughness, and there is one of it: it goes by both,
// each as much as it gives of the light.
float lookedUpBy(float roughness, float3 headOn, float coat, float coatRoughness, float nv, bool mirror)
{
    if (coat <= 0.0)
    {
        return roughness;
    }
    if (!mirror)
    {
        return min(roughness, coatRoughness);
    }
    const float rise = fifth(nv);
    const float coats = coat * (kCoatHeadOn + (1.0 - kCoatHeadOn) * rise);
    const float ahead = dot(headOn, float3(0.2126, 0.7152, 0.0722));
    const float bases = (ahead + (1.0 - ahead) * rise * (1.0 - coat)) * (1.0 - coats);
    return lerp(roughness, coatRoughness, coats / max(coats + bases, 1e-6));
}

Left surfaceOf(Corner corner, Evaluated evaluated)
{
    const float3 normal = normalize(corner.normal);
    const float side = dot(normal, corner.placed) > 0.0 ? -1.0 : 1.0;
    Left left;
    // The mark of what casts nothing: on a pixel's roughness it is two for each
    // of its samples, so that the mean of them all still tells both apart. The
    // contact shadows pass over it, and the reflections take it off. A roughness
    // past its range, as of a texture that is not held to one, would pass for a
    // mark or hide it.
    const float mark = (corner.material & kCastsNothing) != 0u ? frame.contact.y : 0.0;
    const float coat = saturate(evaluated.coat);
    const float reflectance = (evaluated.ior - 1.0) / (evaluated.ior + 1.0);
    const float nv = saturate(abs(dot(normalize(corner.placed), normal)));
    const float roughness = lookedUpBy(saturate(evaluated.roughness),
                                       headOnOf(evaluated.color, evaluated.metalness, evaluated.specular, reflectance, coat),
                                       coat,
                                       saturate(evaluated.coatRoughness),
                                       nv,
                                       coat > 0.0 && onMirror(corner.placed, normal * side));
    left.surface = float4(normal * side, roughness + mark);
    // A graph's normal is what is connected: of any length, or none.
    const float3 given = coat > 0.0 ? lerp(evaluated.normal, evaluated.coatNormal, coat) : evaluated.normal;
    const float square = dot(given, given);
    const float3 bent = square > 1e-12 && square < 1e12 ? given / sqrt(square) : normal;
    left.bent = folded(bent * side);
    return left;
}

// The masked models in the depth prepass: where the material's
// opacity falls below its alpha cutoff the model is cut away, so the depth
// the prepass leaves is where the model stands. The lit pass draws a
// masked model only where its depth equals what the prepass left, so it
// needs no cut of its own, and the lit entries never discard, which would
// cost every model its early depth test.
[shader("fragment")]
void cut(Corner corner, bool front: SV_IsFrontFace)
{
    // Sampled before anything branches: WGSL samples a texture with
    // implicit derivatives only in uniform control flow, which a
    // short-circuit would leave.
    const bool away = cutAway(corner, Material.evaluate(pointOf(corner, front)));
    if (unreadable(corner) || away)
    {
        discard;
    }
}

// The models in the depth prepass when a screen-space effect asks for
// their surfaces, into the normal-roughness target and the bent normals'.
[shader("fragment")]
Left normal(Corner corner, bool front: SV_IsFrontFace)
{
    const Evaluated evaluated = Material.evaluate(pointOf(corner, front));
    if (unreadable(corner))
    {
        discard;
    }
    return surfaceOf(corner, evaluated);
}

// The masked models in the depth prepass when a screen-space effect asks
// for their surfaces: cut as "cut" cuts them, and where they
// stand, their normals and roughness as "normal" gives them.
[shader("fragment")]
Left cutNormal(Corner corner, bool front: SV_IsFrontFace)
{
    const Evaluated evaluated = Material.evaluate(pointOf(corner, front));
    const bool away = cutAway(corner, evaluated);
    if (unreadable(corner) || away)
    {
        discard;
    }
    return surfaceOf(corner, evaluated);
}

// The irradiance over π a picture gives a surface facing `normal`, per unit
// of the picture's light: its spherical harmonics summed.
float3 irradianceOf(float4 terms[9], float3 normal)
{
    return ownIrradianceOf(terms, normal).rgb;
}

// The same, and last how much of what `normal` faces the picture has light for.
float4 ownIrradianceOf(float4 terms[9], float3 normal)
{
    const float4 sum =
        terms[0] * 0.282095 +
        (terms[1] * normal.y + terms[2] * normal.z + terms[3] * normal.x) * 0.488603 +
        (terms[4] * (normal.x * normal.y) + terms[5] * (normal.y * normal.z) +
         terms[7] * (normal.x * normal.z)) *
            1.092548 +
        terms[6] * (0.315392 * (3.0 * normal.z * normal.z - 1.0)) +
        terms[8] * (0.546274 * (normal.x * normal.x - normal.y * normal.y));
    return max(sum, float4(0.0));
}

// What the sky and the ground give a surface facing `normal`, over π: the
// sky's picture's irradiance where there is one, and what the game adds
// from above and below.
float3 givenFrom(float3 normal)
{
    const float up = 0.5 + 0.5 * normal.y;
    const float3 looks = frame.environment.w > 0.5 ? frame.sky.rgb * irradianceOf(frame.irradiance, normal)
                                                   : lerp(frame.ground.rgb, frame.sky.rgb, up);
    return looks + lerp(frame.below.rgb, frame.above.rgb, up);
}

// The middle shadow filter, Castaño's optimized PCF: a five
// by five tent over the map's texels about `texel` (in texels), taken as
// nine of the hardware's blends of four, each tap's middle in the map's
// coordinates, of a map `size` texels square, and its weight, the nine
// summing to one.
struct Taps
{
    float2 at[9];
    float weight[9];
}

Taps tapsAbout(float2 texel, float2 size)
{
    const float2 base = floor(texel + 0.5);
    const float2 into = texel + 0.5 - base;
    const float3 us = float3(4.0 - 3.0 * into.x, 7.0, 1.0 + 3.0 * into.x);
    const float3 vs = float3(4.0 - 3.0 * into.y, 7.0, 1.0 + 3.0 * into.y);
    const float3 u = float3((3.0 - 2.0 * into.x) / us.x - 2.0, (3.0 + into.x) / us.y, into.x / us.z + 2.0);
    const float3 v = float3((3.0 - 2.0 * into.y) / vs.x - 2.0, (3.0 + into.y) / vs.y, into.y / vs.z + 2.0);
    Taps made;
    for (int row = 0; row < 3; ++row)
    {
        for (int column = 0; column < 3; ++column)
        {
            made.at[row * 3 + column] = (base - 0.5 + float2(u[column], v[row])) / size;
            made.weight[row * 3 + column] = us[column] * vs[row] / 144.0;
        }
    }
    return made;
}

// A place on the golden angle's spiral of sixteen within the unit disc,
// the spiral turned by `turn` radians.
float2 spiral(int tap, float turn)
{
    const float angle = float(tap) * 2.3999632 + turn;
    return sqrt((float(tap) + 0.5) / 16.0) * float2(cos(angle), sin(angle));
}

float2 sizeOf(DepthTexture2D map)
{
    uint width;
    uint height;
    map.GetDimensions(width, height);
    return float2(float(width), float(height));
}

// The top shadow filter, contact hardening (PCSS): the sun's
// shadow at `inMap`, `depth` in cascade `at`, as sharp where it meets its
// caster as the map lets it be, and wider with the distance from it, as
// the sun's disc makes it. Sixteen of the map's depths within eight texels
// find the casters above the point; their mean height above it in meters
// (the cascade's depth is linear in them) times the sun's width is the
// penumbra, from a texel to the search's eight; then sixteen of the
// hardware's blends of four across it. Both spirals are turned by the
// pixel, the noise the temporal pass smooths.
float hardened(float2 inMap, float depth, int at, float2 pixel)
{
    const float2 size = sizeOf(shadowMap);
    // The cascade's depth row, GLSL's third component of each column.
    const float perMeter = length(frame.cascades[at][2].xyz);
    const float turn = 6.2831853 * frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    float above = 0.0;
    float casters = 0.0;
    for (int tap = 0; tap < 16; ++tap)
    {
        const float2 there = inMap + spiral(tap, turn) * (8.0 / size);
        const float nearer = shadowMap.Load(int3(int2(there * size), 0));
        if (nearer > depth)
        {
            above += nearer - depth;
            casters += 1.0;
        }
    }
    // Where nothing near stands before it, it is lit; where all does, the
    // penumbra, no wider than what was searched, holds nothing else.
    if (casters == 0.0 || casters == 16.0)
    {
        return casters == 0.0 ? 1.0 : 0.0;
    }
    const float penumbra = clamp(above / (casters * perMeter) * frame.sun.w / frame.cascadeTexel[at], 1.0, 8.0);
    float lit = 0.0;
    for (int tap = 0; tap < 16; ++tap)
    {
        lit += shadowMap.SampleCmpLevelZero(shadowSampler, inMap + spiral(tap, turn) * (penumbra / size), depth);
    }
    return lit / 16.0;
}

// How much of the sun reaches `placed`: its cascade chosen by how far ahead
// it is, the point moved along its normal by a texel and a half of it (the
// normal bias), and the map compared there, nearer the sun being greater
// (reversed-Z), four texels blended (hardware 2x2 PCF). Past the shadows'
// distance the sun reaches everything, fading in over its last tenth.
float sunlit(float3 placed, float3 normal, float2 pixel)
{
    const int count = int(frame.shadow.x);
    const float ahead = dot(placed, frame.forward.xyz);
    if (count == 0 || ahead > frame.shadow.y)
    {
        return 1.0;
    }
    int at = 0;
    while (at < count - 1 && ahead > frame.cascadeFar[at])
    {
        at += 1;
    }
    const float4 clip = mul(frame.cascades[at], float4(placed + normal * (frame.cascadeTexel[at] * 1.5), 1.0));
    // Within the cascade's square, kept from its edges so the texels
    // blended are its own (half a texel, three filtered soft, nine
    // hardening at contact); the squares tile the map two by two.
    const bool soft = frame.shadow.w > 0.5;
    const bool hardening = frame.shadow.w > 1.5;
    const float halfTexel = (hardening ? 9.0 : soft ? 3.0 : 0.5) / frame.shadow.z;
    const float2 inSquare =
        clamp(float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5), float2(halfTexel), float2(1.0 - halfTexel));
    const float2 inMap = (inSquare + float2(float(at % 2), float(at / 2))) * 0.5;
    float lit = 0.0;
    if (hardening)
    {
        lit = hardened(inMap, clip.z, at, pixel);
    }
    else if (soft)
    {
        const float2 size = sizeOf(shadowMap);
        const Taps taps = tapsAbout(inMap * size, size);
        for (int tap = 0; tap < 9; ++tap)
        {
            lit += taps.weight[tap] * shadowMap.SampleCmpLevelZero(shadowSampler, taps.at[tap], clip.z);
        }
    }
    else
    {
        lit = shadowMap.SampleCmpLevelZero(shadowSampler, inMap, clip.z);
    }
    const float fade = clamp((frame.shadow.y - ahead) / (0.1 * frame.shadow.y), 0.0, 1.0);
    return lerp(1.0, lit, fade);
}

// How much of a light reaches `placed` through its square of the atlas:
// the point moved along its normal by a texel and a half there, then
// compared, nearer the light being greater (reversed-Z), four texels
// blended, or twenty-five filtered soft, kept within the square.
float lightShadow(ShadowSlot slot, float3 placed, float3 normal)
{
    const float near = slot.rect.w;
    const float away = max(dot(placed - slot.position.xyz, slot.forward.xyz), near);
    const float3 from = placed + normal * (slot.position.w * away * 1.5) - slot.position.xyz;
    const float ahead = dot(from, slot.forward.xyz);
    if (ahead <= near)
    {
        return 1.0;
    }
    const float2 seen = float2(dot(from, slot.right.xyz), dot(from, slot.up.xyz)) / (ahead * slot.right.w);
    const bool soft = frame.shadow.w > 0.5;
    const float halfTexel = slot.position.w * (soft ? 1.5 : 0.25) / slot.right.w;
    const float2 inSquare =
        clamp(float2(seen.x * 0.5 + 0.5, 0.5 - seen.y * 0.5), float2(halfTexel), float2(1.0 - halfTexel));
    const float2 inAtlas = slot.rect.xy + inSquare * slot.rect.z;
    if (!soft)
    {
        return lightShadowMap.SampleCmpLevelZero(shadowSampler, inAtlas, near / ahead);
    }
    const float2 size = sizeOf(lightShadowMap);
    const Taps taps = tapsAbout(inAtlas * size, size);
    float lit = 0.0;
    for (int tap = 0; tap < 9; ++tap)
    {
        lit += taps.weight[tap] * lightShadowMap.SampleCmpLevelZero(shadowSampler, taps.at[tap], near / ahead);
    }
    return lit;
}

// The cluster `placed` falls in, by where the view puts it and how far
// ahead it is: its first index, its lights, its decals, and its
// probes.
uint4 clusterOf(float3 placed)
{
    return ranges[cellOf(mul(frame.unjittered, float4(placed, 1.0)),
                         dot(placed, frame.forward.xyz),
                         frame.clusterGrid.xyz,
                         frame.clusterDepth.xy)];
}

// The side of a surface the light from `toward` falls on, its normal: its
// own, or, for a thin wall that scatters what falls on its far side
// through, that side's, so the wall is not found in its own shadow.
float3 litSide(Surface surface, float3 normal, float3 toward)
{
    return surface.scatters && dot(normal, toward) < 0.0 ? -normal : normal;
}

// What the picture of the lamps' shades has for `placed`, by the four nearest
// of it that lie in its plane, `up` its normal: what of their light is left, for
// each channel. `across` and `down` are how the way from the eye, a meter ahead
// long, changes from pixel to pixel.
float3 leftOfLamps(float3 placed, float3 across, float3 down, float3 up, float2 pixel)
{
    const float ahead = dot(placed, frame.forward.xyz);
    // It goes on evenly, and where it meets the plane tells how far ahead a
    // neighbor in it would lie.
    const float3 way = placed / ahead;
    uint width;
    uint height;
    behindTexture.GetDimensions(width, height);
    const float2 at = floor(pixel) * 0.5;
    const float2 low = floor(at);
    float3 sum = float3(0.0);
    float weight = 0.0;
    for (int corner = 0; corner < 4; ++corner)
    {
        const float2 one = low + float2(float(corner & 1), float(corner >> 1));
        const float4 seen = behindTexture.Load(int3(min(int2(one), int2(int(width) - 1, int(height) - 1)), 0));
        const float2 off = one * 2.0 - floor(pixel);
        const float leans = dot(way + across * off.x + down * off.y, up);
        const float there = abs(leans) > 1e-4 ? dot(placed, up) / leans : ahead;
        const float apart = (seen.a - there) / (0.004 * ahead);
        const float2 near = max(1.0 - abs(at - one), float2(0.05));
        const float counts = seen.a > 0.0 ? near.x * near.y * (exp(-apart * apart) + 1e-5) : 0.0;
        sum += counts * seen.rgb;
        weight += counts;
    }
    return weight > 0.0 ? sum / weight : float3(1.0);
}

// The closed rooms `placed` stands in, of the cluster `range`'s probes.
Standing standingOf(uint4 range, float3 placed, float3 normal)
{
    Standing standing = inTheOpen();
    if (frame.mode.w < 0.5)
    {
        return standing;
    }
    const uint firstProbe = range.x + range.y + range.z;
    for (uint each = firstProbe; each < firstProbe + range.w && standing.open > 0.0; ++each)
    {
        const uint named = indices[each];
        if (named < kClosedProbe)
        {
            continue;
        }
        const uint first = ((named & ~(kClosedProbe | kWholeProbe)) + uint(frame.decals.y)) * 17u;
        const uint room = uint(asfloat(rooms[first + 3u].w));
        if ((named & kWholeProbe) != 0u)
        {
            standsWhole(standing, room);
            continue;
        }
        const float4 turn = asfloat(rooms[first + 2u]);
        standsIn(standing,
                 room,
                 asfloat(rooms[first + 1u].xyz),
                 unturned(turn, placed - asfloat(rooms[first].xyz)),
                 unturned(turn, normal));
    }
    settle(standing);
    return standing;
}

// All the lamps of a cluster together may be left out of a place by this share
// of the light it has besides: one that gives less than its part of that is not
// seen there, and one that gives twice as much is seen whole. And the least
// light a picture shows, one being white.
static const float kFaint = 0.01;
static const float kDarkest = 0.0003;

// The illuminance the point and spot lights of the cluster `range` give
// `placed`: each light's inverse square windowed to nought at its range, a
// spot's also faded across its cone's edge. Where the frame has the lamps'
// shades and they are `shaded` by them, `left` is what gets past to there of all
// that have a size, which is found for them together: their highlights, each of
// one lamp, are held against its own square as a point's light is.
float3 punctual(uint4 range,
                Standing standing,
                float3 placed,
                float3 normal,
                Surface surface,
                float3 toEye,
                float3 beside,
                bool shaded,
                float3 left)
{
    // A lamp's part of what no eye would miss. The light besides is the sun's,
    // the baked and the surface's own, so the lamps' order says nothing.
    const float there = max(max(max(beside.r, beside.g), beside.b), kDarkest / max(exposure[0].value.y, 1e-12));
    const float faint = kFaint * there / float(max(range.y, 1u));
    float3 sum = float3(0.0);
    float3 soft = float3(0.0);
    for (uint at = range.x; at < range.x + range.y; ++at)
    {
        const Light light = lights[indices[at]];
        const float3 toLight = light.placeRange.xyz - placed;
        const float square = dot(toLight, toLight);
        const float3 toward = toLight * rsqrt(max(square, 1e-8));
        const float into = shinesInto(light, standing);
        float falloff = into > 0.0 ? into * falloffOf(light, toward, square) : 0.0;
        // Only a light that reaches the point adds to it, and it adds inside
        // the body: SPIRV-Cross's HLSL read a light's intensity for the sum
        // after the loop had moved to the next one, so Direct3D 12 lit each
        // light's place with the next one's color.
        if (falloff > 0.0)
        {
            const float half = light.shadow.z * rsqrt(max(square, 1e-8));
            const float gives = max(max(light.intensity.r, light.intensity.g), light.intensity.b) * falloff *
                                roughlyGiven(surface, normal, toEye, toward, half, light.shadow.w);
            falloff *= saturate(gives / faint - 1.0);
        }
        if (falloff > 0.0)
        {
            const bool sized = light.shadow.z > 0.0 || light.shadow.w < 1.0;
            // The shades are those of the side the surface faces the eye with.
            const bool softly = shaded && light.shadow.z > 0.0 && light.shadow.y > 0.5 &&
                                !(surface.scatters && dot(normal, toward) < 0.0);
            FromLamp given;
            if (sized)
            {
                given = fromLamp(surface, normal, toEye, toLight, light.shadow.z, light.shadow.w);
            }
            else
            {
                given.matt = reflected(surface, normal, toEye, toward);
                given.image = float3(0.0);
            }
            given.matt += passed(surface, normal, toEye, toward) + scattered(surface, normal, toEye, toward);
            // A lamp behind the surface shows nothing, so its map is not asked.
            // A highlight that is hardly seen is not worth the look, and is
            // shaded as the rest.
            const float matt = dot(given.matt, float3(1.0));
            const float image = dot(given.image, float3(1.0));
            const bool asks = softly ? image > 0.02 * matt : matt + image > 0.0;
            float held = asks ? 1.0 : left.g;
            if (light.shadow.y > 0.5 && asks)
            {
                // The squares are placed about the view's eye, which is not
                // the mirror's.
                held = lightShadow(slots[uint(light.shadow.x) + (light.shadow.y > 1.5 ? faceOf(-toLight, light.direction) : 0u)],
                                   placed - 2.0 * frame.mirror.w * frame.mirror.xyz,
                                   litSide(surface, normal, toward));
            }
            const float3 gives = light.intensity.rgb * falloff;
            soft += softly ? gives * given.matt : float3(0.0);
            sum += gives * held * (softly ? given.image : given.matt + given.image);
        }
    }
    return sum + soft * left;
}

// A decal's normal out of its layer: what it leans right, left, up and down.
float3 decalNormal(float4 leans)
{
    const float2 along = leans.xz - leans.yw;
    return float3(along, sqrt(saturate(1.0 - dot(along, along))));
}

// The surface under the decals of its cluster, each in the
// frame's order over those before: inside a decal's box, its texture at
// the place's spot of it, tinted, covers the color by its alpha, fading
// toward the box's front and back and on surfaces turned from it, `facing`
// the way the surface faces. As much, its normal texture's normal, laid
// along the surface the way the decal's right and up run, covers the
// normal, and a roughness it lays the roughness. Its mip is from the
// place's derivatives across the pixel, `along` and `aside`.
void decalled(uint4 range,
              float3 placed,
              float3 facing,
              float3 along,
              float3 aside,
              inout float3 color,
              inout float3 normal,
              inout float roughness)
{
    for (uint at = range.x + range.y; at < range.x + range.y + range.z; ++at)
    {
        const Decal decal = decals[indices[at]];
        const float3 box = mul(decal.toBox, float4(placed, 1.0)).xyz;
        if (decal.layer.x < 0.0 || any(abs(box) > float3(1.0)))
        {
            continue;
        }
        // The box's upper three by three, its front its third row (GLSL's
        // third component of each column), its right its first.
        const float3x3 into = float3x3(decal.toBox[0].xyz, decal.toBox[1].xyz, decal.toBox[2].xyz);
        const float3 front = normalize(decal.toBox[2].xyz);
        const float2 spot = float2(box.x * 0.5 + 0.5, 0.5 - box.y * 0.5);
        const float2 alongBox = mul(into, along).xy * float2(0.5, -0.5);
        const float2 asideBox = mul(into, aside).xy * float2(0.5, -0.5);
        const float4 texel = decalAtlas.SampleGrad(environmentSampler, float3(spot, decal.layer.x), alongBox, asideBox);
        const float covers = texel.a * decal.color.a * smoothstep(0.0, 0.3, dot(facing, front)) *
                             (1.0 - smoothstep(0.8, 1.0, abs(box.z)));
        color = lerp(color, texel.rgb * decal.color.rgb, covers);
        if (decal.layer.y >= 0.0 && covers > 0.0)
        {
            const float3 bent = decalNormal(
                decalAtlas.SampleGrad(environmentSampler, float3(spot, decal.layer.y), alongBox, asideBox));
            const float3 right = decal.toBox[0].xyz;
            const float3 across = normalize(right - normal * dot(normal, right));
            const float3 up = cross(normal, across);
            normal = normalize(lerp(normal, normalize(across * bent.x + up * bent.y + normal * bent.z), covers));
        }
        if (decal.layer.z > 0.0)
        {
            roughness = lerp(roughness, decal.layer.z, covers);
        }
    }
}

Probe probeAt(uint at)
{
    const uint first = (at + uint(frame.decals.y)) * 17u;
    Probe probe;
    probe.place = asfloat(rooms[first]);
    probe.extent = asfloat(rooms[first + 1u]);
    probe.turn = asfloat(rooms[first + 2u]);
    probe.light = asfloat(rooms[first + 3u]);
    for (uint term = 0u; term < 9u; ++term)
    {
        probe.irradiance[term] = asfloat(rooms[first + 4u + term]);
    }
    probe.within = asfloat(rooms[first + 13u]);
    probe.places = rooms[first + 14u];
    probe.windows = asfloat(rooms[first + 15u]);
    probe.through = asfloat(rooms[first + 16u]);
    return probe;
}

// Where a reflection from `placed` along `mirrored` meets the probe's box,
// as seen from its middle along the box's axes, the way its picture was
// taken: a point outside the box as if on its side.
float3 projected(Probe probe, float3 placed, float3 mirrored)
{
    const float3 local =
        clamp(unturned(probe.turn, placed - probe.place.xyz), -probe.extent.xyz, probe.extent.xyz);
    const float3 way = unturned(probe.turn, mirrored);
    const float3 far = (probe.extent.xyz - local * sign(way)) / max(abs(way), float3(1e-5));
    return local + way * min(min(far.x, far.y), far.z);
}

// How much a probe holds of what the ones before it `left` of `placed`: all of it
// in its box, fading out across a tenth of its size past it; none without its
// picture's light. A closed room holds what stands in it, as for its lamps: the
// inner face of a wall, however thin, and not the outer one.
float heldBy(Probe probe, float3 placed, Standing standing, float left)
{
    if (probe.extent.w < 0.5)
    {
        return 0.0;
    }
    if (probe.light.w > 0.5)
    {
        return saturate(shareOf(standing, uint(probe.light.w)) / max(left, 1e-4));
    }
    const float3 past = (abs(unturned(probe.turn, placed - probe.place.xyz)) - probe.extent.xyz) / (0.1 * probe.extent.xyz);
    return clamp(1.0 - max(max(past.x, past.y), past.z), 0.0, 1.0);
}

// How much of what a probe's picture shows is the room's own, by `alpha`, which
// the picture has: all of it where it has no windows.
float ownOf(Probe probe, float alpha)
{
    return probe.light.z > 0.5 ? min(alpha, 1.0) : 1.0;
}

// What comes around a surface by the windows of the room of `probe`, whose
// picture has `alpha` of what the surface faces.
float3 byWindows(Probe probe, float alpha)
{
    return (1.0 - ownOf(probe, alpha)) * probe.through.rgb;
}

// The light at `at`, on a surface facing `normal`, both along the axes of
// `probe`'s box, as the nine terms of `irradianceOf`: that of the eight places
// round it, without those that something stands before (light_volume::lightAt).
void placedAt(Probe probe, float3 at, float3 normal, out float4 terms[9])
{
    const float3 count = float3(probe.places.xyz);
    const float3 apart = 2.0 * probe.within.xyz / (count - 0.8);
    // A surface asks a little before itself, so that what is behind it does
    // not light it.
    const float3 asked = at + normal * 0.1 * apart;
    const float3 along = clamp((asked + probe.within.xyz) / apart - 0.1, float3(0.0), count - 1.0);
    const float3 low = min(floor(along), count - 2.0);
    const float3 between = along - low;
    const float farthest = 2.0 * length(apart);
    float4 sums[7];
    for (uint four = 0u; four < 7u; ++four)
    {
        sums[four] = float4(0.0);
    }
    float whole = 0.0;
    for (uint corner = 0u; corner < 8u; ++corner)
    {
        const float3 up = float3(float(corner & 1u), float((corner >> 1u) & 1u), float(corner >> 2u));
        const float3 stands = low + up;
        const uint first = probe.places.w +
                           (uint(stands.x) + probe.places.x * (uint(stands.y) + probe.places.y * uint(stands.z))) * 8u;
        const float3 toward = asked - ((stands + 0.1) * apart - probe.within.xyz);
        // The distances begin at the place's fifteenth word.
        const uint way = 56u + wayOf(toward);
        const uint seen = (rooms[first + way / 16u][(way / 4u) % 4u] >> ((way % 4u) * 8u)) & 255u;
        const float sees = float(seen) / 255.0 * farthest;
        const float3 shares = lerp(1.0 - between, between, up);
        const float past = clamp((length(toward) - sees) / max(0.25 * sees, 1e-3), 0.0, 1.0);
        float share = max(shares.x * shares.y * shares.z, 1e-3) * max((1.0 - past) * (1.0 - past), 1e-7);
        const uint4 last = rooms[first + 3u];
        share *= unpackHalf2x16ToFloat(last.y).y;
        for (uint four = 0u; four < 4u; ++four)
        {
            const uint4 halves = four == 3u ? last : rooms[first + four];
            sums[four * 2u] += share * float4(unpackHalf2x16ToFloat(halves.x), unpackHalf2x16ToFloat(halves.y));
            if (four < 3u)
            {
                sums[four * 2u + 1u] +=
                    share * float4(unpackHalf2x16ToFloat(halves.z), unpackHalf2x16ToFloat(halves.w));
            }
        }
        whole += share;
    }
    // Nine terms of three, laid end to end.
    const float each = probe.within.w / max(whole, 1e-20);
    terms[0] = each * float4(sums[0].xyz, 0.0);
    terms[1] = each * float4(sums[0].w, sums[1].xy, 0.0);
    terms[2] = each * float4(sums[1].zw, sums[2].x, 0.0);
    terms[3] = each * float4(sums[2].yzw, 0.0);
    terms[4] = each * float4(sums[3].xyz, 0.0);
    terms[5] = each * float4(sums[3].w, sums[4].xy, 0.0);
    terms[6] = each * float4(sums[4].zw, sums[5].x, 0.0);
    terms[7] = each * float4(sums[5].yzw, 0.0);
    terms[8] = each * float4(sums[6].xyz, 0.0);
}

// The light around a surface at `placed` facing `normal`, over π: indoors what
// the cluster `range`'s probes that hold it show, as `probedAt` takes them, in
// the place of what the sky and the ground give.
float3 givenAt(uint4 range, float3 placed, float3 normal)
{
    const Standing standing = standingOf(range, placed, normal);
    float3 around = float3(0.0);
    float open = 1.0;
    const uint firstProbe = range.x + range.y + range.z;
    for (uint each = 0u; each < range.w && open > 0.0; ++each)
    {
        const Probe probe = probeAt(indices[firstProbe + each] & ~(kClosedProbe | kWholeProbe));
        const float holds = open * heldBy(probe, placed, standing, open);
        if (holds <= 0.0)
        {
            continue;
        }
        const float3 facing = unturned(probe.turn, normal);
        if (probe.within.w > 0.0)
        {
            float4 terms[9];
            placedAt(probe, unturned(probe.turn, placed - probe.place.xyz), facing, terms);
            around += holds * irradianceOf(terms, facing);
            open -= holds;
        }
        else
        {
            const float4 seen = ownIrradianceOf(probe.irradiance, facing);
            around += holds * (probe.light.x * seen.rgb + byWindows(probe, seen.a));
            open -= holds;
        }
    }
    return around + open * givenFrom(normal);
}

// What the cluster `range`'s probes that hold `placed` reflect along
// `mirrored`, the first a point takes first: each its picture's mip
// for `roughness` (of eight), projected onto its box, over what the ones
// before left, fading out across a tenth of its size past its box; and in
// `left` what they leave to the sky, and how much of it is seen besides by their
// windows. A picture without a cube shows its
// irradiance, and a room lit by place what the places about the point do: it
// may be light at its door and dark within. The base's reflection and a
// coat's each read them along their own.
//
// And in `around`, where `aroundToo`, what they show around the surface, over π:
// both ways ask at one point, whose places are read once for the two.
float3 probedAt(uint4 range,
                Standing standing,
                float3 placed,
                float3 normal,
                float3 mirrored,
                float roughness,
                bool aroundToo,
                out float3 around,
                out float2 left)
{
    float3 probed = float3(0.0);
    around = float3(0.0);
    left = float2(1.0, 0.0);
    const uint firstProbe = range.x + range.y + range.z;
    for (uint each = firstProbe; each < firstProbe + range.w && left.x > 0.0; ++each)
    {
        const Probe probe = probeAt(indices[each] & ~(kClosedProbe | kWholeProbe));
        const float holds = heldBy(probe, placed, standing, left.x);
        if (holds <= 0.0)
        {
            continue;
        }
        const float3 toward = projected(probe, placed, mirrored);
        const float3 facing = unturned(probe.turn, normal);
        float3 shown;
        float3 about;
        float own = 1.0;
        float ownAbout = 1.0;
        if (probe.within.w > 0.0 && (aroundToo || probe.place.w < 0.0))
        {
            float4 terms[9];
            placedAt(probe, unturned(probe.turn, placed - probe.place.xyz), facing, terms);
            shown = irradianceOf(terms, unturned(probe.turn, mirrored));
            about = irradianceOf(terms, facing);
        }
        else
        {
            const float4 seen = ownIrradianceOf(probe.irradiance, normalize(toward));
            const float4 seenAbout = ownIrradianceOf(probe.irradiance, facing);
            shown = probe.light.x * seen.rgb;
            about = probe.light.x * seenAbout.rgb;
            own = seen.a;
            ownAbout = seenAbout.a;
        }
        if (probe.place.w >= 0.0)
        {
            const float4 seen =
                probeAtlas.SampleLevel(environmentSampler, float4(toward, probe.place.w), roughness * 7.0);
            shown = probe.light.x * seen.rgb;
            own = seen.a * probe.light.y;
        }
        const float byWindow = 1.0 - ownOf(probe, own);
        around += left.x * holds * (about + byWindows(probe, ownAbout));
        probed += left.x * holds * (shown + byWindow * probe.windows.rgb);
        left.y += left.x * holds * byWindow * probe.windows.w;
        left.x *= 1.0 - holds;
    }
    return probed;
}

// What comes along `way` by the open windows of a room, where the sky's picture
// has `sky`: under the edge of what stands there the land's light, by what the
// surface mirrors of it, `by`.
float3 pastWindows(float3 way, float roughness, float3 sky, float3 by)
{
    float between;
    const uint2 beside = edgesBeside(way, between);
    const float rise = lerp(
        frame.skyline[beside.x / 4u][beside.x % 4u], frame.skyline[beside.y / 4u][beside.y % 4u], between);
    const float3 land = frame.land.rgb + frame.landInSun.rgb * facesSun(way, frame.toSun.xyz);
    return lerp(sky, by * land, underEdge(rise, way, roughness));
}

struct Lit
{
    float4 color : SV_Target0;
    // Where the point is on the target less where it was, in the target's
    // coordinates, rows top first; a thousand targets for a point that was
    // behind the eye, which no picture shows (temporal.slang, motion.slang).
    float2 motion : SV_Target1;
}

// How much of all the light there is comes from air before `placed` that the sun does
// not reach (`airShaded`).
float inShade(float3 placed)
{
    const float4 clip = mul(frame.viewProjection, float4(placed, 1.0));
    return airShaded(frame.air,
                     shadeTexture,
                     environmentSampler,
                     clip.xy / max(clip.w, 1e-6) * float2(0.5, -0.5) + 0.5,
                     clip.w,
                     airPasses(frame.air, placed));
}

#if RAWFRAME_BEHIND
// How much more depth is for each unit of clip space across and up: nothing
// but in a mirror's picture, whose first plane is the mirror and not one that
// faces the eye.
float2 tiltOf()
{
    const float3 across = frame.viewProjection[0].xyz;
    const float3 up = frame.viewProjection[1].xyz;
    const float3 depth = frame.viewProjection[2].xyz;
    const float3 ahead = frame.viewProjection[3].xyz;
    // The view may be shifted by a share of a pixel, which goes ahead.
    const float3 right = across - dot(across, ahead) * ahead;
    const float3 high = up - dot(up, ahead) * ahead;
    return float2(dot(depth, right) / dot(right, right), dot(depth, high) / dot(high, high));
}

// Where a way of clip space is on the target, and how far ahead (xy, z), and
// how far ahead the opaque model drawn there is (w): their depth lies in the
// contact shadows' slot for a model whose thickness reaches behind it.
//
// Depth is the eye's own share of clip space's third over how far ahead, and
// with a tilted first plane one more, the same all along a way from the eye:
// here that through the middle of the texel, where the depth was drawn.
float4 drawnOn(float4 clip, float2 size, float2 tilt)
{
    const float ahead = max(clip.w, 1e-6);
    const float2 on = clip.xy / ahead * float2(0.5, -0.5) + 0.5;
    const float2 texel = floor(clamp(on, float2(0.0), float2(0.9999)) * size);
    const float own = frame.viewProjection[2].w;
    const float2 aside = ((texel + 0.5) / size - on) * float2(2.0, -2.0);
    const float tilted = (clip.z - own) / ahead + dot(tilt, aside);
    return float4(on, clip.w, own / max(contactTexture.Load(int3(int2(texel), 0)).r - tilted, 1e-7));
}

// What is `seen` at `placed` through what lies before it, without the air
// before it: in a mirror's picture that begins where the way crosses the
// mirror.
float3 airTakenOff(float3 placed, float3 seen)
{
    if (frame.mirror.w > 0.0)
    {
        const float3 crossed = placed * min(frame.mirror.w / max(dot(frame.mirror.xyz, placed), 1e-6), 1.0);
        return airOffFrom(frame.air,
                          crossed - 2.0 * frame.mirror.w * frame.mirror.xyz,
                          placed - crossed,
                          seen,
                          exposure[0].value.y);
    }
    return airOff(frame.air, placed, seen, exposure[0].value.y, inShade(placed));
}

static const int kInto = 20;
static const int kHalved = 5;
// How deep, for each meter to the eye, a thing lies at the least that counts as
// within: at the line where it leaves the surface nothing is bent.
static const float kSkin = 0.005;
// How deep it is where all of its surface is seen, in meters. The surface is
// drawn level where its ripples rise and fall, so its edge would stand still
// as a sharp line of the sky it mirrors: over that depth it comes and goes.
static const float kShallow = 0.03;

// Whether a place lies on the target and before the eye.
bool onTarget(float4 seen)
{
    return seen.z > 0.0 && all(seen.xy >= float2(0.0)) && all(seen.xy < float2(1.0));
}

// How far along `way`, `reach` meters at the most, one goes from `placed`
// before one passes behind an opaque model or leaves the target: in steps that
// lengthen on the target as they go, the last one halved. What stands out of
// the surface, whose way out is `up`, is passed over, a reed before the water
// is not seen within it; a way that ends behind such a thing ends where it
// came to it.
float followedInto(float3 placed, float3 way, float3 up, float reach, float2 size, float2 tilt)
{
    const float4 from = mul(frame.viewProjection, float4(placed, 1.0));
    const float4 onward = mul(frame.viewProjection, float4(way, 0.0));
    const float level = dot(placed, up);
    const float falls = dot(way, up);
    float clear = 0.0;
    float nearer = 0.0;
    float farther = reach;
    bool met = false;
    for (int taken = 1; taken <= kInto && !met; ++taken)
    {
        const float share = float(taken * taken) / float(kInto * kInto);
        const float along = reach * share * from.w / max(from.w + (1.0 - share) * reach * onward.w, 1e-6);
        const float4 seen = drawnOn(from + onward * along, size, tilt);
        const bool within = (level + falls * along) * seen.w < (level - kSkin * seen.w) * seen.z;
        met = !onTarget(seen) || (within && seen.z > seen.w);
        farther = met ? along : farther;
        nearer = met ? nearer : along;
        clear = within && !met ? along : clear;
    }
    for (int halving = 0; halving < kHalved && met; ++halving)
    {
        const float between = (nearer + farther) * 0.5;
        const float4 seen = drawnOn(from + onward * between, size, tilt);
        const bool within = (level + falls * between) * seen.w < (level - kSkin * seen.w) * seen.z;
        const bool past = !onTarget(seen) || (within && seen.z > seen.w);
        farther = past ? between : farther;
        nearer = past ? nearer : between;
        clear = within && !past ? between : clear;
    }
    for (int halving = 0; halving < kHalved && clear < nearer; ++halving)
    {
        const float between = (clear + nearer) * 0.5;
        const float4 seen = drawnOn(from + onward * between, size, tilt);
        // Here too it may be behind what stands before it: a stone whose sunk end
        // comes before the part that stands out and was passed over.
        const bool open = (level + falls * between) * seen.w < (level - kSkin * seen.w) * seen.z && seen.z <= seen.w;
        nearer = open ? nearer : between;
        clear = open ? between : clear;
    }
    return clear;
}

// What the way into such a volume from `placed` along `bent` comes to: its
// place on the target, and how far beneath the surface the opaque model drawn
// there lies. Where the way ends behind something that hides its end, what is
// drawn beside that stands in, and goes over into the bed seen straight on, a
// share of `bed`, the more of the way is hidden, so that nothing jumps where it
// begins to be. Where not the bed is seen straight on but what stands on it,
// what is drawn beside is smoothed back toward there by `spread`.
//
// The eye that looks flat over the surface sees the bed by a way far steeper
// than its own, where the target has nothing: past a crest, behind a stone.
// So the flatter it looks, the more the way goes over into the straight one,
// whose end is always drawn, and so it does toward the target's edge.
struct Beyond
{
    float2 place;
    float2 spread;
    float bed;
    float under;
}

Beyond beyond(float3 placed, float3 bent, float3 up, float reach, float2 size)
{
    const float2 tilt = tiltOf();
    const float4 from = mul(frame.viewProjection, float4(placed, 1.0));
    const float4 start = drawnOn(from, size, tilt);
    const float3 straight = normalize(placed);
    const float steep = smoothstep(0.15, 0.55, -dot(straight, up));
    float3 way = normalize(lerp(straight, bent, steep));
    float along = followedInto(placed, way, up, reach, size, tilt);
    // Toward the edge, past which nothing is drawn, the move gives way so that a
    // point never reads nearer to it than two thirds of what it has left itself: what is
    // read then goes on at two thirds of the picture's own pace at the least, where a sooner
    // end of the bend would draw a line of what is beneath out into stripes.
    const float4 onward = mul(frame.viewProjection, float4(way, 0.0));
    const float4 met = drawnOn(from + onward * along, size, tilt);
    // As deep as the bed drawn where it came to, for one that left the target.
    const float deep = max(dot(placed - (placed + way * along) * (met.w / max(met.z, 1e-6)), up), 0.0);
    const float falls = max(-dot(way, up), 1e-3);
    const float4 end = from + onward * (deep / falls);
    const float past = max(end.w, 0.05 * from.w);
    const float2 moved = end.xy / past * float2(0.5, -0.5) + 0.5 - start.xy;
    const float2 room = lerp(start.xy, 1.0 - start.xy, step(0.0, moved));
    const float share = length(moved / max(room, 1e-6));
    const float kept = 1.0 / sqrt(1.0 + 9.0 * share * share);
    if (kept < 0.995)
    {
        // The way to that share of the move, between both ways' ends as deep.
        const float3 ahead = straight / max(-dot(straight, up), 1e-3);
        const float before = from.w + mul(frame.viewProjection, float4(ahead, 0.0)).w * deep;
        way = normalize(lerp(ahead, way / falls, kept * before / max(kept * before + (1.0 - kept) * past, 1e-6)));
        along = followedInto(placed, way, up, reach, size, tilt);
    }
    const float4 seen = drawnOn(from + mul(frame.viewProjection, float4(way, 0.0)) * along, size, tilt);
    Beyond made;
    made.place = seen.xy;
    made.under = max(dot(placed - (placed + way * along) * (seen.w / max(seen.z, 1e-6)), up), 0.0);
    const float whole = made.under / max(-dot(way, up), 0.05);
    const float hidden = saturate(1.0 - along * 1.05 / max(whole, 1e-3));
    const float straightOn = max(dot(placed - placed * (start.w / max(start.z, 1e-6)), up), 0.0);
    made.bed = smoothstep(0.0, 0.3, hidden) * smoothstep(0.8, 1.0, straightOn / max(made.under, 1e-3));
    made.spread = (start.xy - seen.xy) * hidden;
    // Off the edge, whose texels have some of what hides the rest.
    const float2 back = (start.xy - seen.xy) * size;
    made.place += back * min(1.5 / max(length(back), 1e-3), 1.0) / size;
    return made;
}
#endif

Lit shaded(Corner corner, bool decaled, bool front)
{
    const float2 pixel = corner.position.xy;
    const float3 toEye = normalize(-corner.placed);
    // The coordinates' derivatives, taken before anything branches, so a
    // texture is sampled only where its material has one; the place's, for the
    // decals' textures; and the way's from the eye, for the lamps' shades.
    const float2 dx = ddx(corner.uv);
    const float2 dy = ddy(corner.uv);
    const float3 along = ddx(corner.placed);
    const float3 aside = ddy(corner.placed);
    const float3 way = corner.placed / dot(corner.placed, frame.forward.xyz);
    const float3 wayAcross = ddx(way);
    const float3 wayDown = ddy(way);
    // The cluster's lights, decals, and probes, where any is clustered.
    const uint4 range = frame.clusterDepth.y > 0.0 ? clusterOf(corner.placed) : uint4(0u);
    // The surface the material gives.
    Point point;
    point.uv = corner.uv;
    point.dx = dx;
    point.dy = dy;
    point.normal = normalize(corner.normal);
    point.tangent = corner.tangent;
    point.color = corner.color;
    carry(corner, point);
    point.material = placeOf(corner);
    point.position = corner.placed + frame.eye.xyz;
    point.time = frame.time.xy;
    point.wind = frame.wind;
    point.drift = frame.drift.xy;
    point.air = uint(frame.occlusion.z);
    point.view = toEye;
    point.front = frontOf(corner, front);
    point.spaces = spacesAt(corner);
    turnBack(point);
    const Evaluated evaluated = Material.evaluate(point);
    float3 color = evaluated.color;
    float3 normal = evaluated.normal;
    float roughness = evaluated.roughness;
    // Entry "fsDecaled", for frames with decals: under them.
    if (decaled && frame.decals.x > 0.5)
    {
        decalled(range, corner.placed, point.normal, along, aside, color, normal, roughness);
    }
    const float opacity = evaluated.opacity;
    const float metalness = evaluated.metalness;
    const float occlusion = evaluated.occlusion;
    const float3 glowing = evaluated.glowing;
    Lit lit;
    const float3 now = mul(frame.unjittered, float4(corner.placed, 1.0)).xyw;
    lit.motion = corner.before.z > 0.0
                     ? (now.xy / now.z - corner.before.xy / corner.before.z) * float2(0.5, -0.5)
                     : float2(1000.0);
    // Unlit (KHR_materials_unlit): its color stands in the picture as it
    // is, whatever the exposure.
    if (evaluated.unlit)
    {
        lit.color = float4(color, opacity);
        return lit;
    }
    // An editor's view modes: every surface's own color standing
    // as an unlit material's does, or its normal as a color.
    if (frame.mode.x > 0.5)
    {
        lit.color = float4(frame.mode.x > 1.5 ? normal * 0.5 + 0.5 : color, opacity);
        return lit;
    }
    const float reflectance = (evaluated.ior - 1.0) / (evaluated.ior + 1.0);
    // What a transmitting model lets through of what lies behind it
    // (KHR_materials_transmission and KHR_materials_volume): the copy
    // of the opaque models' light where the way to the eye, bent into the
    // model at its normal by its index, leaves it its thickness on, or
    // where it enters for a thin wall; dimmed toward its volume's color by
    // the distance it travels over the depth that color is reached at, and
    // tinted by its base color. Its diffuse gives way to it.
    const float transmission = evaluated.transmission * (1.0 - metalness);
    // Drawn after the opaque without writing depth, a volume's far side
    // would be drawn over its near: it is seen by its near faces alone, a
    // thin wall by both.
    if (transmission > 0.0 && !evaluated.thinWalled && !point.front)
    {
        discard;
    }
    float3 transmitted = float3(0.0);
    float3 sentBack = float3(0.0);
    float3 through = float3(1.0);
    // How much of the surface there is, and what lies bare where it is not.
    float covered = 1.0;
    float3 bare = float3(0.0);
    if (transmission > 0.0)
    {
        // Into what is thinner than the air a flat look is not bent at all, and
        // there would be no way to follow.
        const float ior = RAWFRAME_BEHIND != 0 ? max(evaluated.ior, 1.0) : evaluated.ior;
        const float3 bent = refract(-toEye, normal, 1.0 / ior);
        uint width;
        uint height;
        uint levels;
        behindTexture.GetDimensions(0, width, height, levels);
        const float2 size = float2(float(width), float(height));
        float travelled = evaluated.thinWalled ? 0.0 : evaluated.thickness;
        const float3 lost = max(-log(max(evaluated.transmissionColor, float3(1e-6))), float3(1e-6));
        // How far beneath the surface what it is seen on lies.
        float under = 0.0;
        float2 place;
#if RAWFRAME_BEHIND
        // As far as a twelfth of its clearest color comes through.
        const float reach = evaluated.transmissionDepth > 0.0
                                ? min(2.5 * evaluated.transmissionDepth / min(lost.x, min(lost.y, lost.z)), 100.0)
                                : 100.0;
        const Beyond met = beyond(corner.placed, bent, point.normal, reach, size);
        place = met.place;
        const float2 spread = met.spread;
        float bed = met.bed;
        under = met.under;
        covered = smoothstep(0.0, kShallow, under);
        bare = bounded(behindTexture.Load(int3(int2(corner.position.xy), 0)).rgb) /
               max(exposure[0].value.y, 1e-12);
        bare = frame.air.around.w > 0.5 ? airTakenOff(corner.placed, bare) : bare;
        // By the bent way, whichever is looked along.
        travelled = under / max(-dot(bent, point.normal), 0.15);
#else
        const float4 there = mul(frame.viewProjection, float4(corner.placed + bent * travelled, 1.0));
        place = there.xy / max(there.w, 1e-6) * float2(0.5, -0.5) + 0.5;
#endif
        // A rough model blurs it: read at the level whose texels are
        // as wide as its lobe, its roughness squared, is on the screen's
        // height, the copy's levels each halved from the one before.
        const float lobe = roughness * roughness * size.y;
        const float level = clamp(log2(1.0 + lobe), 0.0, float(levels - 1));
        float3 seen =
            bounded(behindTexture.SampleLevel(environmentSampler, clamp(place, float2(0.0), float2(1.0)), level).rgb) /
            max(exposure[0].value.y, 1e-12);
#if RAWFRAME_BEHIND
        if (any(abs(spread) * size > float2(1.0)))
        {
            for (int part = 1; part < 6; ++part)
            {
                const float2 beside = clamp(place + spread * (float(part) / 6.0), float2(0.0), float2(1.0));
                seen += bounded(behindTexture.SampleLevel(environmentSampler, beside, level).rgb) /
                        max(exposure[0].value.y, 1e-12);
            }
            seen /= 6.0;
        }
        if (bed > 0.0)
        {
            const float2 on = (corner.position.xy + 0.5 - frac(corner.position.xy)) / size;
            const float3 straight = bounded(behindTexture.SampleLevel(environmentSampler, on, level).rgb) /
                                    max(exposure[0].value.y, 1e-12);
            // Not where another thing or a shadow is there, which would be
            // seen twice.
            const float2 bright = float2(dot(seen, float3(1.0)), dot(straight, float3(1.0)));
            bed *= smoothstep(0.45, 0.7, min(bright.x, bright.y) / max(max(bright.x, bright.y), 1e-6));
            seen = lerp(seen, straight, bed);
        }
#endif
        // The copy has the air of the whole way to the eye, and what is
        // before the model comes over its light again.
        if (frame.air.around.w > 0.5)
        {
#if RAWFRAME_BEHIND
            seen = airTakenOff(corner.placed, seen);
#else
            seen = airOff(frame.air, corner.placed, seen, exposure[0].value.y, inShade(corner.placed));
#endif
        }
        through = evaluated.transmissionDepth > 0.0 && travelled > 0.0
                      ? pow(evaluated.transmissionColor, float3(travelled / evaluated.transmissionDepth))
                      : float3(1.0);
        transmitted = seen * through * color;
        // What the volume scatters by the way sends back the more the deeper
        // it is: of an endless one, its diffuse reflectance by its share of
        // what the way loses (Hapke's), as light is lost down and up again.
        // What lies beneath such a surface was lit through it too.
        float3 down = through;
#if RAWFRAME_BEHIND
        down = evaluated.transmissionDepth > 0.0 && under > 0.0
                   ? pow(evaluated.transmissionColor, float3(under / evaluated.transmissionDepth))
                   : float3(1.0);
        transmitted *= down;
#endif
        const float3 kept = sqrt(1.0 - saturate(evaluated.transmissionScatter / lost));
        // Its light spreads as it leaves for the thinner air.
        sentBack = (1.0 - kept) / (1.0 + kept) * (1.0 - through * down) / (ior * ior);
    }
    Surface surface;
    surface.diffuse = color * (1.0 - metalness) * (1.0 - transmission) + sentBack * transmission;
    surface.headOn = headOnOf(color, metalness, evaluated.specular, reflectance, evaluated.coat);
    // At a grazing angle a metal reflects all. Of a dielectric's reflection
    // its specular color and weight are a scale there as they are head on,
    // as OpenPBR has the color; glTF would have the weight alone.
    surface.grazing = lerp(min(evaluated.specular, float3(1.0)), float3(1.0), metalness);
    surface.roughness = roughness;
    // The way in a coat leans 39 degrees at most, however flat one looks at it,
    // where what an index past 1.3 gives back has hardly risen.
    if (evaluated.coat > 0.0)
    {
        surface.grazing =
            lerp(surface.grazing, headOnOf(color, metalness, evaluated.specular, reflectance, 1.0), evaluated.coat);
    }
    surface.coat = evaluated.coat;
    surface.coatRoughness = evaluated.coatRoughness;
    surface.coatNormal = normalize(evaluated.coatNormal);
    // The anisotropy's directions: the mesh's tangent turned by its
    // rotation toward the bitangent, about the normal the material gives.
    surface.anisotropy = evaluated.anisotropy;
    surface.along = float3(0.0);
    surface.across = float3(0.0);
    if (surface.anisotropy > 0.0)
    {
        const float3 tangent = normalize(point.tangent.xyz - normal * dot(normal, point.tangent.xyz));
        const float3 bitangent = cross(normal, tangent) * point.tangent.w;
        const float3 turned =
            tangent * cos(evaluated.anisotropyRotation) + bitangent * sin(evaluated.anisotropyRotation);
        surface.along = normalize(turned - normal * dot(normal, turned));
        surface.across = cross(normal, surface.along);
    }
    // A thin wall scatters some of its diffuse light within it, and what is
    // scattered leaves by both its sides, more by the far one the more
    // forward it scatters.
    surface.scatters = evaluated.subsurface > 0.0 && evaluated.thinWalled;
    surface.beyond = float3(0.0);
    if (surface.scatters)
    {
        const float3 within =
            evaluated.subsurface * evaluated.subsurfaceColor * ((1.0 - metalness) * (1.0 - transmission));
        surface.diffuse = surface.diffuse * (1.0 - evaluated.subsurface) +
                          within * (0.5 - 0.5 * evaluated.subsurfaceAnisotropy);
        surface.beyond = within * (0.5 + 0.5 * evaluated.subsurfaceAnisotropy);
    }
    surface.transmission = transmission;
    surface.tint = color * through;
    surface.ior = evaluated.ior;
    const int2 texel = int2(pixel);
    // What of the sun's light the contact shadows let through, for
    // an opaque model the prepass saw, which a transmitting one is not, nor one
    // that blends, however solid it is here. A masked one it saw wherever it is
    // not cut away, whatever its opacity there.
    // What the passes found of a model whose thickness reaches behind it is the
    // opaque one's beneath it, but for the reflection.
    const bool blends = (uint(materials[blobOf(placeOf(corner)) + 3u].w) & 32u) != 0u;
    const bool prepassed = RAWFRAME_BEHIND == 0 && transmission <= 0.0 && !blends;
    const float2 contacts = frame.contact.x > 0.5 && prepassed ? contactTexture.Load(int3(texel, 0)).rg : float2(1.0);
    const float contact = contacts.x;
    // One turned from the sun, with nothing let through from behind, asks no
    // map for what it does not show.
    const bool sunward = surface.scatters || transmission > 0.0 || dot(normal, frame.toSun.xyz) > 0.0 ||
                         (surface.coat > 0.0 && dot(surface.coatNormal, frame.toSun.xyz) > 0.0);
    const float3 sun =
        sunward ? frame.sun.rgb * sunlit(corner.placed, litSide(surface, normal, frame.toSun.xyz), pixel) : float3(0.0);
    // What a pane mirrors of the room before it, at its place in the pane's
    // picture: the view's turned over, its right and left exchanged. The lamps
    // are in it, so their highlights are not laid on besides. Where it has
    // nothing there is the sky, or, where it leaves out what is far, the dark:
    // the probes hold the room as seen from one place and would show its lamps
    // once more, elsewhere.
    float asPane = 0.0;
    float inPane = 0.0;
    float3 before = float3(0.0);
#if !RAWFRAME_BEHIND
    if (frame.reflections.y > 0.0 && !prepassed &&
        abs(dot(frame.mirroring.xyz, corner.placed) + frame.mirroring.w) < 0.02 &&
        dot(frame.mirroring.xyz, normal) > 0.99)
    {
        const float2 on = now.xy / now.z * float2(-0.5, -0.5) + 0.5;
        const float level = min(roughness * (frame.reflections.z - 1.0) * 2.0, frame.reflections.z - 1.0);
        const float4 there = reflectionTexture.SampleLevel(environmentSampler, on, level);
        asPane = frame.reflections.y;
        inPane = saturate(there.a) * asPane;
        before = bounded(there.rgb / max(there.a, 1e-4)) / max(exposure[0].value.y, 1e-12);
    }
#endif
    Surface byLamps = surface;
    byLamps.headOn *= 1.0 - inPane;
    byLamps.grazing *= 1.0 - inPane;
    byLamps.coat *= 1.0 - inPane;
    // The lamps' soft shades were found for what the prepass saw as well.
    const bool shaded = frame.contact.z > 0.5 && prepassed;
    const float3 lampsLeft = shaded ? leftOfLamps(corner.placed, wayAcross, wayDown, point.normal, pixel) : float3(1.0);
    float3 direct = sun * contact *
                    (reflected(surface, normal, toEye, frame.toSun.xyz) +
                     passed(surface, normal, toEye, frame.toSun.xyz));
    // The contact shadows march from the side the eye sees, where a wall lit
    // from behind stands between the two: it takes what the far land and the
    // steam leave.
    if (surface.scatters)
    {
        direct += sun * contacts.y * scattered(surface, normal, toEye, frame.toSun.xyz);
    }
    // The sky above and the ground below: their light across the
    // normal's side, diffused, and along the reflection, the Fresnel of a
    // rough surface; what the material occludes of both.
    const float nv = max(dot(normal, toEye), 0.0);
    const float3 sheen =
        surface.headOn +
        (max((1.0 - surface.roughness) * surface.grazing, surface.headOn) - surface.headOn) * fifth(nv);
    // An anisotropic surface reflects about a normal bent toward the
    // stretch, as KHR_materials_anisotropy's sample renderer bends it.
    float3 mirrored = reflect(-toEye, normal);
    if (surface.anisotropy > 0.0)
    {
        const float3 grain = cross(cross(surface.across, toEye), surface.across);
        const float bend = pow(1.0 - surface.anisotropy * (1.0 - surface.roughness), 4.0);
        mirrored = reflect(-toEye, normalize(lerp(grain, normal, bend)));
    }
    // Indoors what the cluster's probes that hold the point show around it and
    // along its reflection; what they left of the first is the sky's and the
    // ground's.
    const Standing standing = standingOf(range, corner.placed, normal);
    float3 around;
    float2 remains;
    const float3 probed =
        (1.0 - asPane) * probedAt(range, standing, corner.placed, normal, mirrored, surface.roughness, true, around, remains);
    around += remains.x * givenFrom(normal);
    // And what a thin wall scatters through of what is behind it.
    float3 scatteredAround = float3(0.0);
    if (surface.scatters)
    {
        scatteredAround = surface.beyond * givenAt(range, corner.placed, -normal);
    }
    // Along the reflection, weighed by the split sum.
    const float2 scaleBias = splitSum(surface.roughness, nv);
    const float3 split = surface.headOn * scaleBias.x + surface.grazing * scaleBias.y;
    const float open = frame.reflections.w > 0.0 ? 0.0 : 1.0;
    const float left = lerp(remains.x, open, asPane);
    // What they left, the sky's picture's level for the roughness, by the
    // split sum; with none, the sky above and the ground below, by the
    // sheen.
    float3 alongReflection = split * probed;
    const float byWindow = (1.0 - asPane) * remains.y;
    if (left + byWindow > 0.0)
    {
        float3 beyond = sheen * lerp(frame.ground.rgb, frame.sky.rgb, 0.5 + 0.5 * mirrored.y);
        if (frame.environment.w > 0.5)
        {
            beyond = split * frame.sky.rgb *
                     environmentTexture
                         .SampleLevel(environmentSampler, mirrored, surface.roughness * (frame.environment.w - 1.0))
                         .rgb;
        }
        alongReflection += left * beyond;
        if (byWindow > 0.0)
        {
            alongReflection += byWindow * pastWindows(mirrored, surface.roughness, beyond, split);
        }
    }
    // Over it, what the screen-space reflection met, as much as it found,
    // for an opaque model the prepass saw, and for one whose thickness reaches
    // behind it, whose share the pass writes below nought: beneath it, what
    // the pass found is not the opaque one's.
    float found = inPane;
    float foundInCoat = inPane;
    float3 shown = before;
    if (inPane > 0.0)
    {
        alongReflection = lerp(alongReflection, split * before, inPane);
    }
    if (frame.reflections.x > 0.5 && (prepassed || RAWFRAME_BEHIND != 0))
    {
        const float4 met = reflectionTexture.Load(int3(texel, 0));
        found = max(RAWFRAME_BEHIND != 0 ? -met.a : met.a, 0.0);
        const float3 weight = left < 1.0 || frame.environment.w > 0.5 ? split : sheen;
        shown = met.rgb / max(exposure[0].value.y, 1e-12);
        // What it met has the air of its own way to the eye, as long as the
        // way over this point, and what is before the point comes over it
        // again.
        if (found > 0.0 && frame.air.around.w > 0.5)
        {
            shown = airOff(frame.air, corner.placed, shown, exposure[0].value.y);
        }
        // Found once for a coat and its base, by one roughness (surfaceOf): each
        // takes of it what it would by its own.
        if (surface.coat > 0.0)
        {
            const float3 flat = normalize(corner.normal);
            const float3 facing = dot(flat, corner.placed) > 0.0 ? -flat : flat;
            const bool mirror = inMirror(corner.placed, facing);
            const float by = lookedUpBy(saturate(surface.roughness),
                                        surface.headOn,
                                        saturate(surface.coat),
                                        saturate(surface.coatRoughness),
                                        saturate(dot(toEye, facing)),
                                        onMirror(corner.placed, facing));
            const float whole = max(givesTo(by, mirror), 1e-4);
            foundInCoat = found * min(givesTo(surface.coatRoughness, mirror) / whole, 1.0);
            found *= min(givesTo(surface.roughness, mirror) / whole, 1.0);
        }
        alongReflection = lerp(alongReflection, weight * shown, found);
    }
    // What of it reaches the point: for an opaque model, what the
    // ambient occlusion found; a translucent one the prepass never saw
    // takes all of it. An opaque model's alpha, interpolated, can fall a
    // hair short of one.
    const float reaches =
        frame.occlusion.x > 0.5 && prepassed ? occlusionTexture.Load(int3(texel / 2, 0)).r : 1.0;
    float3 sky = occlusion * reaches * ((1.0 - sheen) * surface.diffuse * around + alongReflection);
    // What it lets through, under the reflection's Fresnel.
    sky += (1.0 - sheen) * transmission * transmitted;
    if (surface.scatters)
    {
        sky += occlusion * reaches * (1.0 - sheen) * scatteredAround;
    }
    // Under a coat: what it lets through of that by its Fresnel to
    // the eye, and what it reflects along its own normal's reflection at
    // its roughness, by the split sum: the probes that hold the point,
    // and what they leave of the sky's picture, or of the sky
    // above and the ground below; and over them what the mirror or the
    // screen-space reflection found.
    if (surface.coat > 0.0)
    {
        const float coatNv = max(dot(surface.coatNormal, toEye), 0.0);
        const float coatFresnel = kCoatHeadOn + (1.0 - kCoatHeadOn) * fifth(coatNv);
        const float2 coatBias = splitSum(surface.coatRoughness, coatNv);
        const float3 coatMirrored = reflect(-toEye, surface.coatNormal);
        float3 coatSky = lerp(frame.ground.rgb, frame.sky.rgb, 0.5 + 0.5 * coatMirrored.y);
        if (frame.environment.w > 0.5)
        {
            coatSky = frame.sky.rgb *
                      environmentTexture
                          .SampleLevel(environmentSampler, coatMirrored, surface.coatRoughness * (frame.environment.w - 1.0))
                          .rgb;
        }
        float3 aroundCoat;
        float2 coatLeft;
        float3 inCoat = probedAt(range,
                                 standing,
                                 corner.placed,
                                 surface.coatNormal,
                                 coatMirrored,
                                 surface.coatRoughness,
                                 false,
                                 aroundCoat,
                                 coatLeft);
        inCoat += coatLeft.x * coatSky;
        if (coatLeft.y > 0.0)
        {
            inCoat += coatLeft.y * pastWindows(coatMirrored, surface.coatRoughness, coatSky, float3(1.0));
        }
        coatSky = lerp(inCoat, open * coatSky, asPane);
        coatSky = lerp(coatSky, shown, foundInCoat);
        sky = sky * (1.0 - surface.coat * coatFresnel) +
              occlusion * reaches * surface.coat * (kCoatHeadOn * coatBias.x + coatBias.y) * coatSky;
    }
    const float3 beside = direct + sky + glowing;
    const float3 given =
        beside + punctual(range, standing, corner.placed, normal, byLamps, toEye, beside, shaded, lampsLeft);
    lit.color = float4(lerp(bare, given, covered) * exposure[0].value.y, opacity);
    return lit;
}

// Every input read whatever the material reads: an input it leaves unread
// is dropped from the entry otherwise, and D3D12 refuses a pixel shader
// whose inputs are not its vertex shader's outputs. Chosen
// after the shading, so nothing it samples is behind a branch, and with no
// discard, which would cost an opaque model its early depth test.
Lit shade(Corner corner, bool decaled, bool front)
{
    Lit lit = shaded(corner, decaled, front);
    // Seen through the air, but for an editor's view of the surfaces.
    if (frame.air.around.w > 0.5 && frame.mode.x < 0.5)
    {
        if (frame.mirror.w > 0.0)
        {
            // From where its way crosses the mirror on, which the air knows
            // from the view's eye; the way there is the reflections' to lay.
            const float3 crossed =
                corner.placed * min(frame.mirror.w / max(dot(frame.mirror.xyz, corner.placed), 1e-6), 1.0);
            lit.color.rgb = airOnward(frame.air,
                                      crossed - 2.0 * frame.mirror.w * frame.mirror.xyz,
                                      corner.placed - crossed,
                                      lit.color.rgb,
                                      exposure[0].value.y);
        }
        else
        {
            lit.color.rgb =
                airOver(frame.air, corner.placed, lit.color.rgb, exposure[0].value.y, inShade(corner.placed));
        }
    }
    lit.color.rgb = bounded(lit.color.rgb);
    // A mirror's picture holds each light times its alpha, so that it can be
    // blurred: one, but what blends has its opacity there and is blended in by
    // it. The inside of a model that has none, the ground from below, has next
    // to nothing: beside anything else it is not seen, and where it is all
    // there is, whoever divides gets its light, the bank's.
    if (frame.mirror.w > 0.0)
    {
        const uint states = uint(materials[blobOf(placeOf(corner)) + 3u].w);
        lit.color.a = (states & 32u) != 0u ? lit.color.a : 1.0;
        lit.color = !frontOf(corner, front) && (states & 96u) == 0u ? float4(lit.color.rgb, 1.0) / 1024.0 : lit.color;
        if (frame.reflections.w > 0.0)
        {
            const float3 crossed =
                corner.placed * min(frame.mirror.w / max(dot(frame.mirror.xyz, corner.placed), 1e-6), 1.0);
            lit.color *= 1.0 - smoothstep(0.9, 1.0, length(corner.placed - crossed) / frame.reflections.w);
        }
    }
    lit.color = unreadable(corner) ? float4(0.0) : lit.color;
    return lit;
}

[shader("fragment")]
Lit fs(Corner corner, bool front: SV_IsFrontFace)
{
    return shade(corner, false, front);
}

[shader("fragment")]
Lit fsDecaled(Corner corner, bool front: SV_IsFrontFace)
{
    return shade(corner, true, front);
}
