// The World's wind, in Slang: its gusts and the air its sources move, for
// everything that sways, and for the passes that place plants, which work it
// out once for all of a plant.

module wind;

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
// frame's pieces begin among `rows`, nought for none. The same
// formula as the engine's own (rawframe::render_scene::airAt).
public float3 airAt(StructuredBuffer<float4> rows, uint air, float3 place)
{
    if (air == 0u)
    {
        return float3(0.0);
    }
    const float4 head = rows[air];
    const float2 cell = floor((place.xz - head.xy) / kAirCell);
    if (any(cell < 0.0) || any(cell >= head.zw))
    {
        return float3(0.0);
    }
    const float4 list = rows[air + 1u + uint(cell.y * head.z + cell.x)];
    const uint entries = air + uint(list.x);
    const uint count = min(uint(list.y), kAirPieces);
    const uint pieces = air + uint(list.z);
    float3 total = float3(0.0);
    float strongest = 0.0;
    for (uint at = 0u; at < count; ++at)
    {
        const float entry = rows[entries + at / 4u][at % 4u];
        const uint row = pieces + uint(entry) * kAirPieceRows;
        const float4 from = rows[row];
        const float4 to = rows[row + 1u];
        const float4 flow = rows[row + 2u];
        const float4 does = rows[row + 3u];
        const float4 rest = rows[row + 4u];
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

// Both at once, along x and z.
public float2 windAndAirAt(StructuredBuffer<float4> rows, float4 wind, float2 drift, uint air, float3 place)
{
    return windAt(wind, drift, place.xz) + airAt(rows, air, place).xz;
}

// What an instance that brings no wind says in place of one.
public static const float kNoWind = 1e30;
