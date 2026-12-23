// The first picture after a cut, in Slang: drawn with the exposure of the
// scene before it, then metered (meter.slang). This scales its light by the
// exposure found over the one it was drawn with, before anything reads it, so
// the passes after, and the picture kept for the next frame, have it as if it
// had been drawn so.

import screen;

struct Exposure
{
    float4 value;
}

[[vk::binding(0, 0)]] StructuredBuffer<Exposure> exposure;

[shader("vertex")]
Bare vs(uint vertex : SV_VulkanVertexID)
{
    return bareOf(vertex);
}

// Multiplied into the target by the pipeline's blending.
[shader("fragment")]
float4 fs() : SV_Target0
{
    return float4(exposure[0].value.zzz, 1.0);
}
