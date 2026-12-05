// The overlay laid over the frame's finished picture, in Slang: its
// target, resolved, its pieces premultiplied, blended over the picture.

import screen;

[[vk::binding(0, 0)]] Texture2D drawn;

[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

[shader("fragment")]
float4 over(Bare bare) : SV_Target0
{
    return drawn.Load(int3(int2(bare.position.xy), 0));
}
