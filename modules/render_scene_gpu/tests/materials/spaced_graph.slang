// A surface material written by rawframe.material; generated, never edited.
import material;

struct Generated : IMaterial
{
    static Evaluated evaluate(Point point)
    {
        const float3 v0 = toObject(point.spaces, point.position, kPoint);
        const float3 v1 = abs(v0);
        const float3 v2 = lerp(float3(0.0, 0.0, 0.0), float3(1.0, 0.0, 0.0), float3((v1).b));
        const float3 v3 = lerp(float3(0.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(point.handedFlat.x));
        const float3 v4 = v2 + v3;
        Evaluated made;
        made.color = point.color.rgb * (v4);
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
        made.unlit = true;
        return made;
    }

    static float3 offset(Placed placed)
    {
        const float3 v0 = toView(placed.spaces, placed.normal, kNormal);
        const float v1 = saturate((v0).b);
        return float3(0.0);
    }

    static void hand(Placed placed, out float4 even, out float4 flat)
    {
        const float3 v0 = toView(placed.spaces, placed.normal, kNormal);
        const float v1 = saturate((v0).b);
        even = float4(0.0);
        flat = filled(v1);
    }
}

export struct Material : IMaterial = Generated;
