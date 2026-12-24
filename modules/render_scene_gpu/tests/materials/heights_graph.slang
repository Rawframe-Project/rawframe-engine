// A surface material written by rawframe.material; generated, never edited.
import material;

[[vk::binding(0, 1)]] Texture2D fragment4Texture;
[[vk::binding(1, 1)]] SamplerState fragment4Sampler;
[[vk::binding(2, 1)]] Texture2D fragment5Texture;
[[vk::binding(3, 1)]] Texture2D vertex0Texture;
[[vk::binding(4, 1)]] Texture2D vertex1Texture;
[[vk::binding(5, 1)]] SamplerState vertex1Sampler;

// A texel of a texture's level and the level's size, `at` wrapped where it
// repeats and held to its edge where it does not.
float4 rawframeTexel(Texture2D read, float2 at, float level, bool repeats, out float2 size)
{
    uint width;
    uint height;
    uint levels;
    read.GetDimensions(0, width, height, levels);
    const uint held = uint(clamp(level, 0.0, float(levels - 1u)));
    read.GetDimensions(held, width, height, levels);
    const int2 whole = int2(floor(clamp(at, -1048576.0, 1048576.0)));
    const int2 most = int2(int(width), int(height));
    size = float2(most);
    const int2 within = repeats ? ((whole % most) + most) % most : clamp(whole, int2(0, 0), most - int2(1, 1));
    return read.Load(int3(within, int(held)));
}

struct Generated : IMaterial
{
    static Evaluated evaluate(Point point)
    {
        const float4 v0 = baseTexture.Sample(baseSampler, point.uv);
        const float4 v1 = packedTexture.Sample(packedSampler, point.uv);
        const float3 v2 = v0.rgb * v1.rgb;
        float2 v3Size;
        const float4 v3 = rawframeTexel(emissionTexture, float2(0.0, 0.0), 0.0, true, v3Size);
        const float4 v4 = normalTexture.Sample(normalSampler, point.uv);
        const float3 v5 = v3.rgb * v4.rgb;
        const float3 v6 = v2 + v5;
        const float4 v7 = fragment4Texture.Sample(fragment4Sampler, point.uv);
        float2 v8Size;
        const float4 v8 = rawframeTexel(fragment5Texture, float2(-1.0, 9.0), 0.0, false, v8Size);
        const float3 v9 = v7.rgb * v8.rgb;
        const float3 v10 = v6 + v9;
        Evaluated made;
        made.color = point.color.rgb * (v10);
        made.metalness = 0.0;
        made.specular = (float3(1.0, 1.0, 1.0)) * (1.0);
        made.roughness = 0.3;
        made.glowing = (float3(1.0, 1.0, 1.0)) * (0.0);
        made.ior = 1.5;
        made.opacity = point.color.a * (1.0);
        made.occlusion = 1.0;
        made.normal = point.normal;
        made.coat = 0.0;
        made.coatRoughness = 0.0;
        made.coatNormal = point.normal;
        made.anisotropy = 0.0;
        made.anisotropyRotation = 0.0;
        made.transmission = 0.0;
        made.transmissionColor = float3(1.0, 1.0, 1.0);
        made.transmissionDepth = 0.0;
        made.transmissionScatter = float3(0.0, 0.0, 0.0);
        made.thickness = 0.0;
        made.thinWalled = false;
        made.subsurface = 0.0;
        made.subsurfaceColor = float3(0.8, 0.8, 0.8);
        made.subsurfaceAnisotropy = 0.0;
        made.unlit = false;
        return made;
    }

    static float3 offset(Placed placed)
    {
        float2 v0Size;
        const float4 v0 = rawframeTexel(vertex0Texture, float2(-1.0, 2.0), 0.0, true, v0Size);
        const float4 v1 = vertex1Texture.SampleLevel(vertex1Sampler, placed.uv, 1.0);
        const float v2 = v0.a + v1.a;
        const float3 v3 = float3(0.0, v2, 0.0);
        return v3;
    }
}

export struct Material : IMaterial = Generated;
