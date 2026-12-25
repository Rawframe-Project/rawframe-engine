// The plants of a stand a view draws, in Slang, from which the SPIR-V and
// the WGSL are compiled: for each, the same choice as rawframe::stand's in
// plain code, which the module's tests hold it to.
//
// Compute entry "choose": each invocation one plant of a chunk, and each
// workgroup a chunk the plan found in reach and in view. It takes the level
// for how far the plant is from the camera, and leaves it as an instance a
// model's draw reads, in the range of that level's mesh, counting it in
// that draw's arguments. Over the level's margin the next one is left too,
// in the ranges after theirs, and each says which pixels are its own.

import asks;
import instance;

static const uint kChunkPlants = 64;

// One stand as one view chooses of it.
struct Choosing
{
    // The first chunk's place among the words, the kinds', and how
    // many planes hide what is past them.
    uint4 what;
    // The ranges' place among the words; for a shadow map whose plants are
    // chosen by what is asked of it, one more than its grid's first word,
    // nought for any other; how far beside itself a place asks, in meters, as a
    // float; and the turn of what is square to a shadow map's light, as one.
    uint4 where;
    // What is in view is on the inside of each: a direction, and how far
    // the eye is inside.
    float4 planes[6];
    // The eye in the World, and the World's wind.
    float4 eye;
    Blowing blowing;
    // The World about the eye to that map's clip space, a row each.
    float4 toMap[3];
}

[[vk::binding(0, 0)]] ConstantBuffer<Choosing> choosing;
// The chunks, the kinds with their levels, and the ranges (src/stand_plan.cpp).
[[vk::binding(1, 0)]] StructuredBuffer<uint> words;
// Four words a plant (rawframe/stand/packed.h).
[[vk::binding(2, 0)]] StructuredBuffer<uint> plants;
[[vk::binding(3, 0)]] RWStructuredBuffer<float> instances;
[[vk::binding(4, 0)]] RWStructuredBuffer<Atomic<uint>> arguments;
// The materials' rows, behind which the air the wind's sources move lies.
[[vk::binding(5, 0)]] StructuredBuffer<float4> rows;
// What visible places ask of the shadow maps (ask.slang).
[[vk::binding(6, 0)]] StructuredBuffer<uint> asked;

float real(uint at)
{
    return asfloat(words[at]);
}

// `placed` in a range and counted in its draw.
void leave(uint range, Placed placed, uint pixels)
{
    const uint into = choosing.where.x + (range * 3);
    const uint taken = arguments[(range * 5) + 1].add(1u);
    if (taken >= words[into + 1])
    {
        // The plan leaves room for all. Were it ever wrong, each that finds
        // none takes itself back, and the draw keeps to its range.
        arguments[(range * 5) + 1].sub(1u);
        return;
    }
    placed.material = real(into + 2) + (float(pixels) / 128.0);
    place(instances, words[into] + taken, placed);
}

// Whether a visible place may lie in the shadow of what a sphere holds: one that
// asks a cell the sphere covers, and stands no nearer the light than its near
// side.
bool shades(float3 middle, float bound)
{
    const float wide = bound + asfloat(choosing.where.z);
    const float4 about = float4(middle, 1.0);
    const float2 clip = float2(dot(choosing.toMap[0], about), dot(choosing.toMap[1], about));
    const float2 inMap = float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5);
    const float2 reach = 0.5 * wide * float2(length(choosing.toMap[0].xyz), length(choosing.toMap[1].xyz));
    const uint near = farOf(dot(choosing.toMap[2], about) + wide * length(choosing.toMap[2].xyz));
    const float2 least = clamp(inMap - reach, float2(0.0), float2(0.99999));
    const float2 most = clamp(inMap + reach, float2(0.0), float2(0.99999));
    // The finest size of which it covers no more than four cells either way.
    uint size = 0u;
    while (size < kSizes - 1u && any(uint2(most * float(kSides[size])) - uint2(least * float(kSides[size])) > uint2(3u)))
    {
        size += 1u;
    }
    const uint2 from = uint2(least * float(kSides[size]));
    const uint2 to = uint2(most * float(kSides[size]));
    const uint first = choosing.where.y - 1u + kFirsts[size];
    for (uint y = from.y; y <= to.y; ++y)
    {
        for (uint x = from.x; x <= to.x; ++x)
        {
            // Nought where nobody asks, which is less than any `near`.
            if (asked[first + y * kSides[size] + x] >= near)
            {
                return true;
            }
        }
    }
    return false;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void choose(uint3 group : SV_GroupID, uint3 within : SV_GroupThreadID)
{
    // A chunk: its origin from the eye, meters a step, its first plant and
    // how many.
    const uint chunk = choosing.what.x + (group.x * 6);
    if (within.x >= words[chunk + 5])
    {
        return;
    }
    const uint from = (words[chunk + 4] + within.x) * 4;
    const uint4 plant = uint4(plants[from], plants[from + 1], plants[from + 2], plants[from + 3]);
    const float3 steps = float3(float(plant.x & 0xFFFFu), float(plant.x >> 16u), float(plant.y & 0xFFFFu));
    const float3 foot = float3(real(chunk), real(chunk + 1), real(chunk + 2)) + (steps * real(chunk + 3));
    const float tall = float(plant.z & 0xFFFFu) / 4096.0;
    const float wide = float(plant.z >> 16u) / 4096.0;
    // A kind: its height, how far it reaches, how many levels, with the highest
    // bit where its shadow is an outline, and theirs.
    const uint kind = words[choosing.what.y + (plant.w >> 24u)];
    const float high = real(kind) * tall;
    const float reach = real(kind + 1) * wide;
    const float away = length(foot);
    const uint levels = words[kind + 2] & 0x7FFFFFFFu;
    uint level = 0;
    while (level < levels && away >= real(kind + 3 + (level * 3)))
    {
        level += 1;
    }
    if (level == levels)
    {
        return;
    }
    // What its mesh fills, as a sphere about its middle.
    const float3 middle = foot + float3(0.0, high * 0.5, 0.0);
    const float bound = length(float2(reach, high * 0.5));
    for (uint plane = 0; plane < choosing.what.z; ++plane)
    {
        const float4 seen = choosing.planes[plane];
        if (dot(seen.xyz, middle) + seen.w < -bound)
        {
            return;
        }
    }
    if (choosing.where.y != 0u && !shades(middle, bound))
    {
        return;
    }
    // A flat shape stands square to the light, whatever the plant's own turn.
    const bool outline = (words[kind + 2] >> 31u) != 0u;
    const float turn =
        outline ? asfloat(choosing.where.w) : float(plant.y >> 16u) * (6.28318530717958647692 / 65536.0);
    Placed placed;
    placed.at = foot;
    placed.cosine = cos(turn);
    placed.sine = sin(turn);
    placed.wide = wide;
    placed.tall = tall;
    placed.slope = float2(0.0);
    placed.swept = sweptAt(rows, choosing.blowing, foot + choosing.eye.xyz);
    // The color as it is written, brought to linear light.
    const float3 written = float3(float((plant.w >> 16u) & 0xFFu), float((plant.w >> 8u) & 0xFFu), float(plant.w & 0xFFu)) / 255.0;
    placed.color = select(written <= 0.04045, written / 12.92, pow((written + 0.055) / 1.055, 2.4));
    const uint of = kind + 3 + (level * 3);
    const float left = real(of) - away;
    const float margin = real(of + 1);
    if (left >= margin)
    {
        leave(words[of + 2], placed, 0);
        return;
    }
    // The pixels it keeps, in 64 parts, never none or all (scene.slang's
    // `changedAway`); the next level has the others.
    const uint pixels = min(uint(left / margin * 63.0) + 1, 63u);
    leave(words[of + 2] + 1, placed, pixels);
    if (level + 1 < levels)
    {
        leave(words[of + 5] + 1, placed, pixels + 64);
    }
}
