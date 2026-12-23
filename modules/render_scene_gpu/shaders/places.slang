// The light at each place of a light volume, in Slang: what comes each way
// from outside, as much of it as the place sees, and from the walls the rest,
// gathered into nine spherical harmonics' terms along the box's axes. What a
// place sees is worked out by a cook (rawframe/light_volume/seen.h) and holds
// no light, so this runs every frame and is right for the sky as it is.
//
// Compute entry "light": each invocation one place.

import air;
import ways;

// A volume as one frame lights it.
struct Placing
{
    // How its box is turned, and the probe's picture that shows its walls:
    // its cube of the atlas, below nought for none, and its light's scale.
    float4 turn;
    float4 extent;
    float4 walls;
    // The sky's light and its picture's levels, nought for none; the
    // ground's; what the game adds from above and below; and one over what
    // the light is told in.
    float4 sky;
    float4 ground;
    float4 above;
    float4 below;
    // How many places, the first word of what they see, and where their light
    // goes, in sixteen bytes; and the places a row and the rows a layer.
    uint4 what;
    uint4 count;
    // What of outside is another room's: the light that comes from each side
    // by that room's picture, in the World's axes; in the first's last number
    // what the rooms leave to the sky.
    float4 rooms[9];
    // The share of all directions each way has.
    float4 shares[18];
}

[[vk::binding(0, 0)]] ConstantBuffer<Placing> placing;
// Fifty-six words a place: what comes from outside each way, a byte each;
// where in the way it comes from; how far off the first thing is; and how
// much of what it sees are backs.
[[vk::binding(1, 0)]] StructuredBuffer<uint> seen;
[[vk::binding(2, 0)]] TextureCube environment;
[[vk::binding(3, 0)]] SamplerState blended;
[[vk::binding(4, 0)]] TextureCubeArray pictures;
// Eight times sixteen bytes a place: twenty-seven halves of light, a half
// that says how much the place counts, and the distances.
[[vk::binding(5, 0)]] RWStructuredBuffer<uint4> lit;

static const uint kSeenWords = 56u;
static const uint kLitWords = 8u;

uint byteAt(uint words, uint at)
{
    return (seen[words + at / 4u] >> ((at % 4u) * 8u)) & 255u;
}

// `toward` along the box's axes as the World has it.
float3 turned(float4 turn, float3 toward)
{
    return unturned(float4(-turn.xyz, turn.w), toward);
}

// Below nought beside one far brighter side, as nine terms tell it: cut off
// here, the sum of all ways would be too bright.
float3 roomsToward(float3 way)
{
    const float4 terms[9] = placing.rooms;
    return terms[0].rgb * 0.282095 +
           (terms[1].rgb * way.y + terms[2].rgb * way.z + terms[3].rgb * way.x) * 0.488603 +
           (terms[4].rgb * (way.x * way.y) + terms[5].rgb * (way.y * way.z) + terms[7].rgb * (way.x * way.z)) *
               1.092548 +
           terms[6].rgb * (0.315392 * (3.0 * way.z * way.z - 1.0)) +
           terms[8].rgb * (0.546274 * (way.x * way.x - way.y * way.y));
}

// What comes from beyond the room along `way`, in the World's axes. A way is
// some 25 degrees wide, as wide as a surface of a third's roughness spreads
// what it reflects. The ground's light comes from below the horizon and the
// other from above it, all of it: a surface that sees both takes them by how
// far it is turned up, which is how the scene mixes them where no place does.
float3 outsideAlong(float3 way)
{
    const float up = way.y > 0.0 ? 1.0 : 0.0;
    const float3 looks =
        placing.sky.w > 0.5
            ? placing.sky.rgb * environment.SampleLevel(blended, way, 0.35 * (placing.sky.w - 1.0)).rgb
            : lerp(placing.ground.rgb, placing.sky.rgb, up);
    return (looks + lerp(placing.below.rgb, placing.above.rgb, up)) * placing.rooms[0].w + roomsToward(way);
}

// What the walls give `at`, along the box's axes, along `way`: what the
// probe's picture shows where that way meets the box.
float3 wallsAlong(float3 at, float3 way)
{
    const float3 extent = placing.extent.xyz;
    const float3 far = (extent - at * sign(way)) / max(abs(way), float3(1e-5));
    const float3 meets = at + way * min(min(far.x, far.y), far.z);
    return pictures.SampleLevel(blended, float4(meets, placing.walls.x), 2.0).rgb * placing.walls.y;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void light(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= placing.what.x)
    {
        return;
    }
    const uint words = placing.what.y + id.x * kSeenWords;
    // Where the place stands (light_volume::placeOf).
    const uint3 count = placing.count.xyz;
    const float3 stands = float3(float(id.x % count.x), float((id.x / count.x) % count.y), float(id.x / (count.x * count.y)));
    const float3 apart = 2.0 * placing.extent.xyz / (float3(count) - 0.8);
    const float3 at = (stands + 0.1) * apart - placing.extent.xyz;
    float3 terms[9];
    for (uint term = 0u; term < 9u; ++term)
    {
        terms[term] = float3(0.0);
    }
    for (uint each = 0u; each < kWays; ++each)
    {
        const float outside = float(byteAt(words, each)) / 255.0;
        const float share = placing.shares[each / 4u][each % 4u] * 12.5663706;
        const float3 way = withinWay(each, byteAt(words, kWays + each));
        float3 comes = float3(0.0);
        if (outside > 0.0)
        {
            comes = outside * outsideAlong(turned(placing.turn, way));
        }
        if (outside < 1.0 && placing.walls.x >= 0.0)
        {
            comes += (1.0 - outside) * wallsAlong(at, way);
        }
        comes *= share * placing.below.w;
        // As much of each term as a surface that takes light by the cosine
        // keeps, over π.
        terms[0] += comes * 0.282095;
        terms[1] += comes * (0.488603 * 2.0 / 3.0 * way.y);
        terms[2] += comes * (0.488603 * 2.0 / 3.0 * way.z);
        terms[3] += comes * (0.488603 * 2.0 / 3.0 * way.x);
        terms[4] += comes * (1.092548 * 0.25 * way.x * way.y);
        terms[5] += comes * (1.092548 * 0.25 * way.y * way.z);
        terms[6] += comes * (0.315392 * 0.25 * (3.0 * way.z * way.z - 1.0));
        terms[7] += comes * (1.092548 * 0.25 * way.x * way.z);
        terms[8] += comes * (0.546274 * 0.25 * (way.x * way.x - way.y * way.y));
    }
    // A place that meets more backs than fronts stands in a wall or outside,
    // and counts only where no other does.
    const float counts = (seen[words + 54u] & 255u) > 64u ? 1e-4 : 1.0;
    uint packed[32];
    for (uint pair = 0u; pair < 14u; ++pair)
    {
        const uint low = pair * 2u;
        const uint high = low + 1u;
        const float second = high < 27u ? terms[high / 3u][high % 3u] : counts;
        packed[pair] = packHalf2x16(clamp(float2(terms[low / 3u][low % 3u], second), float2(-65000.0), float2(65000.0)));
    }
    for (uint word = 0u; word < 18u; ++word)
    {
        packed[14u + word] = seen[words + 36u + word];
    }
    for (uint four = 0u; four < kLitWords; ++four)
    {
        lit[placing.what.z + id.x * kLitWords + four] =
            uint4(packed[four * 4u], packed[four * 4u + 1u], packed[four * 4u + 2u], packed[four * 4u + 3u]);
    }
}
