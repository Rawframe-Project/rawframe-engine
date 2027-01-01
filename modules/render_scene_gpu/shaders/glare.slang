// The glare of a sun just outside the picture, in Slang. The bloom spreads the light
// the picture holds, so the sun's went out in one frame as its disc left. An eye and a
// lens have it still.
//
// How bright the disc is, how large and where are known without the picture. What the
// bloom's levels make of it there, each a bell twice as wide as the one before, is added
// to the finest of them, where all their light is summed.

import air;
import clouds;
import light;
import sun_reach;

struct Glare
{
    // The view without its jitter; the way to the sun, and the tangent of half its
    // angle; and its disc's light.
    float4x4 view;
    float4 toSun;
    float4 disc;
    // How many times as wide as high the picture is; its lines; how many of its heights
    // what is as high as it is far off takes; and how bright light must be to spread.
    float4 shape;
    SunMaps sun;
    Clouds clouds;
    Air air;
}

// The exposure's EV100 and the factor it scales light by.
struct Exposure
{
    float4 value;
}

[[vk::binding(0, 0)]] ConstantBuffer<Glare> glare;
[[vk::binding(1, 0)]] StructuredBuffer<Exposure> exposure;
[[vk::binding(2, 0)]] DepthTexture2D shadowMap;
[[vk::binding(3, 0)]] SamplerComparisonState shadowSampler;
[[vk::binding(4, 0)]] Texture2D<float4> reaches;

struct Corner
{
    float4 position : SV_Position;
    // The place less the sun's, in heights of the picture.
    [[vk::location(0)]] float2 off;
    // The sun's light, and what of it each level has beside its bell.
    [[vk::location(1)]] nointerpolation float3 light;
    [[vk::location(2)]] nointerpolation float4 wide;
    [[vk::location(3)]] nointerpolation float4 fine;
}

// How wide the bell is that the chain's thirteen taps and tents make of a point, in
// texels of its level, and the lines of the widest level (bloom.cpp).
static const float kBell = 1.2;
static const float kFewest = 2.0;
// What the picture's first halving leaves of a small bright disc: its rim counts as the
// dark beside it does (Karis's average), some two pixels of its radius.
static const float kRim = 2.0;
// Past the head, which may cast a shadow itself, and as wide as the sun is over a tree
// some way off.
static const float kPastHead = 0.35;
static const float kAsked = 0.12;
static const int kAsks = 12;

float widthOf(int level)
{
    return kBell / (kFewest * exp2(float(level)));
}

// The part of a bell `wide` and about `at` that lies between nought and `end`, by
// a logistic curve for its sum.
float within(float at, float end, float wide)
{
    const float2 ends = float2(end - at, -at) * (1.702 / wide);
    return max(1.0 / (1.0 + exp(-ends.x)) - 1.0 / (1.0 + exp(-ends.y)), 1e-3);
}

// How much of the sun the eye sees, by its shadow maps.
float seenByEye()
{
    const float3 toSun = glare.toSun.xyz;
    const float3 aside = normalize(cross(toSun, abs(toSun.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
    const float3 up = cross(aside, toSun);
    float sum = 0.0;
    for (int ask = 0; ask < kAsks; ++ask)
    {
        const float turn = float(ask) * 2.39996;
        const float out = kAsked * sqrt((float(ask) + 0.5) / float(kAsks));
        sum += sunAt(glare.sun,
                     shadowMap,
                     shadowSampler,
                     reaches,
                     toSun * kPastHead + (aside * cos(turn) + up * sin(turn)) * out);
    }
    return sum / float(kAsks);
}

[shader("vertex")]
Corner vs(uint vertex : SV_VulkanVertexID)
{
    const float2 uv = float2(float((vertex << 1) & 2), float(vertex & 2));
    const float aspect = glare.shape.x;
    Corner corner;
    // Nothing is drawn of a triangle that is a point.
    corner.position = float4(0.0, 0.0, 0.0, 1.0);
    corner.off = float2(0.0);
    corner.light = float3(0.0);
    corner.wide = float4(0.0);
    corner.fine = float4(0.0);
    const float4 clip = mul(glare.view, float4(glare.toSun.xyz, 0.0));
    if (clip.w <= 1e-3)
    {
        return corner;
    }
    const float2 sun = (clip.xy / clip.w * float2(0.5, -0.5) + 0.5) * float2(aspect, 1.0);
    const float2 end = float2(aspect, 1.0);
    const float2 beside = clamp(sun, float2(0.0), end);
    const float radius = glare.toSun.w * glare.shape.z / clip.w;
    // The part of the disc the picture has is the bloom's.
    const float2 in2 = saturate((min(sun, end - sun) / radius) * 0.5 + 0.5);
    const float out = 1.0 - in2.x * in2.y;
    const float away = length(sun - beside);
    if (out <= 0.0 || away > 3.0)
    {
        return corner;
    }
    float straight = 1.0;
    if (glare.clouds.cover.w > 0.5)
    {
        throughClouds(glare.clouds, glare.toSun.xyz, glare.toSun.xyz, float3(0.0), 0.0, straight);
    }
    if (glare.air.around.w > 0.5)
    {
        straight *= airPassesSky(glare.air, glare.toSun.xyz);
    }
    // The limb is darker than the middle: four fifths of it over the whole disc.
    const float3 light = bounded(glare.disc.rgb * (exposure[0].value.y * straight * 0.8));
    if (dot(light, float3(0.2126, 0.7152, 0.0722)) <= max(glare.shape.w, 1e-3))
    {
        return corner;
    }
    const float seen = seenByEye();
    if (seen <= 0.0)
    {
        return corner;
    }
    // A disc off the middle is drawn wider, as all that is there.
    const float kept = max(1.0 - kRim / (radius * glare.shape.y), 0.1);
    corner.light = light * (3.14159265 * radius * radius / clip.w * kept * out * seen);
    for (int level = 0; level < 8; ++level)
    {
        // At the picture's edge its levels hold the light in, which makes more of it
        // there; the further out the sun, the less.
        const float wide = widthOf(level);
        const float held = 1.0 / (within(beside.x, aspect, wide) * within(beside.y, 1.0, wide));
        const float gain = lerp(1.0, held, exp(-away / wide)) / (6.2831853 * wide * wide);
        if (level < 4)
        {
            corner.wide[level] = gain;
        }
        else
        {
            corner.fine[level - 4] = gain;
        }
    }
    corner.off = uv * end - sun;
    corner.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return corner;
}

[shader("fragment")]
float4 fs(Corner corner) : SV_Target0
{
    const float far = dot(corner.off, corner.off);
    // Each level's bell is half as wide as the one before: its power is four times that.
    const float4 powers = float4(1.0, 4.0, 16.0, 64.0) * (-0.5 * far / (widthOf(0) * widthOf(0)));
    const float sum = dot(corner.wide, exp(powers)) + dot(corner.fine, exp(powers * 256.0));
    return float4(bounded(corner.light * sum), 1.0);
}
