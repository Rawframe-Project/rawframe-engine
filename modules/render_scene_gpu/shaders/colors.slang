// The volume of colors, in Slang: what the camera shows of any graded light, by
// its grading table and its tonemapper, worked out once for all of a picture's
// pixels (`curve.slang` says how it is laid out and read).
//
// Compute entry "colors": a cube of 48 texels a side, again when the camera
// asks another tonemapper or has a table.

import curve;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] WTexture3D<float4> made;
[[vk::binding(1, 0)]] ConstantBuffer<Grade> grade;
// The grading table, as the picture's shader reads it.
[[vk::binding(2, 0)]] Texture3D table;
[[vk::binding(3, 0)]] SamplerState blended;

[shader("compute")]
[numthreads(4, 4, 4)]
void colors(uint3 at : SV_DispatchThreadID)
{
    const float3 light = tabledLight(lightAt(at), grade, table, blended);
    made.Store(at, float4(encoded(clamp(mapped(light, grade), 0.0, 1.0)), 1.0));
}
