// The scene's picture, in Slang: the pre-exposed
// scene-linear light of the texel under it, lifted or lowered by the local
// exposure of its place, mixed with the bloom's spread light as the camera
// asks, graded, then mapped for display as `curve.slang` has it, read from
// the volume of colors that is worked out when the camera asks another
// (`colors.slang`); in linear light for the sRGB picture to encode, dithered by
// under one step of that encoding.

import curve;
import light;
import screen;
import stops;

[[vk::binding(0, 0)]] Texture2D scene;
[[vk::binding(1, 0)]] ConstantBuffer<Grade> grade;
// The bloom's spread light, summed over its chain's levels, at a
// quarter of the target's sides.
[[vk::binding(2, 0)]] Texture2D bloom;
[[vk::binding(3, 0)]] SamplerState blended;
// The grading table: a volume of colors, red along x, green along
// y, blue along its slices, each axis the ACEScct curve's encoding.
[[vk::binding(4, 0)]] Texture3D table;
// The stops the local exposure lifts each place by, as a line over how bright
// it is (local.slang), at a quarter of the target's sides.
[[vk::binding(5, 0)]] Texture2D lifts;
// The volume of colors, what the camera shows of any graded light.
[[vk::binding(6, 0)]] Texture3D colors;

// The debanding: the picture is kept in eight bits, sRGB-encoded,
// where a smooth gradient falls into bands a step apart. Under a step of
// noise in that encoding, fixed to the pixel, breaks them (Gjøl's
// screen-space dither, as Bevy's).
float4 shown(float3 color, float2 pixel)
{
    if (grade.display.x > 0.5)
    {
        const float3 noise = frac(float3(dot(float2(171.0, 231.0), floor(pixel))) / float3(103.0, 71.0, 97.0));
        color += (noise - 0.5) / 255.0;
    }
    return float4(decoded(clamp(color, 0.0, 1.0)), 1.0);
}

[shader("vertex")]
Screen vs(uint vertex : SV_VulkanVertexID)
{
    return screenOf(vertex);
}

[shader("fragment")]
float4 fs(Screen screen) : SV_Target0
{
    uint width;
    uint height;
    scene.GetDimensions(width, height);
    const int2 size = int2(int(width), int(height));
    const int2 texel = min(int2(screen.uv * float2(size)), size - 1);
    float3 seen = bounded(scene.Load(int3(texel, 0)).rgb);
    if (grade.local.x > 0.5)
    {
        const float2 lift = lifts.SampleLevel(blended, screen.uv, 0.0).rg;
        seen = bounded(seen * exp2(clamp(lift.x * stopsOf(seen) + lift.y, -16.0, 16.0)));
    }
    if (grade.bloom.x > 0.0)
    {
        const float3 spread = bounded(bloom.SampleLevel(blended, screen.uv, 0.0).rgb) * grade.bloom.y;
        seen = grade.bloom.z > 0.5 ? seen + spread * grade.bloom.x : lerp(seen, spread, grade.bloom.x);
    }
    const float3 light = gradedLight(seen, grade);
    if (grade.display.w > 0.5)
    {
        return shown(colorOf(colors, light), screen.position.xy);
    }
    const float3 tabled = tabledLight(light, grade, table, blended);
    // Graded only, for the post processes before the tonemapper.
    if (grade.display.z > 0.5)
    {
        return float4(tabled, 1.0);
    }
    return shown(encoded(clamp(mapped(tabled, grade), 0.0, 1.0)), screen.position.xy);
}
