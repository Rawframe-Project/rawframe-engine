// A surface material written by rawframe.material; generated, never edited.
import material;

struct Generated : IMaterial
{
    static Evaluated evaluate(Point point)
    {
        const float2 v0 = windAt(point.wind, point.drift, (point.position).xz) + airAt(point.air, point.position).xz;
        const float v1 = (v0).x * 0.05;
        const float v2 = v1 + 0.5;
        const float3 v3 = lerp(float3(0.0, 0.0, 0.0), float3(1.0, 0.0, 0.0), float3(v2));
        const float v4 = (v0).y * 0.05;
        const float v5 = v4 + 0.5;
        const float3 v6 = lerp(float3(0.0, 0.0, 0.0), float3(0.0, 1.0, 0.0), float3(v5));
        const float3 v7 = v3 + v6;
        Evaluated made;
        made.color = point.color.rgb * (v7);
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
        const float2 v0 = windAt(placed.wind, placed.drift, (placed.position).xz) + airAt(placed.air, placed.position).xz;
        const float v1 = (v0).x * 0.1;
        const float3 v2 = float3(0.0, v1, 0.0);
        return v2;
    }
}

export struct Material : IMaterial = Generated;
