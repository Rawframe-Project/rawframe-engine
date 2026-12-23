// The scene's bloom, in Slang: the
// scene's light quartered into the first level of a chain (`gather.slang`),
// each level halved into the next ("down"), and each doubled and added to
// the level above ("up"), so each level holds its own light and all those
// below it.

import light;
import screen;

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(1, 0)]] SamplerState blended;

// The source's light `x` and `y` of its texels from `uv`. The sampler
// blends four texels, so where one is not a number its neighbors' stands in
// its place; the chain's levels add up in their targets, as the scene does.
float3 at(float2 uv, float x, float y)
{
    uint width;
    uint height;
    source.GetDimensions(width, height);
    const float2 texel = 1.0 / float2(float(width), float(height));
    return bounded(source.SampleLevel(blended, uv + float2(x, y) * texel, 0.0).rgb);
}

[shader("vertex")]
Screen vs(uint vertex : SV_VulkanVertexID)
{
    return screenOf(vertex);
}

// Jimenez's thirteen taps.
[shader("fragment")]
float4 down(Screen screen) : SV_Target0
{
    const float2 uv = screen.uv;
    const float3 corners = at(uv, -2.0, -2.0) + at(uv, 2.0, -2.0) + at(uv, -2.0, 2.0) + at(uv, 2.0, 2.0);
    const float3 edges = at(uv, 0.0, -2.0) + at(uv, -2.0, 0.0) + at(uv, 2.0, 0.0) + at(uv, 0.0, 2.0);
    const float3 inner = at(uv, -1.0, -1.0) + at(uv, 1.0, -1.0) + at(uv, -1.0, 1.0) + at(uv, 1.0, 1.0);
    return float4(at(uv, 0.0, 0.0) * 0.125 + corners * 0.03125 + edges * 0.0625 + inner * 0.125, 1.0);
}

// A mirror's picture halved, its light and the share of it that is seen from
// outside of it alike: the light is stored times that share. Four taps, each
// between four texels.
[shader("fragment")]
float4 downSeen(Screen screen) : SV_Target0
{
    uint width;
    uint height;
    source.GetDimensions(width, height);
    const float2 texel = 1.0 / float2(float(width), float(height));
    float4 sum = float4(0.0);
    for (int tap = 0; tap < 4; ++tap)
    {
        const float2 aside = float2(tap % 2 == 0 ? -1.0 : 1.0, tap < 2 ? -1.0 : 1.0);
        const float4 light = source.SampleLevel(blended, screen.uv + aside * texel, 0.0);
        sum += float4(bounded(light.rgb), light.a) * 0.25;
    }
    return sum;
}

// A three-by-three tent.
[shader("fragment")]
float4 up(Screen screen) : SV_Target0
{
    const float2 uv = screen.uv;
    const float3 corners = at(uv, -1.0, -1.0) + at(uv, 1.0, -1.0) + at(uv, -1.0, 1.0) + at(uv, 1.0, 1.0);
    const float3 edges = at(uv, 0.0, -1.0) + at(uv, -1.0, 0.0) + at(uv, 1.0, 0.0) + at(uv, 0.0, 1.0);
    return float4((at(uv, 0.0, 0.0) * 4.0 + edges * 2.0 + corners) / 16.0, 1.0);
}
