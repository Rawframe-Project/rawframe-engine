// The sun's shadow map, in Slang: a caster's
// vertex placed by its instance's model rows relative to the eye, then
// seen through one cascade's square, reversed-Z: depth one
// toward the sun. A masked caster casts no shadow where the
// opacity its material gives falls below its alpha cutoff, as the scene's
// cut takes it from the view: the material linked as the scene's
// is, the blob's or a material's own program, with its bindings.
// A caster whose material moves its vertices is moved as the scene moves
// it, its normal, color, and coordinates read for that. A caster
// that blends casts as much shadow as it covers: it is cut where a
// fixed noise over the map passes what it lets through, its opacity's
// remainder and what it transmits, which the shadows' filter spreads into
// a partial shadow.
import material;
import mesh;
import painted;

extern struct Material : IMaterial;

// The square's view, and the frame's eye in the World's axes, time
// and wind and its drift; and the frame's view and its view and
// projection, unjittered, which a material's transform reads as the
// scene's does, so a caster moves as its model is drawn.
struct Cascade
{
    float4x4 viewProjection;
    float4 eye;
    float4 time;
    float4 wind;
    float4 drift;
    float4x4 view;
    float4x4 clip;
}

[[vk::binding(0, 0)]] ConstantBuffer<Cascade> cascade;

// A caster's vertex and its instance's rows.
struct Caster
{
    [[vk::location(0)]] float3 position;
    [[vk::location(1)]] uint2 shading;
    [[vk::location(2)]] float4 model0;
    [[vk::location(3)]] float4 model1;
    [[vk::location(4)]] float4 model2;
    [[vk::location(8)]] float4 color;
    // The model's material's place among the frame's materials, which a
    // masked caster is cut by.
    [[vk::location(12)]] float material;
    [[vk::location(13)]] float2 uv;
    // The wind at the model's origin along x and z, or `kNoWind`; then the
    // frame before's.
    [[vk::location(14)]] float4 swept;
}

Spaces spacesOf(float4 model0, float4 model1, float4 model2)
{
    Spaces spaces;
    spaces.eye = cascade.eye.xyz;
    spaces.model0 = model0;
    spaces.model1 = model1;
    spaces.model2 = model2;
    spaces.view = cascade.view;
    spaces.clip = cascade.clip;
    return spaces;
}

float4 placed(Caster caster, uint which, out Placed here)
{
    const float4 vertex = float4(caster.position, 1.0);
    const float3 there = float3(dot(caster.model0, vertex), dot(caster.model1, vertex), dot(caster.model2, vertex));
    here.position = there + cascade.eye.xyz;
    here.normal =
        normalize(normalBy(caster.model0, caster.model1, caster.model2, unfolded(caster.shading.x)));
    here.uv = caster.uv;
    here.color = caster.color * colorAt(which);
    here.values0 = valuesAt(which, 0u);
    here.values1 = valuesAt(which, 1u);
    here.time = cascade.time.xy;
    here.wind = cascade.wind;
    here.drift = cascade.drift.xy;
    here.air = uint(cascade.drift.z);
    here.swept = caster.swept.xy;
    here.view = normalize(-there);
    here.material = uint(caster.material);
    here.spaces = spacesOf(caster.model0, caster.model1, caster.model2);
    return mul(cascade.viewProjection, float4(there + Material.offset(here), 1.0));
}

struct Bare
{
    float4 position : SV_Position;
}

[shader("vertex")]
Bare vs(Caster caster, uint which : SV_VulkanVertexID)
{
    Bare bare;
    Placed here;
    bare.position = placed(caster, which, here);
    return bare;
}

// What the cut needs of a masked caster: its color, its material's place,
// its texture coordinates, and whether its model is mirrored, whose faces
// wind the other way.
struct Cut
{
    float4 position : SV_Position;
    [[vk::location(1)]] float4 color;
    [[vk::location(5)]] nointerpolation uint material;
    [[vk::location(6)]] float2 uv;
    [[vk::location(7)]] nointerpolation uint mirrored;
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

[shader("vertex")]
Cut vsCut(Caster caster, uint which : SV_VulkanVertexID)
{
    Cut cut;
    Placed here;
    cut.position = placed(caster, which, here);
    cut.color = caster.color * colorAt(which);
    cut.material = uint(caster.material);
    cut.uv = caster.uv;
    cut.mirrored = dot(caster.model0.xyz, cross(caster.model1.xyz, caster.model2.xyz)) < 0.0 ? 1u : 0u;
#if RAWFRAME_VALUES & 1
    cut.values0 = valuesAt(which, 0u);
#endif
#if RAWFRAME_VALUES & 2
    cut.values1 = valuesAt(which, 1u);
#endif
#if RAWFRAME_EVEN || RAWFRAME_FLAT
    float4 even;
    float4 flat;
    Material.hand(here, even, flat);
#endif
#if RAWFRAME_EVEN
    cut.handedEven = even.RAWFRAME_EVEN_OF;
#endif
#if RAWFRAME_FLAT
    cut.handedFlat = flat.RAWFRAME_FLAT_OF;
#endif
    return cut;
}

[shader("fragment")]
void cut(Cut cut, bool front: SV_IsFrontFace)
{
    // A caster carries no normal: the material's opacity is read facing
    // the sun and seen along that normal, its front the face the
    // sun sees, its model the World's axes at the eye, the
    // coordinates' derivatives taken before anything branches.
    Point point;
    point.uv = cut.uv;
    point.dx = ddx(cut.uv);
    point.dy = ddy(cut.uv);
    point.normal = float3(0.0, 0.0, 1.0);
    point.tangent = float4(1.0, 0.0, 0.0, 1.0);
    point.color = cut.color;
    point.values0 = float4(0.0);
    point.values1 = float4(0.0);
    float read = cut.color.x + float(cut.material) + cut.uv.x + float(cut.mirrored);
#if RAWFRAME_VALUES & 1
    point.values0 = cut.values0;
    read += cut.values0.x;
#endif
#if RAWFRAME_VALUES & 2
    point.values1 = cut.values1;
    read += cut.values1.x;
#endif
#if RAWFRAME_EVEN || RAWFRAME_FLAT
    point.handedEven = float4(0.0);
    point.handedFlat = float4(0.0);
#endif
#if RAWFRAME_EVEN
    point.handedEven = filled(cut.handedEven);
    read += filled(cut.handedEven).x;
#endif
#if RAWFRAME_FLAT
    point.handedFlat = filled(cut.handedFlat);
    read += filled(cut.handedFlat).x;
#endif
    point.material = cut.material;
    point.position = float3(0.0);
    point.time = cascade.time.xy;
    point.wind = cascade.wind;
    point.drift = cascade.drift.xy;
    point.air = uint(cascade.drift.z);
    point.view = float3(0.0, 0.0, 1.0);
    point.front = front != (cut.mirrored != 0u);
    point.spaces = spacesOf(float4(1.0, 0.0, 0.0, 0.0), float4(0.0, 1.0, 0.0, 0.0), float4(0.0, 0.0, 1.0, 0.0));
    const Evaluated evaluated = Material.evaluate(point);
    const float4 states = materials[blobOf(cut.material) + 3u];
    float covers = 1.0;
    if ((uint(states.w) & 32u) != 0u)
    {
        covers = evaluated.opacity * (1.0 - evaluated.transmission * (1.0 - evaluated.metalness));
    }
    // Jimenez's interleaved gradient noise, fixed to the map's texels.
    const float noise = frac(52.9829189 * frac(dot(cut.position.xy, float2(0.06711056, 0.00583715))));
    // Every input read whatever the material reads, as the scene's are: an
    // input left unread is dropped from the entry, and D3D12 refuses a
    // pixel shader whose inputs are not its vertex shader's outputs.
    const bool unreadable = isnan(read);
    if (evaluated.opacity < states.z || noise >= covers || unreadable)
    {
        discard;
    }
}
