// A lamp's square of the shadow atlas begun, in Slang: emptied by the vertex
// half alone, whose depth is that of nothing (reversed-Z), or with what was
// kept of it, the texel at the same place of the kept atlas.

import screen;

[[vk::binding(0, 0)]] DepthTexture2D kept;

// Slang 2026.19 writes a depth returned bare as a color in WGSL; one in a
// record is written as the fragment's depth.
struct Written
{
    float depth : SV_Depth;
}

[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

[shader("fragment")]
Written restore(Bare bare)
{
    Written written;
    written.depth = kept.Load(int3(int2(bare.position.xy), 0));
    return written;
}
