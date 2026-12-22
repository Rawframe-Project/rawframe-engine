// A sky between two pictures, in Slang: one
// face of one level of the mixed cube drawn by one triangle covering it.
// The draw's first instance names which, and how far the sky has gone from
// the first picture to the second: the share in 256ths times 256, plus the
// level times eight, plus the face. A level is the light as an ever
// rougher surface reflects it, and a mix of two of those is the mix's own:
// the first picture's level, and the second's as far down its own.

import cube;
import screen;

[[vk::binding(0, 0)]] TextureCube from;
[[vk::binding(1, 0)]] TextureCube to;
[[vk::binding(2, 0)]] SamplerState blended;

struct Face
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv;
    [[vk::location(1)]] nointerpolation uint at;
}

uint levelsOf(TextureCube picture)
{
    uint width;
    uint height;
    uint levels;
    picture.GetDimensions(0, width, height, levels);
    return levels;
}

[shader("vertex")]
Face vs(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID)
{
    const Screen screen = screenOf(vertex);
    Face face;
    face.position = screen.position;
    face.uv = screen.uv;
    face.at = instance;
    return face;
}

[shader("fragment")]
float4 blend(Face face) : SV_Target0
{
    const float3 toward = towardFace(face.at % 8u, face.uv);
    const float level = float((face.at / 8u) % 32u);
    const float share = float(face.at / 256u) / 256.0;
    const float down = level / float(max(levelsOf(from), 2u) - 1u);
    return lerp(from.SampleLevel(blended, toward, level),
                to.SampleLevel(blended, toward, down * float(levelsOf(to) - 1u)),
                share);
}
