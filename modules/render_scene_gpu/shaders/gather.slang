// The first level of the bloom's chain, in Slang: the scene's light
// quartered, or only what is brighter than a threshold.

import light;
import screen;

struct Gather
{
    // How bright light must be to spread, as the exposure scales it, nought
    // for all.
    float4 threshold;
}

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(1, 0)]] SamplerState blended;
[[vk::binding(2, 0)]] ConstantBuffer<Gather> gather;

float lumaOf(float3 light)
{
    return dot(light, float3(0.2126, 0.7152, 0.0722));
}

// The source's light `x` and `y` of its texels from `uv`, no light where it
// is under the threshold, and all of it from a little over it: a hard edge
// would flicker as it moves. The sampler blends four texels, so where one is
// not a number its neighbors' stands in its place.
float3 at(float2 uv, float x, float y)
{
    uint width;
    uint height;
    source.GetDimensions(width, height);
    const float2 texel = 1.0 / float2(float(width), float(height));
    const float3 light = bounded(source.SampleLevel(blended, uv + float2(x, y) * texel, 0.0).rgb);
    const float least = gather.threshold.x;
    return least > 0.0 ? light * smoothstep(least, least * 1.25, lumaOf(light)) : light;
}

float weightOf(float3 light)
{
    return 1.0 / (1.0 + lumaOf(light));
}

[shader("vertex")]
Screen vs(uint vertex : SV_VulkanVertexID)
{
    return screenOf(vertex);
}

// Jimenez's thirteen taps, spread twice as wide, as five overlapping
// boxes, each weighed by one over one plus its luma (Karis's average), so
// a lone bright texel does not flicker as it moves.
[shader("fragment")]
float4 first(Screen screen) : SV_Target0
{
    const float2 uv = screen.uv;
    const float3 a = at(uv, -4.0, -4.0);
    const float3 b = at(uv, 0.0, -4.0);
    const float3 c = at(uv, 4.0, -4.0);
    const float3 d = at(uv, -4.0, 0.0);
    const float3 e = at(uv, 0.0, 0.0);
    const float3 f = at(uv, 4.0, 0.0);
    const float3 g = at(uv, -4.0, 4.0);
    const float3 h = at(uv, 0.0, 4.0);
    const float3 i = at(uv, 4.0, 4.0);
    const float3 j = at(uv, -2.0, -2.0);
    const float3 k = at(uv, 2.0, -2.0);
    const float3 l = at(uv, -2.0, 2.0);
    const float3 m = at(uv, 2.0, 2.0);
    const float3 boxes[5] = { (j + k + l + m) * 0.25,
                              (a + b + d + e) * 0.25,
                              (b + c + e + f) * 0.25,
                              (d + e + g + h) * 0.25,
                              (e + f + h + i) * 0.25 };
    const float shares[5] = { 0.5, 0.125, 0.125, 0.125, 0.125 };
    float3 sum = float3(0.0);
    float weight = 0.0;
    for (int box = 0; box < 5; ++box)
    {
        const float weighed = shares[box] * weightOf(boxes[box]);
        sum += boxes[box] * weighed;
        weight += weighed;
    }
    return float4(sum / weight, 1.0);
}
