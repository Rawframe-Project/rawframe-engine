// What a material is to the scene's shading:
// where it is evaluated, what it gives, and the interface a material
// meets, with the bindings every material may read. The scene declares
// its material `extern` and is linked with one module that exports it:
// the blob's (blob_material.slang), the engine's own, or a material
// compiled for a game.
module material;

// Every material's blob, nine vectors each: the base color and
// metalness; the specular color times its weight, and the roughness; the
// emission in nits, and the index of refraction; the opacity, the
// occlusion, the alpha cutoff, and its flags: one when unlit, two when its
// base texture's color multiplies the base color, four when its alpha
// multiplies the opacity, eight when the emission texture's color
// multiplies the emission, sixteen when the normal texture bends the
// normal, thirty-two when it blends, sixty-four when it is double-sided;
// the base, packed, emission, and normal textures' scale and
// offset; the packed texture's channels for the metalness, the
// roughness, and the occlusion, and the normal's scale.
[[vk::binding(9, 0)]] public StructuredBuffer<float4> materials;
// The texture the draw's material samples, and how: white for one
// sampling none. The packed and the emission textures, and the
// normal texture.
[[vk::binding(10, 0)]] public Texture2D baseTexture;
[[vk::binding(11, 0)]] public SamplerState baseSampler;
[[vk::binding(12, 0)]] public Texture2D packedTexture;
[[vk::binding(13, 0)]] public SamplerState packedSampler;
[[vk::binding(14, 0)]] public Texture2D emissionTexture;
[[vk::binding(15, 0)]] public SamplerState emissionSampler;
[[vk::binding(16, 0)]] public Texture2D normalTexture;
[[vk::binding(17, 0)]] public SamplerState normalSampler;

// The first vector of material `material`'s blob, held to the blobs there
// are: nine vectors of its blob, then eight of its interface inputs' values.
public uint blobOf(uint material)
{
    uint count;
    uint stride;
    materials.GetDimensions(count, stride);
    return min(material, count / 17u - 1u) * 17u;
}

// A texture's channel a number is read from: one to four, red to alpha;
// nought for none, which reads one.
public float channelOf(float4 texel, float channel)
{
    return channel < 0.5 ? 1.0 : channel < 1.5 ? texel.r : channel < 2.5 ? texel.g : channel < 3.5 ? texel.b : texel.a;
}

// The spaces a material's transform reads: the eye in the World's
// axes; the model's rows, which place a point of the model's own relative
// to the eye; the view, which turns the World's axes to the eye's (x to
// its right, y up, z toward it); and the view and projection, unjittered,
// which take a point relative to the eye to the clip's.
public struct Spaces
{
    public float3 eye;
    public float4 model0;
    public float4 model1;
    public float4 model2;
    public float4x4 view;
    public float4x4 clip;
}

// How a transform takes what it is given: a point, placed by every part of
// a space; a vector, turned and scaled but never moved; or a normal, kept
// across the surface it is normal to and made a unit again.
public static const uint kPoint = 0u;
public static const uint kVector = 1u;
public static const uint kNormal = 2u;

// The model's turn and scale, its rows, and their inverse.
float3x3 linearOf(Spaces spaces)
{
    return float3x3(spaces.model0.xyz, spaces.model1.xyz, spaces.model2.xyz);
}

float3x3 inverseOf(float3x3 rows)
{
    const float3 a = cross(rows[1], rows[2]);
    const float3 b = cross(rows[2], rows[0]);
    const float3 c = cross(rows[0], rows[1]);
    return transpose(float3x3(a, b, c)) / dot(rows[0], a);
}

// From the model's own axes to the World's.
public float3 fromObject(Spaces spaces, float3 value, uint kind)
{
    const float3x3 rows = linearOf(spaces);
    if (kind == kNormal)
    {
        return normalize(mul(transpose(inverseOf(rows)), value));
    }
    const float3 turned = mul(rows, value);
    return kind == kPoint
               ? turned + float3(spaces.model0.w, spaces.model1.w, spaces.model2.w) + spaces.eye
               : turned;
}

// From the World's axes to the model's own.
public float3 toObject(Spaces spaces, float3 value, uint kind)
{
    const float3x3 rows = linearOf(spaces);
    if (kind == kNormal)
    {
        return normalize(mul(transpose(rows), value));
    }
    const float3 moved =
        kind == kPoint ? value - spaces.eye - float3(spaces.model0.w, spaces.model1.w, spaces.model2.w) : value;
    return mul(inverseOf(rows), moved);
}

// From the eye's axes to the World's: the view only turns.
public float3 fromView(Spaces spaces, float3 value, uint kind)
{
    const float3 turned = mul(float4(value, 0.0), spaces.view).xyz;
    return kind == kPoint ? turned + spaces.eye : kind == kNormal ? normalize(turned) : turned;
}

// From the World's axes to the eye's.
public float3 toView(Spaces spaces, float3 value, uint kind)
{
    const float3 turned = mul(spaces.view, float4(kind == kPoint ? value - spaces.eye : value, 0.0)).xyz;
    return kind == kNormal ? normalize(turned) : turned;
}

// From the surface's tangent frame (its tangent, bitangent, and normal) to
// the World's axes, and back: vectors and normals alone, where a point has
// no place.
float3x3 tangentFrameOf(float3 normal, float4 tangent)
{
    const float3 across = normalize(tangent.xyz - normal * dot(normal, tangent.xyz));
    return float3x3(across, cross(normal, across) * tangent.w, normal);
}

public float3 fromTangent(float3 normal, float4 tangent, float3 value, uint kind)
{
    const float3 turned = mul(value, tangentFrameOf(normal, tangent));
    return kind == kNormal ? normalize(turned) : turned;
}

public float3 toTangent(float3 normal, float4 tangent, float3 value, uint kind)
{
    const float3 turned = mul(tangentFrameOf(normal, tangent), value);
    return kind == kNormal ? normalize(turned) : turned;
}

// A point in the World's axes to the clip's, before the divide.
public float4 toClip(Spaces spaces, float3 value)
{
    return mul(spaces.clip, float4(value - spaces.eye, 1.0));
}

// The meters the wind's drift wraps at, where its gusts repeat.
static const float kWindWrap = 4096.0;

// A corner of the gusts' lattice: a number from minus one to one, of
// nothing but its place, in whole numbers, so every device gives the same.
float gustCorner(uint2 cell)
{
    uint mixed = ((cell.x * 1597334677u) ^ (cell.y * 3812015801u)) + 2654435769u;
    mixed = (mixed ^ (mixed >> 15u)) * 2246822519u;
    mixed ^= mixed >> 13u;
    return float(mixed & 0xffffu) / 32767.5 - 1.0;
}

// The gusts' pattern at `at`, in its own cells, repeating every `cells`:
// its corners, blended with no crease between two cells.
float gustPattern(float2 at, float cells)
{
    const float2 low = floor(at);
    const float2 part = at - low;
    // A device's division may be a hair low where it is whole, which leaves a
    // cell too many.
    const float2 within = low - cells * floor(low / cells);
    const float2 first = float2(within.x < cells ? within.x : within.x - cells,
                                within.y < cells ? within.y : within.y - cells);
    const float2 next = first + 1.0;
    const uint2 here = uint2(first);
    const uint2 there = uint2(next.x < cells ? next.x : 0.0, next.y < cells ? next.y : 0.0);
    const float2 eased = part * part * part * (part * (part * 6.0 - 15.0) + 10.0);
    return lerp(lerp(gustCorner(here), gustCorner(uint2(there.x, here.y)), eased.x),
                lerp(gustCorner(uint2(here.x, there.y)), gustCorner(there), eased.x),
                eased.y);
}

// The wind's velocity at `place` of the World, along x and z: the steady
// velocity, stronger in a gust and weaker between two, never turned. The
// same formula as the engine's own (rawframe::render_scene::windAt), so
// what drifts on the processor moves as what bends here.
public float2 windAt(float4 wind, float2 drift, float2 place)
{
    if (!(wind.z > 0.0))
    {
        return wind.xy;
    }
    const float cells = max(round(kWindWrap / wind.w), 1.0);
    const float2 at = (place - drift) / wind.w;
    const float swing = (2.0 * gustPattern(at, cells) + gustPattern(at * 2.0, cells * 2.0)) / 3.0;
    return wind.xy * (1.0 + wind.z * swing);
}

// A cell of the moved air's grid is this many meters a side; the most pieces
// it lists, and a piece's rows.
static const float kAirCell = 8.0;
static const uint kAirPieces = 16u;
static const uint kAirPieceRows = 5u;

// How much of a piece `radius` wide is felt `away` from it.
float airFelt(float away, float radius, float reach)
{
    const float near = max(1.0 - max(away - radius, 0.0) / reach, 0.0);
    return near * near * near;
}

// What the World's sources give the air at `place`, in meters a second along
// the World's axes: a fan's, a blast's, a passing train's. `air` is where the
// frame's pieces begin among the materials' rows, nought for none. The same
// formula as the engine's own (rawframe::render_scene::airAt).
public float3 airAt(uint air, float3 place)
{
    if (air == 0u)
    {
        return float3(0.0);
    }
    const float4 head = materials[air];
    const float2 cell = floor((place.xz - head.xy) / kAirCell);
    if (any(cell < 0.0) || any(cell >= head.zw))
    {
        return float3(0.0);
    }
    const float4 list = materials[air + 1u + uint(cell.y * head.z + cell.x)];
    const uint entries = air + uint(list.x);
    const uint count = min(uint(list.y), kAirPieces);
    const uint pieces = air + uint(list.z);
    float3 total = float3(0.0);
    float strongest = 0.0;
    for (uint at = 0u; at < count; ++at)
    {
        const float entry = materials[entries + at / 4u][at % 4u];
        const uint row = pieces + uint(entry) * kAirPieceRows;
        const float4 from = materials[row];
        const float4 to = materials[row + 1u];
        const float4 flow = materials[row + 2u];
        const float4 does = materials[row + 3u];
        const float4 rest = materials[row + 4u];
        const float radius = flow.w;
        const float3 way = to.xyz - from.xyz;
        const float share = clamp(dot(place - from.xyz, way) / max(dot(way, way), 1e-6), 0.0, 1.0);
        const float3 off = place - (from.xyz + way * share);
        const float away = length(off);
        const float reach = lerp(from.w, to.w, share);
        const float age = lerp(does.x, does.y, share);
        const float left = (1.0 - age) * (1.0 - age) * frac(entry) * 2.0;
        const float3 outward = off / max(away, radius);
        const float3 axis = way / max(length(way), 1e-3);
        float3 given = (flow.xyz + outward * does.z + cross(axis, outward) * does.w) * airFelt(away, radius, reach);
        // Pushed away before one end, and drawn in behind the other.
        const float3 before = place - to.xyz;
        const float3 behind = from.xyz - place;
        const float toNose = length(before);
        const float toTail = length(behind);
        given += before * (rest.x * airFelt(toNose, radius, reach) / max(toNose, radius)) +
                 behind * (rest.x * airFelt(toTail, radius, reach) / max(toTail, radius));
        given *= left;
        // Its eddies go as far as its air has gone since, and stop with it.
        const float gone = rest.z * age * (1.0 - age + age * age / 3.0);
        const float size = max(radius, 0.5);
        const float swing =
            rest.y * gustPattern((place.xz - flow.xz * gone) / size, max(round(kWindWrap / size), 1.0));
        given = float3(given.x * (1.0 + 0.5 * swing) - given.z * swing,
                       given.y * (1.0 + 0.5 * swing),
                       given.z * (1.0 + 0.5 * swing) + given.x * swing);
        total += given;
        strongest = max(strongest, length(given));
    }
    // Pieces that lie over one another blow as the strongest and not as all.
    const float all = length(total);
    return all > strongest ? total * (strongest / all) : total;
}

// Where a material is evaluated: the mesh's texture coordinates and their
// derivatives across the pixel, taken before anything branches; the
// surface's normal, normalized, and its tangent with the bitangent's sign;
// the model's color times the mesh's own there; the mesh's two sets of
// values, noughts where it has none; the draw's material among the frame's; the point in
// the World's axes, and the presented World's time in seconds, its
// whole seconds and the fraction left; the way to the eye from it,
// a unit vector; whether the face drawn is its front; the
// spaces a transform reads; and the World's wind, its velocity along x and
// z, its gust and the gusts' size, and its drift, which windAt reads; and
// where the air its sources move begins, which airAt reads.
public struct Point
{
    public float2 uv;
    public float2 dx;
    public float2 dy;
    public float3 normal;
    public float4 tangent;
    public float4 color;
    public float4 values0;
    public float4 values1;
    public uint material;
    public float3 position;
    public float2 time;
    public float3 view;
    public bool front;
    public Spaces spaces;
    public float4 wind;
    public float2 drift;
    public uint air;
}

// Where a material moves a vertex: the
// vertex placed by its model in the World's axes, its normal there, its
// texture coordinates, the model's color times the mesh's own, the mesh's two
// sets of values, the presented World's time in
// seconds, now or the frame before, its whole seconds and the fraction left,
// the way to the eye, a unit vector, the draw's material
// among the frame's, whose parameters it reads, the spaces a
// transform reads, and the World's wind, its drift and its sources' air, of the
// same moment as the time.
public struct Placed
{
    public float3 position;
    public float3 normal;
    public float2 uv;
    public float4 color;
    public float4 values0;
    public float4 values1;
    public float2 time;
    public float3 view;
    public uint material;
    public Spaces spaces;
    public float4 wind;
    public float2 drift;
    public uint air;
}

// What a material gives the lit shading model:
// the base color, the model's color applied; the metalness; the specular
// color times its weight; the roughness; the emission in nits; the index of
// refraction; the opacity, the model's alpha applied; the occlusion; the
// normal, bent as the material bends it; the coat's weight, its roughness,
// and its normal (KHR_materials_clearcoat), a weight of nought for
// none; the anisotropy's strength, nought for none, and its rotation in
// radians from the tangent toward the bitangent (KHR_materials_anisotropy);
// the transmission's weight, nought for none, the color its volume
// tints toward and the depth it reaches there, its thickness, and whether
// it is thin walled (KHR_materials_transmission and KHR_materials_volume);
// what the volume scatters by that depth (OpenPBR's transmission_scatter),
// and whether its thickness is the way to what lies behind it;
// how much of its diffuse light a thin wall scatters within it, nought for
// none, that light's color, and which way it leaves: one all through it,
// minus one all back, nought as much each way (OpenPBR's subsurface); and
// whether it stands unlit.
public struct Evaluated
{
    public float3 color;
    public float metalness;
    public float3 specular;
    public float roughness;
    public float3 glowing;
    public float ior;
    public float opacity;
    public float occlusion;
    public float3 normal;
    public float coat;
    public float coatRoughness;
    public float3 coatNormal;
    public float anisotropy;
    public float anisotropyRotation;
    public float transmission;
    public float3 transmissionColor;
    public float transmissionDepth;
    public float3 transmissionScatter;
    public float thickness;
    public bool thinWalled;
    public float subsurface;
    public float3 subsurfaceColor;
    public float subsurfaceAnisotropy;
    public bool unlit;
}

// What a material gives where it is evaluated, and how far it moves a
// vertex, in the World's axes: nought for a material that moves none.
public interface IMaterial
{
    static Evaluated evaluate(Point point);
    static float3 offset(Placed placed);
}
