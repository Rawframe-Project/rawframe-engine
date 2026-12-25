// The light at each place of a light volume, in Slang: what comes each way
// from outside, as much of it as the place sees, and from the walls the rest,
// gathered into nine spherical harmonics' terms along the box's axes. What a
// place sees is worked out by a cook (rawframe/light_volume/seen.h) and holds
// no light, so this runs every frame and is right for the sky as it is.
//
// Compute entry "light": each invocation one place.

import air;
import outside;
import ways;

// A volume as one frame lights it.
struct Placing
{
    // How its box is turned, and the probe's picture that shows its walls:
    // its cube of the atlas, below nought for none, its light's scale, and what
    // its alpha is told in.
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
    // What the land gives back, and of the sun's light where it faces it; and
    // where the sun is.
    float4 land;
    float4 landInSun;
    float4 toSun;
    // How many places, the first word of what they see, and where their light
    // goes, in sixteen bytes; the places a row and the rows a layer.
    uint4 what;
    uint4 count;
    // What comes from the rooms round this one: its first two ways in `around`,
    // how many points tell it, and the axis they lie along, end to end.
    uint4 round;
    // The share of all directions each way has.
    float4 shares[18];
    // The edge of what stands about the eye against the sky.
    float4 skyline[16];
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
// What of outside is another room's, by this box's ways, two ways a row and
// the points one after another: the light that room's picture shows there,
// told as the places' is, and what it leaves to the sky, in halves.
[[vk::binding(6, 0)]] StructuredBuffer<uint4> around;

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

// What the rooms round this one give and leave a place `along` its longest
// side, from nought to one: the points on either side, as near as each is.
float4 roomsToward(uint way, float along)
{
    const float at = along * float(placing.round.y - 1u);
    const uint low = min(uint(at), placing.round.y - 2u);
    const uint row = placing.round.x + low * (kWays / 2u) + way / 2u;
    const uint4 first = around[row];
    const uint4 next = around[row + kWays / 2u];
    const uint2 a = way % 2u == 0u ? first.xy : first.zw;
    const uint2 b = way % 2u == 0u ? next.xy : next.zw;
    return lerp(float4(unpackHalf2x16ToFloat(a.x), unpackHalf2x16ToFloat(a.y)),
                float4(unpackHalf2x16ToFloat(b.x), unpackHalf2x16ToFloat(b.y)),
                at - float(low));
}

// What comes from beyond the room along `way`, in the World's axes. A way is
// some 25 degrees wide, as wide as a surface of a third's roughness spreads
// what it reflects. The ground's light comes from below the horizon and the
// other from above it, all of it: a surface that sees both takes them by how
// far it is turned up, which is how the scene mixes them where no place does.
// Under the edge of what stands there it is the land's.
// `rooms` is what the rooms round this one give and leave.
float3 outsideAlong(float3 way, float4 rooms)
{
    const float up = way.y > 0.0 ? 1.0 : 0.0;
    const float3 looks =
        placing.sky.w > 0.5
            ? placing.sky.rgb * environment.SampleLevel(blended, way, 0.35 * (placing.sky.w - 1.0)).rgb
            : lerp(placing.ground.rgb, placing.sky.rgb, up);
    float between;
    const uint2 beside = edgesBeside(way, between);
    const float rise = lerp(
        placing.skyline[beside.x / 4u][beside.x % 4u], placing.skyline[beside.y / 4u][beside.y % 4u], between);
    const float3 land = placing.land.rgb + placing.landInSun.rgb * facesSun(way, placing.toSun.xyz);
    const float3 open = looks + lerp(placing.below.rgb, placing.above.rgb, up);
    return lerp(open, land, underEdge(rise, way, 0.33)) * rooms.w + rooms.rgb / placing.below.w;
}

// What the walls give `at`, along the box's axes, along `way`: what the
// probe's picture shows where that way meets the box, of the walls alone
// beside a window.
float3 wallsAlong(float3 at, float3 way)
{
    const float3 extent = placing.extent.xyz;
    const float3 far = (extent - at * sign(way)) / max(abs(way), float3(1e-5));
    const float3 meets = at + way * min(min(far.x, far.y), far.z);
    const float4 seen = pictures.SampleLevel(blended, float4(meets, placing.walls.x), 2.0);
    return seen.rgb / clamp(seen.a * placing.walls.z, 0.1, 1.0) * placing.walls.y;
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
    const uint longest = placing.round.z;
    const float along = clamp(0.5 + 0.5 * at[longest] / placing.extent[longest], 0.0, 1.0);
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
            comes = outside * outsideAlong(turned(placing.turn, way), roomsToward(each, along));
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
    // A place that sees many backs lies inside something, and counts only
    // where no other does.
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
