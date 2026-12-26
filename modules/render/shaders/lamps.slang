// The scene's lamps and their shadows as the device has them, for the passes that
// ask them: the models', the soft shades' and the particles'. A module they
// import, not a container of its own.

module lamps;

// A point or spot light: its place relative to the eye and its
// range; its intensity in candela, and whether it is a spot; the way a spot
// shines; the cosines of its cone's inner and outer edges; and its first
// square of the shadows' atlas and how many, none without shadows, the radius
// of what burns, nought for a point, and how much of its mirror image is its own.
public struct Light
{
    public float4 placeRange;
    public float4 intensity;
    public float4 direction;
    public float4 cone;
    public float4 shadow;
}

// A square of the punctual shadows' atlas: where it lies in the
// atlas and its side, as fractions of the atlas, and its near plane; the
// light's axes across, up, and ahead, with how wide it sees; and the
// light's place, with a texel's width a meter ahead.
public struct ShadowSlot
{
    public float4 rect;
    public float4 right;
    public float4 up;
    public float4 forward;
    public float4 position;
}

// The cluster of what the view shows at `clip`, `ahead` of the eye, in a grid of
// so many across, down and ahead whose slices start at `depths`' first and go by
// the logarithm times its second.
public uint cellOf(float4 clip, float ahead, float3 grid, float2 depths)
{
    const float2 seen = clip.xy / clip.w;
    const uint3 cells = uint3(grid);
    const uint x = min(uint(max((seen.x * 0.5 + 0.5) * grid.x, 0.0)), cells.x - 1u);
    const uint y = min(uint(max((0.5 - seen.y * 0.5) * grid.y, 0.0)), cells.y - 1u);
    const uint slice = ahead <= depths.x ? 0u : min(uint(log(ahead / depths.x) * depths.y), cells.z - 1u);
    return (slice * cells.y + y) * cells.x + x;
}

// How much of `light`'s intensity falls on what lies `toward` it, `square` its
// distance squared.
public float falloffOf(Light light, float3 toward, float square)
{
    const float reached = square / (light.placeRange.w * light.placeRange.w);
    const float window = clamp(1.0 - reached * reached, 0.0, 1.0);
    float falloff = window * window / max(square, 1e-4);
    if (light.intensity.w > 0.5)
    {
        const float cone =
            clamp((dot(-toward, light.direction.xyz) - light.cone.y) / (light.cone.x - light.cone.y), 0.0, 1.0);
        falloff *= cone * cone;
    }
    return falloff;
}

// Which of a point light's six squares holds what lies `from` it: +X, -X, +Y,
// -Y, +Z, -Z, of its own axes, `turn` a quaternion of the World's to them.
public uint faceOf(float3 from, float4 turn)
{
    const float3 aside = 2.0 * cross(from, turn.xyz);
    const float3 along = from + turn.w * aside + cross(aside, turn.xyz);
    const float3 axes = abs(along);
    return axes.x >= axes.y && axes.x >= axes.z ? (along.x >= 0.0 ? 0u : 1u)
           : axes.y >= axes.z                   ? (along.y >= 0.0 ? 2u : 3u)
                                                : (along.z >= 0.0 ? 4u : 5u);
}
