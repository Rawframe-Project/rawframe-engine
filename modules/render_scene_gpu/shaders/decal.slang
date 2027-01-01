// The decals' atlas, in Slang: a decal's
// texture drawn into one mip of its layer by one triangle covering it,
// sampled at the texture's own mip nearest that size (the triangle's
// coordinates step one target texel a pixel), filtered between its mips.

import screen;

[[vk::binding(0, 0)]] Texture2D source;
[[vk::binding(1, 0)]] SamplerState blended;

[shader("vertex")]
Screen vs(uint vertex : SV_VulkanVertexID)
{
    return screenOf(vertex);
}

[shader("fragment")]
float4 fill(Screen screen) : SV_Target0
{
    return source.Sample(blended, screen.uv);
}

// A normal texture into its layer: how far it leans right and left in the first two,
// up and down in the others. The atlas is sRGB, finest at nought, so the small leans
// keep more than the texture itself tells; `decalNormal` (`scene.slang`) reads them.
[shader("fragment")]
float4 lean(Screen screen) : SV_Target0
{
    const float2 leans = source.Sample(blended, screen.uv).xy * 2.0 - 1.0;
    return saturate(float4(leans.x, -leans.x, leans.y, -leans.y));
}
