// How high the land's shadow reaches, in Slang: a map of all the terrains a
// frame shows, each texel the height below which its place lies in the
// shadow of the land toward the sun, and how far off what casts it is.
//
// `seed` lays each terrain's heights into one map. `begin` looks one texel
// toward the sun: the height there, lowered by the sun's slope over the way.
// Each `reach` then takes the higher of a place's own answer and the one as
// far on as that place has seen, lowered by the way to it, so the way looked
// at doubles from pass to pass.

import screen;

// The way to the sun on the map, how steep it climbs, and the meters
// between two texels.
struct Land
{
    float4 sun;
}

// A terrain on the map: its first sample's place and height, in meters from
// the map's corner and base; how far apart its samples are; how many there
// are each way; and one where it has holes.
struct Ground
{
    float4 place;
    float4 samples;
}

[[vk::binding(0, 0)]] ConstantBuffer<Land> land;
[[vk::binding(1, 0)]] StructuredBuffer<Ground> grounds;
// A terrain's heights, the map's, or what the pass before found.
[[vk::binding(2, 0)]] Texture2D<float4> source;
// Where a terrain's cells are holes.
[[vk::binding(3, 0)]] Texture2D<float4> holes;

// Where there is no land.
static const float kNoLand = -1e9;

struct Map
{
    float4 position : SV_Position;
    [[vk::location(0)]] nointerpolation uint at;
}

// The draw's first instance is the terrain laid, or how many times the way
// has doubled.
[shader("vertex")]
Map vs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    Map map;
    map.position = bareOf(vertex).position;
    map.at = instance;
    return map;
}

[shader("fragment")]
float seed(Map map) : SV_Target0
{
    const Ground ground = grounds[map.at];
    const float2 meters = floor(map.position.xy) * land.sun.w - ground.place.xy;
    const float2 on = meters / ground.samples.x;
    // A hair past its last samples is still the terrain.
    if (any(on < float2(-0.001)) || any(on > ground.samples.yz - 0.999))
    {
        discard;
    }
    const int2 last = int2(ground.samples.yz) - 1;
    const int2 low = clamp(int2(floor(on)), int2(0), last);
    // A hole is no land: its rim shades what lies in it, and it nothing. On the
    // rim itself, where one of the cells that meet there is ground, there is.
    if (ground.samples.w > 0.5)
    {
        const int2 after = min(low, last - 1);
        const int2 before = clamp(int2(ceil(on)) - 1, int2(0), last - 1);
        const float least = min(min(holes.Load(int3(after, 0)).r, holes.Load(int3(before, 0)).r),
                                min(holes.Load(int3(before.x, after.y, 0)).r, holes.Load(int3(after.x, before.y, 0)).r));
        if (least > 0.5)
        {
            discard;
        }
    }
    const int2 high = min(low + 1, last);
    const float2 within = clamp(on - float2(low), float2(0.0), float2(1.0));
    const float2 above = float2(source.Load(int3(low, 0)).r, source.Load(int3(high.x, low.y, 0)).r);
    const float2 below = float2(source.Load(int3(low.x, high.y, 0)).r, source.Load(int3(high, 0)).r);
    const float2 across = lerp(float2(above.x, below.x), float2(above.y, below.y), within.x);
    return lerp(across.x, across.y, within.y) + ground.place.z;
}

// What the source holds between four texels, those with no land left out;
// no land where all are, or past its edge.
float2 between(float2 at)
{
    uint width;
    uint height;
    source.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    const int2 low = int2(floor(at));
    const float2 within = at - float2(low);
    float2 sum = float2(0.0);
    float weight = 0.0;
    for (uint corner = 0u; corner < 4u; ++corner)
    {
        const int2 aside = int2(int(corner & 1u), int(corner >> 1));
        const int2 there = low + aside;
        const float2 share = lerp(1.0 - within, within, float2(aside));
        const bool on = all(there >= int2(0)) && all(there < size);
        const float2 held = source.Load(int3(clamp(there, int2(0), size - 1), 0)).rg;
        if (on && held.r > kNoLand * 0.5)
        {
            sum += share.x * share.y * held;
            weight += share.x * share.y;
        }
    }
    return weight > 1e-4 ? sum / weight : float2(kNoLand, 0.0);
}

[shader("fragment")]
float2 begin(Map map) : SV_Target0
{
    const float2 toward = floor(map.position.xy) + land.sun.xy * float(1u << map.at);
    return float2(between(toward).r - land.sun.z * land.sun.w, land.sun.w);
}

[shader("fragment")]
float2 reach(Map map) : SV_Target0
{
    const float2 at = floor(map.position.xy);
    const float texels = float(1u << map.at);
    const float2 own = source.Load(int3(int2(at), 0)).rg;
    const float2 beyond = between(at + land.sun.xy * texels);
    const float2 lowered = float2(beyond.r - land.sun.z * land.sun.w * texels, beyond.g + land.sun.w * texels);
    return lowered.r > own.r ? lowered : own;
}
