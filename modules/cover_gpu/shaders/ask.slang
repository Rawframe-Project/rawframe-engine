// What a view's visible places ask of the sun's shadow maps, in Slang: each
// leaves in the map it is looked up in how far from the sun it stands, in the
// cell it falls in. A caster that no cell it may shade asks for need not be
// drawn (choose.slang).
//
// Compute entry "ask": each invocation a pixel of the view's depth.

import asks;

struct Asking
{
    // From the view's clip space to the World about the eye, and from there to
    // each map's clip space.
    float4x4 toPoint;
    float4x4 maps[4];
    // Where the eye looks, and how many maps there are.
    float4 forward;
    // How far ahead each map ends.
    float4 ends;
    // The view's size in pixels, and how far ahead shadows end.
    float4 size;
}

[[vk::binding(0, 0)]] ConstantBuffer<Asking> asking;
[[vk::binding(1, 0)]] DepthTexture2D depth;
[[vk::binding(2, 0)]] RWStructuredBuffer<Atomic<uint>> asked;

[shader("compute")]
[numthreads(8, 8, 1)]
void ask(uint3 id : SV_DispatchThreadID)
{
    if (float(id.x) >= asking.size.x || float(id.y) >= asking.size.y)
    {
        return;
    }
    const float there = depth.Load(int3(int2(id.xy), 0)).x;
    if (there <= 0.0)
    {
        return;
    }
    const float2 middle = (float2(id.xy) + 0.5) / asking.size.xy;
    const float4 seen = mul(asking.toPoint, float4(middle.x * 2.0 - 1.0, 1.0 - middle.y * 2.0, there, 1.0));
    const float3 placed = seen.xyz / seen.w;
    const float ahead = dot(placed, asking.forward.xyz);
    if (ahead > asking.size.z)
    {
        return;
    }
    // The map it is looked up in (scene.slang's `sunlit`).
    const int count = int(asking.forward.w);
    int at = 0;
    while (at < count - 1 && ahead > asking.ends[at])
    {
        at += 1;
    }
    const float4 clip = mul(asking.maps[at], float4(placed, 1.0));
    const float2 inMap = clamp(float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5), float2(0.0), float2(0.99999));
    const uint far = farOf(clip.z);
    for (uint size = 0u; size < kSizes; ++size)
    {
        const uint2 cell = uint2(inMap * float(kSides[size]));
        const uint word = uint(at) * kGridWords + kFirsts[size] + cell.y * kSides[size] + cell.x;
        // Most ask for what a neighbor has asked for already.
        if (asked[word].load() < far)
        {
            asked[word].max(far);
        }
    }
}
