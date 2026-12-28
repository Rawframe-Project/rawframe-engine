// The scene's lamps and their shadows as the device has them, for the passes that
// ask them: the models', the soft shades' and the particles'. A module they
// import, not a container of its own.

module lamps;

// A point or spot light: its place relative to the eye and its
// range; its intensity in candela, and whether it is a spot; the way a spot
// shines; the cosines of its cone's inner and outer edges, the closed room it
// stands in, nought for none, and whether it shines through their sides; and its first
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

// The closed rooms a place stands in: two at the most, how much of it is in
// each, and how much in none.
public struct Standing
{
    public uint2 rooms;
    public float2 shares;
    public float open;
    // What `standsIn` holds back until `settle`.
    uint2 after;
    float2 most;
}

// What a cluster says of a probe it names, beside its place: that its room is
// closed, and that the room holds all there (render_scene's kClosedProbe,
// kWholeProbe).
public static const uint kClosedProbe = 0x80000000u;
public static const uint kWholeProbe = 0x40000000u;

public Standing inTheOpen()
{
    Standing standing;
    standing.rooms = uint2(0u);
    standing.shares = float2(0.0);
    standing.open = 1.0;
    standing.after = uint2(0u);
    standing.most = float2(0.0);
    return standing;
}

// Gives the closed `room` as much of what is left, `most` at the most.
void take(inout Standing standing, uint room, float most)
{
    const float share = min(most, standing.open);
    standing.open -= share;
    if (standing.rooms.x == 0u || standing.rooms.x == room)
    {
        standing.rooms.x = room;
        standing.shares.x += share;
    }
    else if (standing.rooms.y == 0u || standing.rooms.y == room)
    {
        standing.rooms.y = room;
        standing.shares.y += share;
    }
}

// Adds the closed `room` to them, `extent` its half sides, for the place `at` from
// its middle along its axes on a surface that faces `normal`. What lies in the box
// is in it, whatever it faces; and so is a surface a hand's breadth before which
// one is in it: the inner face of a wall, though the box ends a little before the
// wall. The outer face is in neither way.
//
// The rooms come in the order a point takes them. A box takes at once what it holds
// that looks out of it: of two rooms that touch, a thing by the wall between them is
// in its own, and not in the one it faces. The rest is given out by `settle`, once all
// have come, so that a box within another has what it holds.
public void standsIn(inout Standing standing, uint room, float3 extent, float3 at, float3 normal)
{
    const float3 within = extent - abs(at);
    const float3 before = extent - abs(at + 0.15 * normal);
    const float holds = saturate(min(min(within.x, within.y), within.z) / 0.05);
    const float faces = saturate(min(min(before.x, before.y), before.z) / 0.05 + 0.5);
    const float own = holds * (1.0 - faces);
    const float rest = max(holds, faces) - own;
    if (own > 0.0)
    {
        take(standing, room, own);
    }
    if (rest > 0.0)
    {
        if (standing.after.x == 0u)
        {
            standing.after.x = room;
            standing.most.x = rest;
        }
        else if (standing.after.y == 0u)
        {
            standing.after.y = room;
            standing.most.y = rest;
        }
    }
}

// All of it in the closed `room`.
public void standsWhole(inout Standing standing, uint room)
{
    take(standing, room, 1.0);
}

public void settle(inout Standing standing)
{
    if (standing.after.x != 0u)
    {
        take(standing, standing.after.x, standing.most.x);
        if (standing.after.y != 0u)
        {
            take(standing, standing.after.y, standing.most.y);
        }
    }
}

// Adds the closed `room` for a wisp of smoke at `at`, which faces no way and drifts
// through walls: it goes from one side to the other over forty centimeters, as far
// about a wall as the clusters name what lies on both of its sides.
public void driftsIn(inout Standing standing, uint room, float3 extent, float3 at)
{
    const float3 within = extent - abs(at);
    take(standing, room, saturate(min(min(within.x, within.y), within.z) / 0.4 + 0.5));
}

// How much of what stands so is in the closed `room`.
public float shareOf(Standing standing, uint room)
{
    const float2 shares = float2(room == standing.rooms.x ? standing.shares.x : 0.0,
                                 room == standing.rooms.y ? standing.shares.y : 0.0);
    return shares.x + shares.y;
}

// How much of `light` may reach what stands so: of a lamp in a closed room what
// is in there, and of one in none what is in none.
public float shinesInto(Light light, Standing standing)
{
    const uint room = uint(light.cone.z);
    return light.cone.w > 0.5 ? 1.0 : room == 0u ? standing.open : shareOf(standing, room);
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
