// A satin metal of the model's color under a smooth coat that covers as much of
// it as the color's alpha says: metallic paint, and the same metal bare; and rough
// where its color has no blue.
import material;

struct Satin : IMaterial
{
    static Evaluated evaluate(Point point)
    {
        Evaluated made;
        made.color = point.color.rgb;
        made.metalness = 1.0;
        made.specular = float3(1.0);
        made.roughness = point.color.b > 0.0 ? 0.4 : 0.9;
        made.glowing = float3(0.0);
        made.ior = 1.5;
        made.opacity = 1.0;
        made.occlusion = 1.0;
        made.normal = point.normal;
        made.coat = point.color.a;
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
        return float3(0.0);
    }
}

export struct Material : IMaterial = Satin;
